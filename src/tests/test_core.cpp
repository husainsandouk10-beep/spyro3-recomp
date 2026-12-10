#include "common/psx_exe.hpp"
#include "mips/decoder.hpp"
#include "runtime/playtest_logger.hpp"
#include "runtime/progress_watch.hpp"
#include "runtime/runtime.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace spyro3;

int g_failures = 0;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::printf("[FAIL] %s (line %d)\n", msg, __LINE__);                   \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

void test_mips_decoder() {
    auto i1 = mips::decode(0x27BDFFE0u, 0x80010000u);
    CHECK(i1.op == mips::Opcode::ADDIU && i1.rs == 29 && i1.rt == 29 && i1.simm16 == -32, "decode ADDIU");

    auto i2 = mips::decode(0x0C016537u, 0x80010004u);
    CHECK(i2.op == mips::Opcode::JAL && i2.jump_target() == 0x800594DCu, "decode JAL target");

    auto i3 = mips::decode(0x03E00008u, 0x80010008u);
    CHECK(i3.op == mips::Opcode::JR && i3.is_return() && i3.has_delay_slot(), "decode JR $ra");

    auto i4 = mips::decode(0x4A280030u, 0x8001000Cu);
    CHECK(i4.op == mips::Opcode::GTE_CMD && (i4.gte_cmd & 0x3Fu) == 0x30u, "decode GTE RTPT");
}

void test_unaligned_and_div() {
    runtime::Runtime rt;
    runtime::CpuContext ctx;
    ctx.reset();

    rt.write32(ctx, 0x80010000u, 0x11223344u);
    rt.write32(ctx, 0x80010004u, 0x55667788u);

    u32 reg = 0;
    reg = rt.mips_lwl(ctx, 0x80010004u, reg);
    reg = rt.mips_lwr(ctx, 0x80010001u, reg);
    CHECK(reg == 0x88112233u, "LWL/LWR unaligned load");

    rt.write32(ctx, 0x80010010u, 0);
    rt.write32(ctx, 0x80010014u, 0);
    rt.mips_swl(ctx, 0x80010014u, 0xAABBCCDDu);
    rt.mips_swr(ctx, 0x80010011u, 0xAABBCCDDu);
    u32 readback = 0;
    readback = rt.mips_lwl(ctx, 0x80010014u, readback);
    readback = rt.mips_lwr(ctx, 0x80010011u, readback);
    CHECK(readback == 0xAABBCCDDu, "SWL/SWR unaligned store roundtrip");

    runtime::Runtime::mips_div(ctx, 10, 0);
    CHECK(ctx.lo == 0xFFFFFFFFu && ctx.hi == 10u, "DIV positive / 0");
    runtime::Runtime::mips_div(ctx, -10, 0);
    CHECK(ctx.lo == 1u && ctx.hi == static_cast<u32>(-10), "DIV negative / 0");
    runtime::Runtime::mips_div(ctx, static_cast<s32>(0x80000000u), -1);
    CHECK(ctx.lo == 0x80000000u && ctx.hi == 0u, "DIV INT_MIN / -1");
}

void test_gte_math() {
    runtime::Gte gte;
    gte.write_data(30, 0x0000FFFFu);
    CHECK(gte.read_data(31) == 16u, "GTE LZCS/LZCR positive");
    gte.write_data(30, 0xFFFF0000u);
    CHECK(gte.read_data(31) == 16u, "GTE LZCS/LZCR negative");

    gte.write_ctrl(0, 0x00001000u);
    gte.write_ctrl(1, 0x00000000u);
    gte.write_ctrl(2, 0x00001000u);
    gte.write_ctrl(3, 0x00000000u);
    gte.write_ctrl(4, 0x00001000u);
    gte.write_ctrl(5, 0);
    gte.write_ctrl(6, 0);
    gte.write_ctrl(7, 512);
    gte.write_ctrl(24, 160 << 16);
    gte.write_ctrl(25, 120 << 16);
    gte.write_ctrl(26, 256);

    gte.write_data(0, static_cast<u32>(static_cast<u16>(100)) | (static_cast<u32>(static_cast<u16>(-40)) << 16));
    gte.write_data(1, 0);
    gte.execute(0x00180001u);

    const u32 sxy2 = gte.read_data(14);
    const s16 sx = static_cast<s16>(sxy2 & 0xFFFFu);
    const s16 sy = static_cast<s16>(sxy2 >> 16);
    CHECK(sx == 210 && sy == 100, "GTE RTPS perspective projection");
    CHECK(gte.read_data(19) == 512u, "GTE RTPS SZ3");

    // Verify true 16:9 widescreen projection scales X offset by 3/4 around OFX (160 + 50*3/4 = 197, Y unchanged = 100)
    gte.set_widescreen(true);
    gte.execute(0x00180001u);
    const u32 ws_sxy2 = gte.read_data(14);
    const s16 ws_sx = static_cast<s16>(ws_sxy2 & 0xFFFFu);
    const s16 ws_sy = static_cast<s16>(ws_sxy2 >> 16);
    CHECK(ws_sx == 197 && ws_sy == 100, "GTE RTPS true 16:9 widescreen horizontal scaling");
    gte.set_widescreen(false);

    gte.write_data(12, 0x00000000u);
    gte.write_data(13, 0x0000000Au);
    gte.write_data(14, 0x000A0000u);
    gte.execute(0x00000006u);
    CHECK(static_cast<s32>(gte.read_data(24)) == 100, "GTE NCLIP winding area");
}

void test_dma_otc_and_gpu_linked_list() {
    runtime::Runtime rt;
    runtime::CpuContext ctx;
    ctx.reset();

    // 1. Test DMA6 (OTC) clearing 4 entries starting backwards at 0x8002000C..0x80020000
    rt.write32(ctx, 0x1F8010E0u, 0x0002000Cu); // D6_MADR
    rt.write32(ctx, 0x1F8010E4u, 4u);          // D6_BCR (4 words)
    rt.write32(ctx, 0x1F8010E8u, 0x11000002u); // D6_CHCR (start + manual + backwards)
    CHECK(rt.read32(ctx, 0x8002000Cu) == 0x00020008u, "DMA6 OTC entry 3 -> 2");
    CHECK(rt.read32(ctx, 0x80020008u) == 0x00020004u, "DMA6 OTC entry 2 -> 1");
    CHECK(rt.read32(ctx, 0x80020004u) == 0x00020000u, "DMA6 OTC entry 1 -> 0");
    CHECK(rt.read32(ctx, 0x80020000u) == 0x00FFFFFFu, "DMA6 OTC terminator");

    // 2. Test DMA2 (GPU linked-list) submitting a FillRect (0x02) to VRAM (0,0)-(16,16) in bright red (0x0000FF)
    rt.write32(ctx, 0x80030000u, 0x03FFFFFFu); // 3 words, end of list
    rt.write32(ctx, 0x80030004u, 0x020000FFu); // FillRect R=255, G=0, B=0
    rt.write32(ctx, 0x80030008u, 0x00000000u); // x=0, y=0
    rt.write32(ctx, 0x8003000Cu, 0x00100010u); // w=16, h=16

    rt.write32(ctx, 0x1F8010A0u, 0x00030000u); // D2_MADR
    rt.write32(ctx, 0x1F8010A4u, 0u);          // D2_BCR
    rt.write32(ctx, 0x1F8010A8u, 0x01000401u); // D2_CHCR: linked-list + RAM->GPU + start

    CHECK(rt.memory().gpu().draw_calls() == 1, "GPU DMA2 linked-list executed FillRect");
    CHECK(rt.memory().gpu().vram()[5 * 1024 + 5] == 0x001Fu, "GPU VRAM pixel (5,5) is pure RGB555 red");
    CHECK(rt.memory().gpu().hd_prims().size() == 2u, "GPU HD draw list recorded 2 triangles for FillRect");
}

void test_cdrom_getid_and_test() {
    runtime::Runtime rt;
    runtime::CpuContext ctx;
    ctx.reset();

    // Send Test(0x20) -> BIOS version 95/05/16
    rt.write8(ctx, 0x1F801800u, 0x00); // Index 0
    rt.write8(ctx, 0x1F801802u, 0x20); // Param = 0x20
    rt.write8(ctx, 0x1F801801u, 0x19); // Cmd = Test
    rt.memory().cdrom().tick();
    const u8 yr = rt.read8(ctx, 0x1F801801u);
    const u8 mo = rt.read8(ctx, 0x1F801801u);
    const u8 dy = rt.read8(ctx, 0x1F801801u);
    const u8 ver = rt.read8(ctx, 0x1F801801u);
    if (!(yr == 0x95 && mo == 0x05 && dy == 0x16 && ver == 0xC1)) {
        std::printf("  got %02X %02X %02X %02X\n", yr, mo, dy, ver);
    }
    CHECK(yr == 0x95 && mo == 0x05 && dy == 0x16 && ver == 0xC1, "CDROM Test(0x20) version");
}

void test_interpreter_delay_slot_loop() {
    runtime::Runtime rt;
    runtime::CpuContext ctx;
    ctx.reset();

    const u32 prog[] = {
        0x24020000u, // addiu $v0, $zero, 0
        0x24080005u, // addiu $t0, $zero, 5
        0x00481021u, // addu  $v0, $v0, $t0
        0x1500FFFEu, // bne   $t0, $zero, -2
        0x2508FFFFu, // addiu $t0, $t0, -1
        0x03E00008u, // jr    $ra
        0x00000000u, // nop
    };
    for (u32 i = 0; i < 7; ++i) {
        rt.write32(ctx, 0x80010000u + i * 4, prog[i]);
    }
    ctx.pc = 0x80010000u;
    ctx.r[31] = 0x8001FF00u;
    rt.interpreter().run_until(ctx, rt.memory(), rt.bios(), 0x8001FF00u, 1000);

    CHECK(ctx.r[2] == 15u, "Interpreter delay-slot loop sum == 15");
    CHECK(ctx.r[8] == 0xFFFFFFFFu, "Interpreter delay-slot final $t0 == -1");
}

void test_spu_and_xa_audio() {
    runtime::Runtime rt;
    runtime::CpuContext ctx;
    ctx.reset();

    // 1. Write a 16-byte PS1 ADPCM block into main RAM at 0x80040000:
    //    shift=0, filter=0, flags=0x01 (loop end), non-zero nibbles 0x33 -> positive PCM samples.
    rt.write8(ctx, 0x80040000u, 0x00u); // shift=0, filter=0
    rt.write8(ctx, 0x80040001u, 0x01u); // loop end
    for (u32 i = 2; i < 16; ++i) {
        rt.write8(ctx, 0x80040000u + i, 0x33u);
    }

    // Transfer 16 bytes (4 words) via DMA4 to an ODD 8-byte SPU RAM address 0x1008 (reg = 0x1008 / 8 = 0x201).
    rt.write16(ctx, 0x1F801DA6u, 0x0201u);     // SPU transfer addr = 0x1008
    rt.write32(ctx, 0x1F8010C0u, 0x00040000u); // D4_MADR
    rt.write32(ctx, 0x1F8010C4u, 0x00010004u); // D4_BCR: 1 block of 4 words
    rt.write32(ctx, 0x1F8010C8u, 0x01000201u); // D4_CHCR: RAM->SPU, sync=1, start
    CHECK(rt.memory().spu().dma_bytes_written() == 16u, "SPU DMA4 transferred 16 bytes");
    CHECK(rt.memory().spu().ram()[0x100A] == 0x33u, "SPU RAM received ADPCM nibbles at 8-byte aligned offset");

    // 2. Enable SPU (bit 15 + bit 14 unmute + bit 0 CD enable), set main & voice 0 volumes, Key On!
    rt.write16(ctx, 0x1F801DAAu, 0xC001u); // SPUCNT: Enable + Unmute + CD Enable
    rt.write16(ctx, 0x1F801D80u, 0x3FFFu); // Main Vol L = max
    rt.write16(ctx, 0x1F801D82u, 0x3FFFu); // Main Vol R = max
    rt.write16(ctx, 0x1F801DB0u, 0x7FFFu); // CD Vol L = max
    rt.write16(ctx, 0x1F801DB2u, 0x7FFFu); // CD Vol R = max
    rt.write16(ctx, 0x1F801C00u, 0x3FFFu); // Voice 0 Vol L
    rt.write16(ctx, 0x1F801C02u, 0x3FFFu); // Voice 0 Vol R
    rt.write16(ctx, 0x1F801C04u, 0x1000u); // Voice 0 Pitch = 44.1 kHz
    rt.write16(ctx, 0x1F801C06u, 0x0201u); // Voice 0 Start = 0x1008 (odd 8-byte offset!)
    rt.write16(ctx, 0x1F801C08u, 0x000Fu); // Fast attack, full sustain
    rt.write16(ctx, 0x1F801C0Au, 0x1F00u); // Infinite sustain
    rt.write16(ctx, 0x1F801D88u, 0x0001u); // KON voice 0

    s16 pcm[64 * 2]{};
    rt.memory().spu().generate_samples(pcm, 64);
    CHECK(rt.memory().spu().key_on_count() == 1u, "SPU voice 0 keyed on");
    CHECK(rt.memory().spu().non_zero_samples() > 0u, "SPU voice 0 generated non-zero ADPCM audio");
    CHECK((rt.read16(ctx, 0x1F801D9Cu) & 1u) != 0u, "SPU voice 0 set ENDX after loop-end block");

    // 3. Test CD-ROM XA-ADPCM 4-bit stereo 37.8 kHz sector decoding + 44.1 kHz resampling.
    u8 xa_raw[PsxDisc::kRawSectorSize]{};
    xa_raw[16] = 1;    // File = 1
    xa_raw[17] = 2;    // Channel = 2
    xa_raw[18] = 0x64; // RealTime + Form2 + Audio
    xa_raw[19] = 0x01; // 4-bit, 37.8 kHz, Stereo
    for (int g = 0; g < 18; ++g) {
        u8* grp = xa_raw + 24 + g * 128;
        for (int i = 16; i < 128; ++i) grp[i] = 0x22u;
    }
    rt.memory().cdrom().decode_xa_sector(xa_raw);
    CHECK(rt.memory().cdrom().xa_sectors_decoded() == 1u, "CDROM decoded 1 XA-ADPCM sector");
    // 2016 stereo frames at 37.8 kHz -> exactly 2016 * 7 / 6 = 2352 stereo frames at 44.1 kHz!
    CHECK(rt.memory().spu().cd_frames_pushed() == 2352u, "CDROM resampled 37.8kHz XA to 2352 44.1kHz frames");

    // 4. Test SPU Hardware Reverb (22.05 kHz echo in SPU RAM work area).
    rt.write16(ctx, 0x1F801DA2u, 0xF000u); // mbase = 0x78000 (32 KB reverb work area)
    rt.write16(ctx, 0x1F801D84u, 0x4000u); // Reverb out vol L
    rt.write16(ctx, 0x1F801D86u, 0x4000u); // Reverb out vol R
    rt.write16(ctx, 0x1F801D98u, 0x0001u); // EON voice 0
    rt.write16(ctx, 0x1F801DC4u, 0x7000u); // vIIR
    rt.write16(ctx, 0x1F801DC6u, 0x7000u); // vCOMB1
    rt.write16(ctx, 0x1F801DD4u, 0x0020u); // mLSAME
    rt.write16(ctx, 0x1F801DD6u, 0x0020u); // mRSAME
    rt.write16(ctx, 0x1F801DD8u, 0x0018u); // mLCOMB1
    rt.write16(ctx, 0x1F801DDAu, 0x0018u); // mRCOMB1
    rt.write16(ctx, 0x1F801DFCu, 0x7000u); // vLIN
    rt.write16(ctx, 0x1F801DFEu, 0x7000u); // vRIN
    rt.write16(ctx, 0x1F801DAAu, 0xC085u); // Enable + Unmute + Reverb Master + CD Reverb + CD Enable
    rt.write16(ctx, 0x1F801D88u, 0x0001u); // KON voice 0
    std::vector<s16> rev_pcm(512 * 2, 0);
    rt.memory().spu().generate_samples(rev_pcm.data(), 512);
    CHECK(rt.memory().spu().reverb_samples() > 0u, "SPU hardware reverb produced non-zero echo samples");
}

void test_memcard_save_and_reload() {
    const std::filesystem::path tmp_mcr = "build/test_slot1.mcr";
    std::error_code ec;
    std::filesystem::remove(tmp_mcr, ec);

    {
        runtime::Runtime rt;
        runtime::CpuContext ctx;
        ctx.reset();
        rt.bios().set_trace(false);
        CHECK(rt.bios().attach_memcard_slot1(tmp_mcr), "MemoryCard attach & format creates .mcr");
        CHECK(std::filesystem::file_size(tmp_mcr) == 131072u, "MemoryCard file size == 128 KB");

        // Write "bu00:BASCUS-94467SPYRO3" at 0x80050000 and create a 1-block (8 KB) save file via B0(0x32).
        const char* path = "bu00:BASCUS-94467SPYRO3";
        for (u32 i = 0; path[i] != '\0'; ++i) rt.write8(ctx, 0x80050000u + i, static_cast<u8>(path[i]));
        rt.write8(ctx, 0x80050000u + 23u, 0);

        ctx.r[4] = 0x80050000u;
        ctx.r[5] = 0x00010202u; // O_CREAT | O_WRONLY | (1 block << 16)
        ctx.r[9] = 0x32u;       // B0(0x32) open
        rt.bios().try_handle_vector(ctx, rt.memory(), 0xB0u);
        const u32 fd = ctx.r[2];
        CHECK(fd != 0xFFFFFFFFu && fd >= 3u, "BIOS open(O_CREAT) returned valid fd");

        // Write test payload "SPYRO3SAVE!" via B0(0x35) write.
        const char* payload = "SPYRO3SAVE!";
        for (u32 i = 0; i < 12; ++i) rt.write8(ctx, 0x80050100u + i, static_cast<u8>(payload[i]));
        ctx.r[4] = fd; ctx.r[5] = 0x80050100u; ctx.r[6] = 12u; ctx.r[9] = 0x35u;
        rt.bios().try_handle_vector(ctx, rt.memory(), 0xB0u);
        CHECK(ctx.r[2] == 12u, "BIOS write wrote 12 bytes to bu00:");

        ctx.r[4] = fd; ctx.r[9] = 0x36u; // close
        rt.bios().try_handle_vector(ctx, rt.memory(), 0xB0u);
    }

    // Reload the exact .mcr file in a brand-new Runtime instance and verify persistence!
    {
        runtime::Runtime rt2;
        runtime::CpuContext ctx;
        ctx.reset();
        rt2.bios().set_trace(false);
        CHECK(rt2.bios().attach_memcard_slot1(tmp_mcr), "MemoryCard reloads existing .mcr");

        const char* pat = "bu00:*";
        for (u32 i = 0; i <= 6; ++i) rt2.write8(ctx, 0x80050000u + i, static_cast<u8>(pat[i]));
        ctx.r[4] = 0x80050000u; ctx.r[5] = 0x80050200u; ctx.r[9] = 0x42u; // firstfile
        rt2.bios().try_handle_vector(ctx, rt2.memory(), 0xB0u);
        CHECK(ctx.r[2] == 0x80050200u, "BIOS firstfile found saved Spyro 3 file after reload");
        CHECK(rt2.read32(ctx, 0x80050218u) == 8192u, "DIRENTRY size == 8192 bytes");

        const char* path = "bu00:BASCUS-94467SPYRO3";
        for (u32 i = 0; i <= 23; ++i) rt2.write8(ctx, 0x80050000u + i, static_cast<u8>(path[i]));
        ctx.r[4] = 0x80050000u; ctx.r[5] = 0x0001u; ctx.r[9] = 0x32u; // open O_RDONLY
        rt2.bios().try_handle_vector(ctx, rt2.memory(), 0xB0u);
        const u32 fd = ctx.r[2];
        CHECK(fd != 0xFFFFFFFFu, "BIOS open(O_RDONLY) reopened saved file");

        ctx.r[4] = fd; ctx.r[5] = 0x80050300u; ctx.r[6] = 12u; ctx.r[9] = 0x34u; // read
        rt2.bios().try_handle_vector(ctx, rt2.memory(), 0xB0u);
        CHECK(ctx.r[2] == 12u && rt2.read8(ctx, 0x80050300u) == 'S' && rt2.read8(ctx, 0x80050305u) == '3',
              "BIOS read recovered exact saved bytes after reload");
    }

    std::filesystem::remove(tmp_mcr, ec);
}

void test_playtest_logger_and_bmp() {
    const std::filesystem::path tmp_dir = "build/test_logs";
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);

    runtime::Runtime rt;
    runtime::CpuContext ctx;
    ctx.reset();
    // Draw a bright blue rectangle into display VRAM so BMP snapshot has non-zero pixels.
    rt.memory().gpu().write_gp1(0x08000001u); // 320x240 display mode
    rt.memory().gpu().write_gp0(0x02FF0000u); // FillRect blue
    rt.memory().gpu().write_gp0(0x00000000u);
    rt.memory().gpu().write_gp0(0x00200020u);

    runtime::PlaytestLogger logger;
    CHECK(logger.start(tmp_dir), "PlaytestLogger started session log");
    const auto snap = logger.capture_snapshot(rt, ctx, "UNIT_TEST");
    logger.stop(rt, ctx, "unit test");

    CHECK(!snap.empty() && std::filesystem::exists(snap), "PlaytestLogger wrote BMP screenshot");
    CHECK(std::filesystem::file_size(snap) == 54u + 320u * 3u * 240u, "BMP screenshot has exact 24-bit 320x240 size");
    std::ifstream bf(snap, std::ios::binary);
    char sig[2]{};
    bf.read(sig, 2);
    CHECK(sig[0] == 'B' && sig[1] == 'M', "BMP screenshot has valid BM header");
    CHECK(std::filesystem::exists(tmp_dir / "latest_session.log") &&
          std::filesystem::file_size(tmp_dir / "latest_session.log") > 100u,
          "PlaytestLogger wrote non-empty latest_session.log");

    // A second session keeps the first log as previous_session.log and does not reuse snap_001.bmp.
    runtime::PlaytestLogger logger2;
    CHECK(logger2.start(tmp_dir), "PlaytestLogger started a second session");
    CHECK(std::filesystem::exists(tmp_dir / "previous_session.log") &&
          std::filesystem::file_size(tmp_dir / "previous_session.log") > 100u,
          "previous session log kept as previous_session.log");
    const auto snap2 = logger2.capture_snapshot(rt, ctx, "UNIT_TEST");
    logger2.stop(rt, ctx, "unit test");
    CHECK(snap2.filename() == "snap_002.bmp" && std::filesystem::exists(snap), "F12 numbering continues; snap_001.bmp kept");
    CHECK(logger2.snapshot_count() == 1u, "snapshot_count() counts this session only");

    std::filesystem::remove_all(tmp_dir, ec);
}

void test_display_range_crop() {
    runtime::Runtime rt;
    auto& gpu = rt.memory().gpu();
    gpu.write_gp1(0x08000002u);                      // 512x240
    gpu.write_gp1(0x06000000u | 0x267u | (0xC67u << 12)); // Spyro 3's horizontal range (2560 cycles)
    gpu.write_gp1(0x07000000u | 0x10u | (0x100u << 10));  // 240 lines
    CHECK(gpu.visible_width() == 512u && gpu.visible_height() == 240u, "standard GP1 range shows the full 512x240 display");
    gpu.write_gp1(0x06000000u | 0x260u | (0xA60u << 12)); // 2048 cycles / 5 -> 409 -> 408 px (multiple of 4)
    gpu.write_gp1(0x07000000u | 0x18u | (0xF8u << 10));   // 224 lines
    CHECK(gpu.visible_width() == 408u, "narrow GP1(06h) range crops the right side");
    CHECK(gpu.visible_height() == 224u, "narrow GP1(07h) range crops the bottom");
    gpu.write_gp1(0x06000000u | 0x267u | (0xC67u << 12));
    gpu.write_gp1(0x07000000u | 0x10u | (0x100u << 10));
    const auto shown = gpu.shown_area(8.0f / 512.0f);
    CHECK(shown.x_begin == 8u && shown.x_end == 504u && shown.y_end == 240u, "edge mask blacks 8 of 512 px per side");
    const auto full = gpu.shown_area(0.0f);
    CHECK(full.x_begin == 0u && full.x_end == 512u, "no edge mask shows every column");
}

void test_progress_watch_warns_on_drop() {
    using runtime::ProgressWatch;
    runtime::Runtime rt;
    auto& m = rt.memory();
    ProgressWatch w;
    ProgressWatch::Change c;
    m.write32(runtime::kSpyro3GameStateAddr, 0);
    m.write32(ProgressWatch::kLevelIdAddr, 10);
    m.write32(ProgressWatch::kTotalGemsAddr, 120);
    m.write32(ProgressWatch::kTotalEggsAddr, 3);
    CHECK(w.on_vblank(rt, c) && c.to_level == 10 && c.gems == 120 && c.eggs == 3 && !c.gems_dropped, "first level logs totals");
    CHECK(!w.on_vblank(rt, c), "no line while the level stays the same");
    m.write32(ProgressWatch::kLevelIdAddr, 11);
    m.write32(ProgressWatch::kTotalGemsAddr, 100);
    CHECK(w.on_vblank(rt, c) && c.gems_dropped && !c.eggs_dropped, "gems going down is flagged");
    const auto lines = ProgressWatch::describe(c);
    CHECK(lines.size() == 2 && lines[1].rfind("[WARN] total gems went down", 0) == 0, "drop produces a [WARN] line");
    m.write32(runtime::kSpyro3GameStateAddr, 11); // title screen resets the baseline
    CHECK(!w.on_vblank(rt, c), "title screen logs nothing");
    m.write32(runtime::kSpyro3GameStateAddr, 0);
    m.write32(ProgressWatch::kTotalGemsAddr, 0);
    m.write32(ProgressWatch::kTotalEggsAddr, 0);
    CHECK(w.on_vblank(rt, c) && !c.gems_dropped && !c.eggs_dropped, "new game after the title is not a drop");
}

void test_fatal_paths_are_reported() {
    // 1. Invalid instruction inside an interpreter fallback -> FatalKind::InvalidInstruction.
    {
        runtime::Runtime rt;
        runtime::CpuContext ctx;
        ctx.reset();
        rt.write32(ctx, 0x80050000u, 0xFC000000u); // undefined opcode 0x3F
        ctx.r[29] = 0x801FFF00u;
        ctx.r[31] = 0x80050100u;
        rt.dispatch(ctx, 0x80050000u);
        CHECK(ctx.halted && rt.has_fatal() && rt.fatal_info().kind == runtime::FatalKind::InvalidInstruction,
              "invalid instruction in interpreter fallback raises a fatal error");
        CHECK(rt.stop_reason() == runtime::StopReason::Fatal, "fatal sets stop reason Fatal");
        CHECK(rt.fatal_summary_line().rfind("[FATAL] invalid instruction", 0) == 0, "fatal summary line starts with [FATAL]");
    }
    // 2. BREAK in interpreter -> FatalKind::Break, PC recorded.
    {
        runtime::Runtime rt;
        runtime::CpuContext ctx;
        ctx.reset();
        rt.write32(ctx, 0x80050000u, 0x0000000Du); // break
        ctx.r[31] = 0x80050100u;
        rt.dispatch(ctx, 0x80050000u);
        CHECK(rt.has_fatal() && rt.fatal_info().kind == runtime::FatalKind::Break && rt.fatal_info().pc == 0x80050000u,
              "BREAK in interpreter raises fatal with PC");
    }
    // 3. Unmapped target (not RAM, not a BIOS vector).
    {
        runtime::Runtime rt;
        runtime::CpuContext ctx;
        ctx.reset();
        rt.dispatch(ctx, 0x1F000000u);
        CHECK(rt.has_fatal() && rt.fatal_info().kind == runtime::FatalKind::UnmappedTarget, "unmapped target raises fatal");
    }
    // 4. Normal stop is not fatal; first reason wins.
    {
        runtime::Runtime rt;
        runtime::CpuContext ctx;
        ctx.reset();
        rt.request_stop(ctx, runtime::StopReason::PlayerQuit);
        rt.request_stop(ctx, runtime::StopReason::WindowClosed);
        CHECK(ctx.halted && !rt.has_fatal() && rt.stop_reason() == runtime::StopReason::PlayerQuit,
              "player quit is a normal stop and keeps the first reason");
    }
    // 5. Logger writes [FATAL] lines, crash_screen.bmp and a "Session Ended: FATAL ERROR" last line.
    {
        const std::filesystem::path tmp_dir = "build/test_logs_fatal";
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);
        runtime::Runtime rt;
        runtime::CpuContext ctx;
        ctx.reset();
        rt.memory().gpu().write_gp1(0x08000001u);
        rt.dispatch(ctx, 0x1F000000u);
        runtime::PlaytestLogger logger;
        CHECK(logger.start(tmp_dir), "logger started for fatal test");
        const auto bmp = logger.log_fatal(rt, ctx);
        logger.stop(rt, ctx, "FATAL ERROR (unmapped dispatch target)");
        CHECK(!bmp.empty() && std::filesystem::exists(tmp_dir / "crash_screen.bmp"), "fatal path saves crash_screen.bmp");
        std::ifstream lf(tmp_dir / "latest_session.log");
        std::string line, last;
        bool saw_fatal = false;
        while (std::getline(lf, line)) {
            if (line.find("[FATAL] unmapped dispatch target") != std::string::npos) saw_fatal = true;
            last = line;
        }
        CHECK(saw_fatal, "session log has a [FATAL] line with the reason");
        CHECK(last.find("Session Ended: FATAL ERROR") != std::string::npos, "last log line says the session ended with a fatal error");
        lf.close();
        std::filesystem::remove_all(tmp_dir, ec);
    }
}

} // namespace

int main() {
    test_mips_decoder();
    test_unaligned_and_div();
    test_gte_math();
    test_dma_otc_and_gpu_linked_list();
    test_cdrom_getid_and_test();
    test_interpreter_delay_slot_loop();
    test_spu_and_xa_audio();
    test_memcard_save_and_reload();
    test_playtest_logger_and_bmp();
    test_display_range_crop();
    test_progress_watch_warns_on_drop();
    test_fatal_paths_are_reported();

    if (g_failures == 0) {
        std::printf("ALL CORE TESTS PASSED!\n");
        return 0;
    }
    std::printf("%d TEST(S) FAILED!\n", g_failures);
    return 1;
}

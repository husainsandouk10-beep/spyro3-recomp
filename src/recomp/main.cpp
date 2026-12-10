#include "common/psx_disc.hpp"
#include "common/psx_exe.hpp"
#include "common/spyro_wad.hpp"
#include "mips/decoder.hpp"
#include "recomp/analyzer.hpp"
#include "recomp/emitter.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

using namespace spyro3;

// Minimal standalone SHA-256 for zero-dependency ROM verification.
std::string compute_sha256_hex(const u8* data, std::size_t len) {
    static constexpr u32 k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    auto rotr = [](u32 x, u32 n) { return (x >> n) | (x << (32u - n)); };
    u32 h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };

    const u64 bit_len = static_cast<u64>(len) * 8ull;
    const std::size_t padded_len = ((len + 9u + 63u) / 64u) * 64u;
    std::vector<u8> buf(padded_len, 0);
    if (len > 0) std::memcpy(buf.data(), data, len);
    buf[len] = 0x80u;
    for (int i = 0; i < 8; ++i) {
        buf[padded_len - 1u - i] = static_cast<u8>((bit_len >> (i * 8)) & 0xFFu);
    }

    for (std::size_t off = 0; off < padded_len; off += 64u) {
        u32 w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<u32>(buf[off + i * 4 + 0]) << 24) |
                   (static_cast<u32>(buf[off + i * 4 + 1]) << 16) |
                   (static_cast<u32>(buf[off + i * 4 + 2]) << 8)  |
                   (static_cast<u32>(buf[off + i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            const u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const u32 S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const u32 ch = (e & f) ^ ((~e) & g);
            const u32 t1 = hh + S1 + ch + k[i] + w[i];
            const u32 S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const u32 maj = (a & b) ^ (a & c) ^ (b & c);
            const u32 t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    char hex[65]{};
    for (int i = 0; i < 8; ++i) {
        std::snprintf(hex + i * 8, 9, "%08x", h[i]);
    }
    return hex;
}

constexpr const char* kSpyro3NtscV11ExeSha256 =
    "006363e485559dcd9a203fe71fe4267cb254d476ca59f04ee841048831ad969e";

void print_usage() {
    std::cout
        << "spyro3_recomp - Ground-up PS1 static recompiler for Spyro: Year of the Dragon\n\n"
        << "Usage:\n"
        << "  spyro3_recomp verify    <disc.bin | disc.cue>\n"
        << "  spyro3_recomp inspect   <disc.bin | disc.cue> [--scan-overlays]\n"
        << "  spyro3_recomp extract   <disc.bin | disc.cue> <out_dir>\n"
        << "  spyro3_recomp disasm    <disc.bin | SCUS_944.67> <hex_addr> [count]\n"
        << "  spyro3_recomp recompile <disc.bin | disc.cue | SCUS_944.67> <out_gen_dir>\n";
}

int cmd_verify(const std::filesystem::path& disc_path) {
    PsxDisc disc;
    std::string err;
    if (!disc.open(disc_path, &err)) {
        std::cerr << "[VERIFY FAILED] " << err << "\n";
        return 1;
    }

    if (disc.find_file("SCES_028.35")) {
        std::cerr << "[VERIFY FAILED] Detected Spyro 3 PAL (SCES_028.35).\n"
                  << "  This static recompiler currently targets Spyro: Year of the Dragon NTSC-U v1.1 (SCUS_944.67 Rev 1).\n";
        return 2;
    }

    auto exe_entry = disc.find_file("SCUS_944.67");
    if (!exe_entry) {
        std::cerr << "[VERIFY FAILED] SCUS_944.67 was not found on this disc.\n"
                  << "  Please select a valid Spyro: Year of the Dragon (USA, v1.1 / Rev 1) .bin or .cue image.\n";
        return 2;
    }

    if (!disc.find_file("WAD.WAD") || !disc.find_file("SPEECH.STR")) {
        std::cerr << "[VERIFY FAILED] Disc is missing WAD.WAD or SPEECH.STR (incomplete dump).\n";
        return 3;
    }

    std::vector<u8> raw;
    if (!disc.read_file(*exe_entry, raw)) {
        std::cerr << "[VERIFY FAILED] Could not read SCUS_944.67 from disc image.\n";
        return 4;
    }

    PsxExe exe;
    if (!PsxExe::load_from_bytes(raw, exe, &err)) {
        std::cerr << "[VERIFY FAILED] Invalid PS-X executable: " << err << "\n";
        return 4;
    }

    const std::string sha256 = compute_sha256_hex(raw.data(), raw.size());
    if (sha256 != kSpyro3NtscV11ExeSha256) {
        std::cerr << "[VERIFY FAILED] Found SCUS_944.67, but its SHA-256 does not match NTSC-U v1.1 (Rev 1).\n"
                  << "  Got     : " << sha256 << " (" << raw.size() << " bytes)\n"
                  << "  Expected: " << kSpyro3NtscV11ExeSha256 << " (380928 bytes)\n"
                  << "  Note: You may have Spyro 3 USA v1.0 (Rev 0); please use USA v1.1 (Rev 1).\n";
        return 5;
    }

    std::cout << "[VERIFY OK] Spyro: Year of the Dragon (NTSC-U v1.1 / SCUS_944.67)\n"
              << "  Format  : " << (disc.is_raw_2352() ? "MODE2/2352 raw BIN" : "ISO 2048") << "\n"
              << "  SHA-256 : " << sha256 << "\n"
              << "  Assets  : WAD.WAD + SPEECH.STR verified\n";
    return 0;
}

bool load_exe_from_path_or_disc(const std::filesystem::path& path, PsxExe& out_exe, std::string& err) {
    // Try direct PS-X EXE first.
    if (PsxExe::load_from_file(path, out_exe, &err)) {
        return true;
    }

    // Otherwise open as PS1 disc image and extract SCUS_944.67.
    PsxDisc disc;
    if (!disc.open(path, &err)) {
        return false;
    }
    auto exe_entry = disc.find_file("SCUS_944.67");
    if (!exe_entry) {
        err = "Could not find SCUS_944.67 on disc image.";
        return false;
    }
    std::vector<u8> raw;
    if (!disc.read_file(*exe_entry, raw)) {
        err = "Failed to read SCUS_944.67 from disc image.";
        return false;
    }
    return PsxExe::load_from_bytes(raw, out_exe, &err);
}

int cmd_inspect(const std::filesystem::path& bin_path, bool scan_overlays) {
    PsxDisc disc;
    std::string err;
    if (!disc.open(bin_path, &err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    std::cout << "=== PS1 Disc Image ===\n";
    std::cout << "Format       : " << (disc.is_raw_2352() ? "MODE2/2352 raw BIN" : "ISO 2048") << "\n";
    std::cout << "System ID    : " << disc.system_id() << "\n";
    std::cout << "Volume Space : " << disc.volume_sectors() << " sectors\n";
    std::cout << "Files (" << disc.files().size() << "):\n";
    for (const auto& f : disc.files()) {
        std::printf("  %-4s %-30s LBA=%-7u Size=%10u bytes\n",
            f.is_dir ? "DIR" : "FILE", f.path.c_str(), f.lba, f.size);
    }

    if (auto exe_entry = disc.find_file("SCUS_944.67")) {
        std::vector<u8> raw;
        PsxExe exe;
        if (disc.read_file(*exe_entry, raw) && PsxExe::load_from_bytes(raw, exe, &err)) {
            std::cout << "\n=== SCUS_944.67 (PS-X EXE) ===\n";
            std::printf("  PC0    : 0x%08X\n", exe.header.pc0);
            std::printf("  GP0    : 0x%08X\n", exe.header.gp0);
            std::printf("  Load   : 0x%08X .. 0x%08X (%zu bytes)\n", exe.load_start(), exe.load_end(), exe.payload.size());
            std::printf("  SP     : 0x%08X + 0x%08X\n", exe.header.s_addr, exe.header.s_size);
            std::printf("  Marker : %s\n", exe.header.marker.c_str());
        }
    }

    if (auto wad_entry = disc.find_file("WAD.WAD")) {
        SpyroWad wad;
        if (wad.parse_from_disc(disc, *wad_entry, &err)) {
            std::cout << "\n=== WAD.WAD ===\n";
            std::cout << "Top-level entries: " << wad.entries().size() << "\n";
            if (scan_overlays) {
                u32 overlay_hits = 0;
                u32 subwad_hits = 0;
                for (const auto& e : wad.entries()) {
                    if (e.size == 0) continue;
                    // Read first 16 KB to check sub-WAD table or direct MIPS overlay.
                    std::vector<u8> head;
                    const u64 probe_sz = std::min<u64>(e.size, 32768);
                    if (!disc.read_file_range(*wad_entry, e.offset, probe_sz, head)) continue;

                    std::vector<WadEntry> subs;
                    if (SpyroWad::try_parse_subwad_table(head, subs)) {
                        ++subwad_hits;
                        for (const auto& se : subs) {
                            if (se.size < 256 || se.size > 512 * 1024) continue;
                            std::vector<u8> sub_head;
                            if (disc.read_file_range(*wad_entry, static_cast<u64>(e.offset) + se.offset, std::min<u64>(se.size, 8192), sub_head)) {
                                if (SpyroWad::looks_like_mips_overlay(sub_head.data(), sub_head.size())) {
                                    ++overlay_hits;
                                }
                            }
                        }
                    } else if (SpyroWad::looks_like_mips_overlay(head.data(), head.size())) {
                        ++overlay_hits;
                    }
                }
                std::cout << "Detected sub-WAD containers : " << subwad_hits << "\n";
                std::cout << "Estimated MIPS code overlays: " << overlay_hits << "\n";
            }
        }
    }
    return 0;
}

int cmd_extract(const std::filesystem::path& bin_path, const std::filesystem::path& out_dir) {
    PsxDisc disc;
    std::string err;
    if (!disc.open(bin_path, &err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    std::filesystem::create_directories(out_dir);
    for (const char* name : {"SYSTEM.CNF", "SCUS_944.67"}) {
        auto entry = disc.find_file(name);
        if (!entry) {
            std::cerr << "Warning: missing " << name << "\n";
            continue;
        }
        std::vector<u8> data;
        if (!disc.read_file(*entry, data)) {
            std::cerr << "Error reading " << name << "\n";
            return 1;
        }
        std::ofstream out(out_dir / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        std::cout << "Extracted " << name << " (" << data.size() << " bytes) -> " << (out_dir / name).string() << "\n";
    }
    return 0;
}

int cmd_disasm(const std::filesystem::path& input_path, u32 start_addr, u32 count) {
    PsxExe exe;
    std::string err;
    if (!load_exe_from_path_or_disc(input_path, exe, err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }
    for (u32 i = 0; i < count; ++i) {
        const u32 pc = start_addr + i * 4;
        if (!exe.contains_addr(pc)) break;
        const u32 raw = exe.read_word(pc);
        const auto insn = mips::decode(raw, pc);
        std::printf("0x%08X:  %08X  %s\n", pc, raw, mips::disassemble(insn).c_str());
    }
    return 0;
}

int cmd_recompile(const std::filesystem::path& input_path, const std::filesystem::path& out_dir) {
    PsxExe exe;
    std::string err;
    if (!load_exe_from_path_or_disc(input_path, exe, err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    std::cout << "Analyzing SCUS_944.67 (0x" << std::hex << exe.load_start()
              << "..0x" << exe.load_end() << ", entry=0x" << exe.header.pc0 << std::dec << ")...\n";

    recomp::Analyzer analyzer;
    auto analysis = analyzer.analyze(exe);

    std::cout << "Discovered functions     : " << analysis.functions.size() << "\n";
    std::cout << "Reachable instructions   : " << analysis.total_instructions << "\n";
    std::cout << "Functions using GTE      : " << analysis.gte_functions << "\n";
    std::cout << "Functions w/ indirect jr : " << analysis.indirect_jump_functions << "\n";

    recomp::Emitter emitter;
    recomp::EmitOptions opts;
    if (!emitter.emit_project(exe, analysis, out_dir, opts, &err)) {
        std::cerr << "Emit error: " << err << "\n";
        return 1;
    }

    std::cout << "Generated C++20 recompilation output in: " << out_dir.string() << "\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }

    const std::string cmd = argv[1];
    if (cmd == "verify") {
        return cmd_verify(argv[2]);
    }
    if (cmd == "inspect") {
        bool scan_overlays = (argc >= 4 && std::string(argv[3]) == "--scan-overlays");
        return cmd_inspect(argv[2], scan_overlays);
    }
    if (cmd == "extract" && argc >= 4) {
        return cmd_extract(argv[2], argv[3]);
    }
    if (cmd == "disasm" && argc >= 4) {
        const u32 addr = static_cast<u32>(std::stoul(argv[3], nullptr, 16));
        const u32 count = (argc >= 5) ? static_cast<u32>(std::stoul(argv[4])) : 24u;
        return cmd_disasm(argv[2], addr, count);
    }
    if (cmd == "recompile" && argc >= 4) {
        return cmd_recompile(argv[2], argv[3]);
    }

    print_usage();
    return 1;
}

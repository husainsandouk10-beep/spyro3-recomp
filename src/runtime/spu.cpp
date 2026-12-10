#include "runtime/spu.hpp"

#include <algorithm>
#include <cstdio>

namespace spyro3::runtime {

namespace {

constexpr s32 kAdpcmPos[5] = {0, 60, 115, 98, 122};
constexpr s32 kAdpcmNeg[5] = {0, 0, -52, -55, -60};

// Authentic PlayStation 1 SPU 4-point Gaussian interpolation LUT (512 entries, Nocash PSX-SPX).
constexpr s16 kGauss[512] = {
    -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001,
    -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001,
     0x000,  0x000,  0x000,  0x000,  0x000,  0x000,  0x000,  0x001,
     0x001,  0x001,  0x001,  0x002,  0x002,  0x002,  0x003,  0x003,
     0x003,  0x004,  0x004,  0x005,  0x005,  0x006,  0x007,  0x007,
     0x008,  0x009,  0x009,  0x00A,  0x00B,  0x00C,  0x00D,  0x00E,
     0x00F,  0x010,  0x011,  0x012,  0x013,  0x015,  0x016,  0x018,
     0x019,  0x01B,  0x01C,  0x01E,  0x020,  0x021,  0x023,  0x025,
     0x027,  0x029,  0x02C,  0x02E,  0x030,  0x033,  0x035,  0x038,
     0x03A,  0x03D,  0x040,  0x043,  0x046,  0x049,  0x04D,  0x050,
     0x054,  0x057,  0x05B,  0x05F,  0x063,  0x067,  0x06B,  0x06F,
     0x074,  0x078,  0x07D,  0x082,  0x087,  0x08C,  0x091,  0x096,
     0x09C,  0x0A1,  0x0A7,  0x0AD,  0x0B3,  0x0BA,  0x0C0,  0x0C7,
     0x0CD,  0x0D4,  0x0DB,  0x0E3,  0x0EA,  0x0F2,  0x0FA,  0x101,
     0x10A,  0x112,  0x11B,  0x123,  0x12C,  0x135,  0x13F,  0x148,
     0x152,  0x15C,  0x166,  0x171,  0x17B,  0x186,  0x191,  0x19C,
     0x1A8,  0x1B4,  0x1C0,  0x1CC,  0x1D9,  0x1E5,  0x1F2,  0x200,
     0x20D,  0x21B,  0x229,  0x237,  0x246,  0x255,  0x264,  0x273,
     0x283,  0x293,  0x2A3,  0x2B4,  0x2C4,  0x2D6,  0x2E7,  0x2F9,
     0x30B,  0x31D,  0x330,  0x343,  0x356,  0x36A,  0x37E,  0x392,
     0x3A7,  0x3BC,  0x3D1,  0x3E7,  0x3FC,  0x413,  0x42A,  0x441,
     0x458,  0x470,  0x488,  0x4A0,  0x4B9,  0x4D2,  0x4EC,  0x506,
     0x520,  0x53B,  0x556,  0x572,  0x58E,  0x5AA,  0x5C7,  0x5E4,
     0x601,  0x61F,  0x63E,  0x65C,  0x67C,  0x69B,  0x6BB,  0x6DC,
     0x6FD,  0x71E,  0x740,  0x762,  0x784,  0x7A7,  0x7CB,  0x7EF,
     0x813,  0x838,  0x85D,  0x883,  0x8A9,  0x8D0,  0x8F7,  0x91E,
     0x946,  0x96F,  0x998,  0x9C1,  0x9EB,  0xA16,  0xA40,  0xA6C,
     0xA98,  0xAC4,  0xAF1,  0xB1E,  0xB4C,  0xB7A,  0xBA9,  0xBD8,
     0xC07,  0xC38,  0xC68,  0xC99,  0xCCB,  0xCFD,  0xD30,  0xD63,
     0xD97,  0xDCB,  0xE00,  0xE35,  0xE6B,  0xEA1,  0xED7,  0xF0F,
     0xF46,  0xF7F,  0xFB7,  0xFF1,  0x102A, 0x1065, 0x109F, 0x10DB,
     0x1116, 0x1153, 0x118F, 0x11CD, 0x120B, 0x1249, 0x1288, 0x12C7,
     0x1307, 0x1347, 0x1388, 0x13C9, 0x140B, 0x144D, 0x1490, 0x14D4,
     0x1517, 0x155C, 0x15A0, 0x15E6, 0x162C, 0x1672, 0x16B9, 0x1700,
     0x1747, 0x1790, 0x17D8, 0x1821, 0x186B, 0x18B5, 0x1900, 0x194B,
     0x1996, 0x19E2, 0x1A2E, 0x1A7B, 0x1AC8, 0x1B16, 0x1B64, 0x1BB3,
     0x1C02, 0x1C51, 0x1CA1, 0x1CF1, 0x1D42, 0x1D93, 0x1DE5, 0x1E37,
     0x1E89, 0x1EDC, 0x1F2F, 0x1F82, 0x1FD6, 0x202A, 0x207F, 0x20D4,
     0x2129, 0x217F, 0x21D5, 0x222C, 0x2282, 0x22DA, 0x2331, 0x2389,
     0x23E1, 0x2439, 0x2492, 0x24EB, 0x2545, 0x259E, 0x25F8, 0x2653,
     0x26AD, 0x2708, 0x2763, 0x27BE, 0x281A, 0x2876, 0x28D2, 0x292E,
     0x298B, 0x29E7, 0x2A44, 0x2AA1, 0x2AFF, 0x2B5C, 0x2BBA, 0x2C18,
     0x2C76, 0x2CD4, 0x2D33, 0x2D91, 0x2DF0, 0x2E4F, 0x2EAE, 0x2F0D,
     0x2F6C, 0x2FCC, 0x302B, 0x308B, 0x30EA, 0x314A, 0x31AA, 0x3209,
     0x3269, 0x32C9, 0x3329, 0x3389, 0x33E9, 0x3449, 0x34A9, 0x3509,
     0x3569, 0x35C9, 0x3629, 0x3689, 0x36E8, 0x3748, 0x37A8, 0x3807,
     0x3867, 0x38C6, 0x3926, 0x3985, 0x39E4, 0x3A43, 0x3AA2, 0x3B00,
     0x3B5F, 0x3BBD, 0x3C1B, 0x3C79, 0x3CD7, 0x3D35, 0x3D92, 0x3DEF,
     0x3E4C, 0x3EA9, 0x3F05, 0x3F62, 0x3FBD, 0x4019, 0x4074, 0x40D0,
     0x412A, 0x4185, 0x41DF, 0x4239, 0x4292, 0x42EB, 0x4344, 0x439C,
     0x43F4, 0x444C, 0x44A3, 0x44FA, 0x4550, 0x45A6, 0x45FC, 0x4651,
     0x46A6, 0x46FA, 0x474E, 0x47A1, 0x47F4, 0x4846, 0x4898, 0x48E9,
     0x493A, 0x498A, 0x49D9, 0x4A29, 0x4A77, 0x4AC5, 0x4B13, 0x4B5F,
     0x4BAC, 0x4BF7, 0x4C42, 0x4C8D, 0x4CD7, 0x4D20, 0x4D68, 0x4DB0,
     0x4DF7, 0x4E3E, 0x4E84, 0x4EC9, 0x4F0E, 0x4F52, 0x4F95, 0x4FD7,
     0x5019, 0x505A, 0x509A, 0x50DA, 0x5118, 0x5156, 0x5194, 0x51D0,
     0x520C, 0x5247, 0x5281, 0x52BA, 0x52F3, 0x532A, 0x5361, 0x5397,
     0x53CC, 0x5401, 0x5434, 0x5467, 0x5499, 0x54CA, 0x54FA, 0x5529,
     0x5558, 0x5585, 0x55B2, 0x55DE, 0x5609, 0x5632, 0x565B, 0x5684,
     0x56AB, 0x56D1, 0x56F6, 0x571B, 0x573E, 0x5761, 0x5782, 0x57A3,
     0x57C3, 0x57E2, 0x57FF, 0x581C, 0x5838, 0x5853, 0x586D, 0x5886,
     0x589E, 0x58B5, 0x58CB, 0x58E0, 0x58F4, 0x5907, 0x5919, 0x592A,
     0x593A, 0x5949, 0x5958, 0x5965, 0x5971, 0x597C, 0x5986, 0x598F,
     0x5997, 0x599E, 0x59A4, 0x59A9, 0x59AD, 0x59B0, 0x59B2, 0x59B3,
};

inline s16 clamp_s16(s32 v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return static_cast<s16>(v);
}

} // namespace

Spu::Spu()
    : ram_(kRamSize, 0),
      cd_ring_(kCdRingFrames * 2, 0) {
    reset();
}

void Spu::reset() {
    std::fill(ram_.begin(), ram_.end(), u8{0});
    voices_.fill(Voice{});
    reverb_regs_.fill(0);

    main_vol_l_reg_ = 0;
    main_vol_r_reg_ = 0;
    main_vol_l_ = 0;
    main_vol_r_ = 0;
    reverb_vol_l_ = 0;
    reverb_vol_r_ = 0;

    kon_reg_ = 0;
    koff_reg_ = 0;
    pmon_ = 0;
    non_ = 0;
    eon_ = 0;
    endx_ = 0;

    mbase_ = 0;
    irq_addr_ = 0;
    transfer_addr_reg_ = 0;
    cur_transfer_addr_ = 0;
    spu_cnt_ = 0;
    spu_dma_cnt_ = 0x0004;

    cd_vol_l_ = 0;
    cd_vol_r_ = 0;
    ext_vol_l_ = 0;
    ext_vol_r_ = 0;

    noise_level_ = 1;
    noise_timer_ = 0;

    reverb_cur_addr_ = 0;
    reverb_phase_ = false;
    rev_out_l_ = 0;
    rev_out_r_ = 0;
    rev_prev_l_ = 0;
    rev_prev_r_ = 0;
    reverb_samples_ = 0;

    cd_read_pos_ = 0;
    cd_write_pos_ = 0;
    cd_count_ = 0;
    cd_primed_ = false;
    cd_unprimed_idle_calls_ = 0;
    cd_frames_pushed_last_gen_ = 0;
    cd_last_l_ = 0;
    cd_last_r_ = 0;

    dma_bytes_written_ = 0;
    key_on_count_ = 0;
    cd_frames_pushed_ = 0;
    cd_underruns_ = 0;
    non_zero_samples_ = 0;
}

s16 Spu::decode_vol_reg(u16 reg) {
    if ((reg & 0x8000u) == 0) {
        // Fixed 15-bit signed volume: sign-extend bit 14 and scale x2 to 16-bit signed.
        s32 v = static_cast<s32>(reg & 0x7FFFu);
        if (v & 0x4000) v |= ~0x7FFF;
        return clamp_s16(v * 2);
    }
    // Sweep mode: approximate target volume cleanly.
    const bool dec = (reg & 0x2000u) != 0;
    return dec ? 0 : 0x7FFF;
}

void Spu::key_on_voice(int v) {
    if (v < 0 || v >= kNumVoices) return;
    Voice& vc = voices_[v];
    vc.active = true;
    vc.cur_addr = (static_cast<u32>(vc.start_addr) * 8u) & (kRamSize - 1u);
    vc.pitch_counter = 0;
    vc.old = 0;
    vc.older = 0;
    vc.pcm_window.fill(0);
    vc.block_decoded = false;
    vc.block_flags = 0;
    vc.adsr_phase = AdsrPhase::Attack;
    vc.adsr_level = 0;
    vc.adsr_counter = 0;
    endx_ &= ~(1u << v);
    ++key_on_count_;

    // On real PS1 hardware the SPU ticks at 44.1 kHz (~768 CPU cycles/sample), so within microseconds
    // of KON the first block is decoded and ADSR Attack has already raised adsr_level > 0.
    // Stepping once immediately prevents games that poll ADSR_VOL (0x1F801C0C) within the same VBlank
    // from thinking the voice already finished and prematurely issuing KOFF!
    decode_adpcm_block(vc);
    step_adsr(vc);
    if (vc.adsr_level <= 0) vc.adsr_level = 1;

    if (log_) {
        std::printf("[SPU KON v=%02d] addr=0x%05X pitch=0x%04X vol=(%d,%d) rawVol=(0x%04X,0x%04X) adsr=(0x%04X,0x%04X) non=%d pmon=%d spucnt=0x%04X mvol=(%d,%d)\n",
            v, vc.cur_addr, vc.pitch, vc.cur_vol_l, vc.cur_vol_r, vc.vol_l_reg, vc.vol_r_reg,
            vc.adsr_lo, vc.adsr_hi, (non_ >> v) & 1u, (pmon_ >> v) & 1u, spu_cnt_, main_vol_l_, main_vol_r_);
    }
}

void Spu::key_off_voice(int v) {
    if (v < 0 || v >= kNumVoices) return;
    Voice& vc = voices_[v];
    if (log_ && v == 0 && vc.active) {
        std::printf("[SPU KOFF v=00] cur_addr=0x%05X adsr_lvl=%d\n", vc.cur_addr, vc.adsr_level);
    }
    if (vc.active && vc.adsr_phase != AdsrPhase::Off) {
        vc.adsr_phase = AdsrPhase::Release;
    }
}

void Spu::decode_adpcm_block(Voice& vc) {
    // SPU ADPCM blocks can start at ANY 8-byte aligned address (not just 16-byte aligned!).
    constexpr u32 kMask = kRamSize - 1u;
    const u32 addr = vc.cur_addr & (kRamSize - 8u);
    const u8 shift_filter = ram_[addr & kMask];
    const u8 flags = ram_[(addr + 1u) & kMask];

    u32 shift = shift_filter & 0x0Fu;
    if (shift > 12u) shift = 9u;
    u32 filter = (shift_filter >> 4) & 0x07u;
    if (filter > 4u) filter = 4u;

    vc.block_flags = flags;
    if ((flags & 0x04u) != 0) {
        vc.repeat_addr = static_cast<u16>((addr >> 3) & 0xFFFFu);
    }

    // Preserve last 3 samples from previous block for glitch-free 4-point Gaussian interpolation.
    vc.pcm_window[0] = vc.pcm_window[28];
    vc.pcm_window[1] = vc.pcm_window[29];
    vc.pcm_window[2] = vc.pcm_window[30];

    const s32 f0 = kAdpcmPos[filter];
    const s32 f1 = kAdpcmNeg[filter];
    s32 old = vc.old;
    s32 older = vc.older;

    for (int i = 0; i < 14; ++i) {
        const u8 byte = ram_[(addr + 2u + static_cast<u32>(i)) & kMask];
        for (int nib = 0; nib < 2; ++nib) {
            const u32 n = (nib == 0) ? (byte & 0x0Fu) : ((byte >> 4) & 0x0Fu);
            const s32 signed_n = static_cast<s32>(static_cast<s16>(n << 12)) >> shift;
            const s32 predicted = (old * f0 + older * f1 + 32) >> 6;
            const s32 sample = clamp_s16(signed_n + predicted);
            vc.pcm_window[static_cast<std::size_t>(3 + i * 2 + nib)] = static_cast<s16>(sample);
            older = old;
            old = sample;
        }
    }

    vc.old = static_cast<s16>(old);
    vc.older = static_cast<s16>(older);
    vc.block_decoded = true;
}

void Spu::step_adsr(Voice& vc) {
    if (vc.adsr_phase == AdsrPhase::Off) {
        vc.adsr_level = 0;
        vc.active = false;
        return;
    }

    bool exp_mode = false;
    bool decreasing = false;
    int shift = 0;
    int step_bits = 0;

    switch (vc.adsr_phase) {
        case AdsrPhase::Attack:
            exp_mode = (vc.adsr_lo & 0x8000u) != 0;
            shift = (vc.adsr_lo >> 10) & 0x1F;
            step_bits = (vc.adsr_lo >> 8) & 0x03;
            decreasing = false;
            break;
        case AdsrPhase::Decay:
            exp_mode = true;
            shift = (vc.adsr_lo >> 4) & 0x0F;
            step_bits = 0;
            decreasing = true;
            break;
        case AdsrPhase::Sustain:
            exp_mode = (vc.adsr_hi & 0x8000u) != 0;
            decreasing = (vc.adsr_hi & 0x4000u) != 0;
            shift = (vc.adsr_hi >> 8) & 0x1F;
            step_bits = (vc.adsr_hi >> 6) & 0x03;
            if (shift == 31) return; // Infinite sustain
            break;
        case AdsrPhase::Release:
            exp_mode = (vc.adsr_hi & 0x0020u) != 0;
            shift = vc.adsr_hi & 0x1F;
            step_bits = 0;
            decreasing = true;
            break;
        case AdsrPhase::Off:
            return;
    }

    s32 step_base = decreasing ? (-8 + step_bits) : (7 - step_bits);
    s32 cycles = (shift > 11) ? (1 << std::min(shift - 11, 20)) : 1;
    s32 step = (shift < 11) ? (step_base << (11 - shift)) : step_base;

    if (exp_mode && !decreasing && vc.adsr_level > 0x6000) {
        cycles *= 4;
    }

    if (--vc.adsr_counter > 0) {
        return;
    }
    vc.adsr_counter = cycles;

    if (exp_mode && decreasing) {
        step = (step * vc.adsr_level) >> 15;
        if (step == 0 && step_base < 0) step = -1;
    }

    vc.adsr_level += step;

    if (vc.adsr_phase == AdsrPhase::Attack) {
        if (vc.adsr_level >= 0x7FFF) {
            vc.adsr_level = 0x7FFF;
            vc.adsr_phase = AdsrPhase::Decay;
            vc.adsr_counter = 0;
        }
    } else if (vc.adsr_phase == AdsrPhase::Decay) {
        const s32 sustain_lvl = std::min<s32>(0x7FFF, ((vc.adsr_lo & 0x0F) + 1) * 0x800);
        if (vc.adsr_level <= sustain_lvl) {
            vc.adsr_level = std::max<s32>(0, vc.adsr_level);
            vc.adsr_phase = AdsrPhase::Sustain;
            vc.adsr_counter = 0;
        }
    } else if (vc.adsr_phase == AdsrPhase::Sustain) {
        vc.adsr_level = std::clamp<s32>(vc.adsr_level, 0, 0x7FFF);
    } else if (vc.adsr_phase == AdsrPhase::Release) {
        if (vc.adsr_level <= 0) {
            vc.adsr_level = 0;
            vc.adsr_phase = AdsrPhase::Off;
            vc.active = false;
        }
    }
}

u16 Spu::read16(u32 phys_addr) {
    // Voice registers: 0x1F801C00..0x1F801D7F
    if (phys_addr >= 0x1F801C00u && phys_addr < 0x1F801D80u) {
        const int v = static_cast<int>((phys_addr - 0x1F801C00u) >> 4);
        const Voice& vc = voices_[v];
        switch (phys_addr & 0x0Fu) {
            case 0x0: return vc.vol_l_reg;
            case 0x2: return vc.vol_r_reg;
            case 0x4: return vc.pitch;
            case 0x6: return vc.start_addr;
            case 0x8: return vc.adsr_lo;
            case 0xA: return vc.adsr_hi;
            case 0xC: return static_cast<u16>(vc.adsr_level & 0x7FFF);
            case 0xE: return vc.repeat_addr;
            default:  return 0;
        }
    }

    // Current voice volume readback: 0x1F801E00..0x1F801E5F
    if (phys_addr >= 0x1F801E00u && phys_addr < 0x1F801E60u) {
        const int v = static_cast<int>((phys_addr - 0x1F801E00u) >> 2);
        return ((phys_addr & 2u) == 0)
            ? static_cast<u16>(voices_[v].cur_vol_l)
            : static_cast<u16>(voices_[v].cur_vol_r);
    }

    // Reverb registers: 0x1F801DC0..0x1F801DFF
    if (phys_addr >= 0x1F801DC0u && phys_addr < 0x1F801E00u) {
        return reverb_regs_[(phys_addr - 0x1F801DC0u) >> 1];
    }

    switch (phys_addr) {
        case 0x1F801D80u: return main_vol_l_reg_;
        case 0x1F801D82u: return main_vol_r_reg_;
        case 0x1F801D84u: return reverb_vol_l_;
        case 0x1F801D86u: return reverb_vol_r_;
        case 0x1F801D88u: return static_cast<u16>(kon_reg_ & 0xFFFFu);
        case 0x1F801D8Au: return static_cast<u16>((kon_reg_ >> 16) & 0x00FFu);
        case 0x1F801D8Cu: return static_cast<u16>(koff_reg_ & 0xFFFFu);
        case 0x1F801D8Eu: return static_cast<u16>((koff_reg_ >> 16) & 0x00FFu);
        case 0x1F801D90u: return static_cast<u16>(pmon_ & 0xFFFFu);
        case 0x1F801D92u: return static_cast<u16>((pmon_ >> 16) & 0x00FFu);
        case 0x1F801D94u: return static_cast<u16>(non_ & 0xFFFFu);
        case 0x1F801D96u: return static_cast<u16>((non_ >> 16) & 0x00FFu);
        case 0x1F801D98u: return static_cast<u16>(eon_ & 0xFFFFu);
        case 0x1F801D9Au: return static_cast<u16>((eon_ >> 16) & 0x00FFu);
        case 0x1F801D9Cu: return static_cast<u16>(endx_ & 0xFFFFu);
        case 0x1F801D9Eu: return static_cast<u16>((endx_ >> 16) & 0x00FFu);
        case 0x1F801DA2u: return mbase_;
        case 0x1F801DA4u: return irq_addr_;
        case 0x1F801DA6u: return transfer_addr_reg_;
        case 0x1F801DAAu: return spu_cnt_;
        case 0x1F801DACu: return spu_dma_cnt_;
        case 0x1F801DAEu: return static_cast<u16>(spu_cnt_ & 0x003Fu); // Lower 6 bits + DMA ready
        case 0x1F801DB0u: return static_cast<u16>(cd_vol_l_);
        case 0x1F801DB2u: return static_cast<u16>(cd_vol_r_);
        case 0x1F801DB4u: return static_cast<u16>(ext_vol_l_);
        case 0x1F801DB6u: return static_cast<u16>(ext_vol_r_);
        case 0x1F801DB8u: return static_cast<u16>(main_vol_l_);
        case 0x1F801DBAu: return static_cast<u16>(main_vol_r_);
        default:          return 0;
    }
}

void Spu::write16(u32 phys_addr, u16 val) {
    // Voice registers: 0x1F801C00..0x1F801D7F
    if (phys_addr >= 0x1F801C00u && phys_addr < 0x1F801D80u) {
        const int v = static_cast<int>((phys_addr - 0x1F801C00u) >> 4);
        Voice& vc = voices_[v];
        switch (phys_addr & 0x0Fu) {
            case 0x0:
                vc.vol_l_reg = val;
                vc.cur_vol_l = decode_vol_reg(val);
                break;
            case 0x2:
                vc.vol_r_reg = val;
                vc.cur_vol_r = decode_vol_reg(val);
                break;
            case 0x4:
                vc.pitch = val;
                break;
            case 0x6:
                vc.start_addr = val;
                break;
            case 0x8:
                vc.adsr_lo = val;
                break;
            case 0xA:
                vc.adsr_hi = val;
                break;
            case 0xC:
                vc.adsr_level = static_cast<s16>(val);
                break;
            case 0xE:
                vc.repeat_addr = val;
                vc.repeat_addr_written = true;
                break;
            default:
                break;
        }
        return;
    }

    // Reverb registers: 0x1F801DC0..0x1F801DFF
    if (phys_addr >= 0x1F801DC0u && phys_addr < 0x1F801E00u) {
        reverb_regs_[(phys_addr - 0x1F801DC0u) >> 1] = val;
        return;
    }

    switch (phys_addr) {
        case 0x1F801D80u:
            main_vol_l_reg_ = val;
            main_vol_l_ = decode_vol_reg(val);
            break;
        case 0x1F801D82u:
            main_vol_r_reg_ = val;
            main_vol_r_ = decode_vol_reg(val);
            break;
        case 0x1F801D84u: reverb_vol_l_ = val; break;
        case 0x1F801D86u: reverb_vol_r_ = val; break;
        case 0x1F801D88u:
            kon_reg_ = (kon_reg_ & 0xFFFF0000u) | val;
            for (int v = 0; v < 16; ++v) {
                if (val & (1u << v)) key_on_voice(v);
            }
            break;
        case 0x1F801D8Au:
            kon_reg_ = (kon_reg_ & 0x0000FFFFu) | (static_cast<u32>(val & 0x00FFu) << 16);
            for (int v = 0; v < 8; ++v) {
                if (val & (1u << v)) key_on_voice(16 + v);
            }
            break;
        case 0x1F801D8Cu:
            koff_reg_ = (koff_reg_ & 0xFFFF0000u) | val;
            for (int v = 0; v < 16; ++v) {
                if (val & (1u << v)) key_off_voice(v);
            }
            break;
        case 0x1F801D8Eu:
            koff_reg_ = (koff_reg_ & 0x0000FFFFu) | (static_cast<u32>(val & 0x00FFu) << 16);
            for (int v = 0; v < 8; ++v) {
                if (val & (1u << v)) key_off_voice(16 + v);
            }
            break;
        case 0x1F801D90u: pmon_ = (pmon_ & 0xFFFF0000u) | (val & 0xFFFEu); break;
        case 0x1F801D92u: pmon_ = (pmon_ & 0x0000FFFFu) | (static_cast<u32>(val & 0x00FFu) << 16); break;
        case 0x1F801D94u: non_ = (non_ & 0xFFFF0000u) | val; break;
        case 0x1F801D96u: non_ = (non_ & 0x0000FFFFu) | (static_cast<u32>(val & 0x00FFu) << 16); break;
        case 0x1F801D98u: eon_ = (eon_ & 0xFFFF0000u) | val; break;
        case 0x1F801D9Au: eon_ = (eon_ & 0x0000FFFFu) | (static_cast<u32>(val & 0x00FFu) << 16); break;
        case 0x1F801DA2u:
            mbase_ = val;
            reverb_cur_addr_ = (static_cast<u32>(val) * 8u) & (kRamSize - 2u);
            break;
        case 0x1F801DA4u: irq_addr_ = val; break;
        case 0x1F801DA6u:
            transfer_addr_reg_ = val;
            cur_transfer_addr_ = (static_cast<u32>(val) * 8u) & (kRamSize - 1u);
            if (log_) std::printf("[SPU XFER_ADDR] 0x%05X\n", cur_transfer_addr_);
            break;
        case 0x1F801DA8u: {
            const u32 a = cur_transfer_addr_ & (kRamSize - 2u);
            write_le16(&ram_[a], val);
            cur_transfer_addr_ = (cur_transfer_addr_ + 2u) & (kRamSize - 1u);
            dma_bytes_written_ += 2u;
            break;
        }
        case 0x1F801DAAu:
            spu_cnt_ = val;
            if (log_) std::printf("[SPU CNT] 0x%04X\n", val);
            break;
        case 0x1F801DACu: spu_dma_cnt_ = val; break;
        case 0x1F801DB0u: cd_vol_l_ = static_cast<s16>(val); break;
        case 0x1F801DB2u: cd_vol_r_ = static_cast<s16>(val); break;
        case 0x1F801DB4u: ext_vol_l_ = static_cast<s16>(val); break;
        case 0x1F801DB6u: ext_vol_r_ = static_cast<s16>(val); break;
        default: break;
    }
}

u32 Spu::read32(u32 phys_addr) {
    const u16 lo = read16(phys_addr);
    const u16 hi = read16(phys_addr + 2u);
    return static_cast<u32>(lo) | (static_cast<u32>(hi) << 16);
}

void Spu::write32(u32 phys_addr, u32 val) {
    write16(phys_addr, static_cast<u16>(val & 0xFFFFu));
    write16(phys_addr + 2u, static_cast<u16>(val >> 16));
}

void Spu::dma_write_word(u32 word) {
    const u32 a0 = cur_transfer_addr_ & (kRamSize - 2u);
    write_le16(&ram_[a0], static_cast<u16>(word & 0xFFFFu));
    cur_transfer_addr_ = (cur_transfer_addr_ + 2u) & (kRamSize - 1u);

    const u32 a1 = cur_transfer_addr_ & (kRamSize - 2u);
    write_le16(&ram_[a1], static_cast<u16>(word >> 16));
    cur_transfer_addr_ = (cur_transfer_addr_ + 2u) & (kRamSize - 1u);

    dma_bytes_written_ += 4u;
}

u32 Spu::dma_read_word() {
    const u32 a0 = cur_transfer_addr_ & (kRamSize - 2u);
    const u16 lo = read_le16(&ram_[a0]);
    cur_transfer_addr_ = (cur_transfer_addr_ + 2u) & (kRamSize - 1u);

    const u32 a1 = cur_transfer_addr_ & (kRamSize - 2u);
    const u16 hi = read_le16(&ram_[a1]);
    cur_transfer_addr_ = (cur_transfer_addr_ + 2u) & (kRamSize - 1u);

    return static_cast<u32>(lo) | (static_cast<u32>(hi) << 16);
}

void Spu::push_cd_audio(s16 left, s16 right) {
    ++cd_frames_pushed_;
    if (cd_count_ >= kCdRingFrames) {
        // Drop oldest sample if ring is full so audio never lags behind video.
        cd_read_pos_ = (cd_read_pos_ + 1) % kCdRingFrames;
        --cd_count_;
    }
    cd_ring_[cd_write_pos_ * 2 + 0] = left;
    cd_ring_[cd_write_pos_ * 2 + 1] = right;
    cd_write_pos_ = (cd_write_pos_ + 1) % kCdRingFrames;
    ++cd_count_;
    if (!cd_primed_ && cd_count_ >= kCdPrebufferFrames) {
        cd_primed_ = true;
        cd_unprimed_idle_calls_ = 0;
    }
}

s16 Spu::rev_read(u32 rel_addr_8) const {
    const u32 base = static_cast<u32>(mbase_) * 8u;
    if (base >= kRamSize - 2u) return 0;
    const u32 work_size = kRamSize - base;
    const u32 cur_off = (reverb_cur_addr_ >= base) ? (reverb_cur_addr_ - base) : 0u;
    const u32 addr = base + ((cur_off + rel_addr_8 * 8u) % work_size);
    return static_cast<s16>(read_le16(&ram_[addr & (kRamSize - 2u)]));
}

void Spu::rev_write(u32 rel_addr_8, s16 val) {
    if ((spu_cnt_ & 0x0080u) == 0) return; // Only write to SPU RAM when Reverb Master Enable is set
    const u32 base = static_cast<u32>(mbase_) * 8u;
    if (base >= kRamSize - 2u) return;
    const u32 work_size = kRamSize - base;
    const u32 cur_off = (reverb_cur_addr_ >= base) ? (reverb_cur_addr_ - base) : 0u;
    const u32 addr = base + ((cur_off + rel_addr_8 * 8u) % work_size);
    write_le16(&ram_[addr & (kRamSize - 2u)], static_cast<u16>(val));
}

void Spu::step_reverb(s32 in_l, s32 in_r) {
    const u32 base = static_cast<u32>(mbase_) * 8u;
    if (base >= kRamSize - 16u || mbase_ == 0) {
        rev_prev_l_ = rev_out_l_;
        rev_prev_r_ = rev_out_r_;
        rev_out_l_ = 0;
        rev_out_r_ = 0;
        return;
    }

    auto reg_s = [&](int idx) -> s32 { return static_cast<s16>(reverb_regs_[idx]); };
    auto reg_a = [&](int idx) -> u32 { return static_cast<u32>(reverb_regs_[idx]); };

    const s32 vIIR   = reg_s(2);
    const s32 vCOMB1 = reg_s(3), vCOMB2 = reg_s(4), vCOMB3 = reg_s(5), vCOMB4 = reg_s(6);
    const s32 vWALL  = reg_s(7);
    const s32 vAPF1  = reg_s(8), vAPF2  = reg_s(9);
    const s32 vLIN   = reg_s(30), vRIN  = reg_s(31);

    const s32 lin = (clamp_s16(in_l) * vLIN) >> 15;
    const s32 rin = (clamp_s16(in_r) * vRIN) >> 15;

    // Same-side reflections
    const s32 ls_prev = rev_read((reg_a(10) > 0) ? (reg_a(10) - 1u) : 0u);
    const s32 rs_prev = rev_read((reg_a(11) > 0) ? (reg_a(11) - 1u) : 0u);
    const s32 ls_new = clamp_s16((((lin + ((rev_read(reg_a(16)) * vWALL) >> 15) - ls_prev) * vIIR) >> 15) + ls_prev);
    const s32 rs_new = clamp_s16((((rin + ((rev_read(reg_a(17)) * vWALL) >> 15) - rs_prev) * vIIR) >> 15) + rs_prev);
    rev_write(reg_a(10), static_cast<s16>(ls_new));
    rev_write(reg_a(11), static_cast<s16>(rs_new));

    // Different-side reflections
    const s32 ld_prev = rev_read((reg_a(18) > 0) ? (reg_a(18) - 1u) : 0u);
    const s32 rd_prev = rev_read((reg_a(19) > 0) ? (reg_a(19) - 1u) : 0u);
    const s32 ld_new = clamp_s16((((lin + ((rev_read(reg_a(25)) * vWALL) >> 15) - ld_prev) * vIIR) >> 15) + ld_prev);
    const s32 rd_new = clamp_s16((((rin + ((rev_read(reg_a(24)) * vWALL) >> 15) - rd_prev) * vIIR) >> 15) + rd_prev);
    rev_write(reg_a(18), static_cast<s16>(ld_new));
    rev_write(reg_a(19), static_cast<s16>(rd_new));

    // Early echo comb filters
    s32 out_l = ((vCOMB1 * rev_read(reg_a(12))) + (vCOMB2 * rev_read(reg_a(14))) +
                 (vCOMB3 * rev_read(reg_a(20))) + (vCOMB4 * rev_read(reg_a(22)))) >> 15;
    s32 out_r = ((vCOMB1 * rev_read(reg_a(13))) + (vCOMB2 * rev_read(reg_a(15))) +
                 (vCOMB3 * rev_read(reg_a(21))) + (vCOMB4 * rev_read(reg_a(23)))) >> 15;
    out_l = clamp_s16(out_l);
    out_r = clamp_s16(out_r);

    // All-pass filter 1
    const u32 dAPF1 = reg_a(0);
    const u32 mLAPF1 = reg_a(26), mRAPF1 = reg_a(27);
    const s32 l_apf1_d = rev_read((mLAPF1 >= dAPF1) ? (mLAPF1 - dAPF1) : 0u);
    const s32 r_apf1_d = rev_read((mRAPF1 >= dAPF1) ? (mRAPF1 - dAPF1) : 0u);
    out_l = clamp_s16(out_l - ((vAPF1 * l_apf1_d) >> 15));
    out_r = clamp_s16(out_r - ((vAPF1 * r_apf1_d) >> 15));
    rev_write(mLAPF1, static_cast<s16>(out_l));
    rev_write(mRAPF1, static_cast<s16>(out_r));
    out_l = clamp_s16(((out_l * vAPF1) >> 15) + l_apf1_d);
    out_r = clamp_s16(((out_r * vAPF1) >> 15) + r_apf1_d);

    // All-pass filter 2
    const u32 dAPF2 = reg_a(1);
    const u32 mLAPF2 = reg_a(28), mRAPF2 = reg_a(29);
    const s32 l_apf2_d = rev_read((mLAPF2 >= dAPF2) ? (mLAPF2 - dAPF2) : 0u);
    const s32 r_apf2_d = rev_read((mRAPF2 >= dAPF2) ? (mRAPF2 - dAPF2) : 0u);
    out_l = clamp_s16(out_l - ((vAPF2 * l_apf2_d) >> 15));
    out_r = clamp_s16(out_r - ((vAPF2 * r_apf2_d) >> 15));
    rev_write(mLAPF2, static_cast<s16>(out_l));
    rev_write(mRAPF2, static_cast<s16>(out_r));
    out_l = clamp_s16(((out_l * vAPF2) >> 15) + l_apf2_d);
    out_r = clamp_s16(((out_r * vAPF2) >> 15) + r_apf2_d);

    rev_prev_l_ = rev_out_l_;
    rev_prev_r_ = rev_out_r_;
    rev_out_l_ = static_cast<s16>(out_l);
    rev_out_r_ = static_cast<s16>(out_r);
    if (rev_out_l_ != 0 || rev_out_r_ != 0) ++reverb_samples_;

    reverb_cur_addr_ += 2u;
    if (reverb_cur_addr_ >= kRamSize || reverb_cur_addr_ < base) {
        reverb_cur_addr_ = base;
    }
}

void Spu::generate_samples(s16* out_stereo, std::size_t frame_count) {
    if (!out_stereo || frame_count == 0) return;

    const bool spu_enabled = (spu_cnt_ & 0x8000u) != 0;
    const bool spu_unmuted = (spu_cnt_ & 0x4000u) != 0;
    const bool cd_enabled = (spu_cnt_ & 0x0001u) != 0;

    // Noise step/shift from SPUCNT bits 13..8
    const u32 noise_shift = (spu_cnt_ >> 10) & 0x0Fu;
    const u32 noise_step = ((spu_cnt_ >> 8) & 0x03u) + 4u;

    for (std::size_t f = 0; f < frame_count; ++f) {
        // Advance hardware LFSR noise generator.
        noise_timer_ += noise_step;
        const u32 noise_period = (0x8000u >> std::min<u32>(noise_shift, 15u));
        if (noise_timer_ >= std::max<u32>(1u, noise_period)) {
            noise_timer_ = 0;
            const u16 n = static_cast<u16>(noise_level_);
            const u16 parity = ((n >> 15) ^ (n >> 12) ^ (n >> 11) ^ (n >> 10) ^ 1u) & 1u;
            noise_level_ = static_cast<s16>((n << 1) | parity);
        }

        s32 voice_sum_l = 0;
        s32 voice_sum_r = 0;
        s32 reverb_in_l = 0;
        s32 reverb_in_r = 0;
        s32 prev_voice_out = 0;

        if (spu_enabled) {
            for (int v = 0; v < kNumVoices; ++v) {
                Voice& vc = voices_[v];
                if (!vc.active) {
                    prev_voice_out = 0;
                    continue;
                }

                if (!vc.block_decoded) {
                    decode_adpcm_block(vc);
                }

                s32 raw_sample = 0;
                if (non_ & (1u << v)) {
                    raw_sample = noise_level_;
                } else {
                    const u32 idx = std::min<u32>(27u, vc.pitch_counter >> 12);
                    const u32 g = (vc.pitch_counter >> 4) & 0xFFu;
                    const s32 s0 = vc.pcm_window[idx + 0u];
                    const s32 s1 = vc.pcm_window[idx + 1u];
                    const s32 s2 = vc.pcm_window[idx + 2u];
                    const s32 s3 = vc.pcm_window[idx + 3u];
                    raw_sample = (static_cast<s32>(kGauss[255u - g]) * s0 +
                                  static_cast<s32>(kGauss[511u - g]) * s1 +
                                  static_cast<s32>(kGauss[256u + g]) * s2 +
                                  static_cast<s32>(kGauss[g]) * s3) >> 15;
                }

                const s32 env_sample = (raw_sample * vc.adsr_level) >> 15;
                prev_voice_out = env_sample;

                const s32 vl = (env_sample * static_cast<s32>(vc.cur_vol_l)) >> 15;
                const s32 vr = (env_sample * static_cast<s32>(vc.cur_vol_r)) >> 15;
                voice_sum_l += vl;
                voice_sum_r += vr;
                if (eon_ & (1u << v)) {
                    reverb_in_l += vl;
                    reverb_in_r += vr;
                }

                step_adsr(vc);

                u32 step = vc.pitch;
                if (v > 0 && (pmon_ & (1u << v))) {
                    s32 mod = static_cast<s32>(step) * (prev_voice_out + 0x8000);
                    step = static_cast<u32>(std::clamp<s32>(mod >> 15, 0, 0x4000));
                }
                if (step > 0x4000u) step = 0x4000u;

                vc.pitch_counter += step;
                while (vc.pitch_counter >= (28u << 12)) {
                    vc.pitch_counter -= (28u << 12);
                    vc.block_decoded = false;
                    if ((vc.block_flags & 0x01u) != 0) { // Loop End
                        endx_ |= (1u << v);
                        if ((vc.block_flags & 0x02u) != 0) { // Loop Repeat
                            if (log_ && v == 0) std::printf("[SPU v=0 LOOP] from 0x%05X -> repeat 0x%05X (flags=0x%02X)\n", vc.cur_addr, static_cast<u32>(vc.repeat_addr) * 8u, vc.block_flags);
                            vc.cur_addr = (static_cast<u32>(vc.repeat_addr) * 8u) & (kRamSize - 1u);
                        } else {
                            if (log_ && v == 0) std::printf("[SPU v=0 STOP] at 0x%05X (flags=0x%02X)\n", vc.cur_addr, vc.block_flags);
                            vc.active = false;
                            vc.adsr_phase = AdsrPhase::Off;
                            vc.adsr_level = 0;
                            break;
                        }
                    } else {
                        vc.cur_addr = (vc.cur_addr + 16u) & (kRamSize - 1u);
                    }
                }
            }
        }

        s32 out_l = 0;
        s32 out_r = 0;
        if (spu_enabled && spu_unmuted) {
            out_l += (clamp_s16(voice_sum_l) * static_cast<s32>(main_vol_l_)) >> 15;
            out_r += (clamp_s16(voice_sum_r) * static_cast<s32>(main_vol_r_)) >> 15;
        }

        // Check if a short 1-sector XA clip finished arriving without hitting kCdPrebufferFrames:
        // after 4 idle VBlanks (~66ms) with no new pushes, prime & drain it immediately.
        if (f == 0) {
            if (!cd_primed_ && cd_count_ > 0) {
                if (cd_frames_pushed_ == cd_frames_pushed_last_gen_) {
                    ++cd_unprimed_idle_calls_;
                    if (cd_unprimed_idle_calls_ >= 4u) {
                        cd_primed_ = true;
                        cd_unprimed_idle_calls_ = 0;
                    }
                } else {
                    cd_unprimed_idle_calls_ = 0;
                }
            }
            cd_frames_pushed_last_gen_ = cd_frames_pushed_;
        }

        // Mix CD-ROM XA-ADPCM / CD-DA audio stream.
        s32 cd_mix_l = 0;
        s32 cd_mix_r = 0;
        if (cd_primed_ && cd_count_ > 0) {
            cd_last_l_ = cd_ring_[cd_read_pos_ * 2 + 0];
            cd_last_r_ = cd_ring_[cd_read_pos_ * 2 + 1];
            cd_read_pos_ = (cd_read_pos_ + 1) % kCdRingFrames;
            --cd_count_;
            if (cd_enabled) {
                cd_mix_l = (cd_last_l_ * static_cast<s32>(cd_vol_l_)) >> 15;
                cd_mix_r = (cd_last_r_ * static_cast<s32>(cd_vol_r_)) >> 15;
            }
        } else {
            if (cd_primed_ && cd_count_ == 0) {
                // Stream ran dry while active: count once per underrun event and re-prime next burst.
                if (cd_last_l_ != 0 || cd_last_r_ != 0) {
                    ++cd_underruns_;
                }
                cd_primed_ = false;
                cd_unprimed_idle_calls_ = 0;
            }
            if (cd_last_l_ != 0 || cd_last_r_ != 0) {
                // Smoothly decay to silence on stream end/pause instead of snapping to 0 (prevents clicks/pops).
                cd_last_l_ = (cd_last_l_ * 31) / 32;
                cd_last_r_ = (cd_last_r_ * 31) / 32;
                if (cd_enabled) {
                    cd_mix_l = (cd_last_l_ * static_cast<s32>(cd_vol_l_)) >> 15;
                    cd_mix_r = (cd_last_r_ * static_cast<s32>(cd_vol_r_)) >> 15;
                }
            }
        }
        out_l += cd_mix_l;
        out_r += cd_mix_r;
        if (spu_cnt_ & 0x0004u) { // CD Audio Reverb Enable
            reverb_in_l += cd_mix_l;
            reverb_in_r += cd_mix_r;
        }

        // Run PS1 22.05 kHz hardware reverb processor and smoothly mix echo into stereo output.
        reverb_phase_ = !reverb_phase_;
        if (reverb_phase_) {
            step_reverb(reverb_in_l, reverb_in_r);
        }
        if (spu_enabled && spu_unmuted && (reverb_vol_l_ != 0 || reverb_vol_r_ != 0)) {
            const s32 rl = reverb_phase_ ? rev_out_l_ : ((static_cast<s32>(rev_prev_l_) + rev_out_l_) >> 1);
            const s32 rr = reverb_phase_ ? rev_out_r_ : ((static_cast<s32>(rev_prev_r_) + rev_out_r_) >> 1);
            out_l += (rl * static_cast<s32>(static_cast<s16>(reverb_vol_l_))) >> 15;
            out_r += (rr * static_cast<s32>(static_cast<s16>(reverb_vol_r_))) >> 15;
        }

        const s16 fl = clamp_s16(out_l);
        const s16 fr = clamp_s16(out_r);
        if (fl != 0 || fr != 0) {
            ++non_zero_samples_;
        }
        out_stereo[f * 2 + 0] = fl;
        out_stereo[f * 2 + 1] = fr;
    }

    if (log_) {
        static u64 dbg_frames = 0;
        dbg_frames += frame_count;
        if (dbg_frames >= 44100u) {
            dbg_frames = 0;
            const Voice& v0 = voices_[0];
            std::printf("[SPU 1s] v0: act=%d addr=0x%05X rep=0x%05X flags=0x%02X adsr=%d(%d) pitch=0x%04X ram@addr=%02X %02X %02X %02X\n",
                v0.active ? 1 : 0, v0.cur_addr, static_cast<u32>(v0.repeat_addr) * 8u, v0.block_flags,
                v0.adsr_level, static_cast<int>(v0.adsr_phase), v0.pitch,
                ram_[v0.cur_addr & (kRamSize - 1u)], ram_[(v0.cur_addr + 1u) & (kRamSize - 1u)],
                ram_[(v0.cur_addr + 2u) & (kRamSize - 1u)], ram_[(v0.cur_addr + 3u) & (kRamSize - 1u)]);
        }
    }
}

} // namespace spyro3::runtime

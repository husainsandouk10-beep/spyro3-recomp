#include "runtime/gte.hpp"

#include <algorithm>
#include <cstring>

namespace spyro3::runtime {

namespace {

// Official PS1 GTE UNR lookup table (257 entries).
constexpr u8 kUnrTable[257] = {
    0xFF, 0xFD, 0xFB, 0xF9, 0xF7, 0xF5, 0xF3, 0xF1, 0xEF, 0xEE, 0xEC, 0xEA, 0xE8, 0xE6, 0xE4, 0xE3,
    0xE1, 0xDF, 0xDD, 0xDC, 0xDA, 0xD8, 0xD6, 0xD5, 0xD3, 0xD1, 0xD0, 0xCE, 0xCD, 0xCB, 0xC9, 0xC8,
    0xC6, 0xC5, 0xC3, 0xC1, 0xC0, 0xBE, 0xBD, 0xBB, 0xBA, 0xB8, 0xB7, 0xB5, 0xB4, 0xB2, 0xB1, 0xB0,
    0xAE, 0xAD, 0xAB, 0xAA, 0xA9, 0xA7, 0xA6, 0xA4, 0xA3, 0xA2, 0xA0, 0x9F, 0x9E, 0x9C, 0x9B, 0x9A,
    0x99, 0x97, 0x96, 0x95, 0x94, 0x92, 0x91, 0x90, 0x8F, 0x8D, 0x8C, 0x8B, 0x8A, 0x89, 0x87, 0x86,
    0x85, 0x84, 0x83, 0x82, 0x81, 0x7F, 0x7E, 0x7D, 0x7C, 0x7B, 0x7A, 0x79, 0x78, 0x77, 0x75, 0x74,
    0x73, 0x72, 0x71, 0x70, 0x6F, 0x6E, 0x6D, 0x6C, 0x6B, 0x6A, 0x69, 0x68, 0x67, 0x66, 0x65, 0x64,
    0x63, 0x62, 0x61, 0x60, 0x5F, 0x5E, 0x5D, 0x5D, 0x5C, 0x5B, 0x5A, 0x59, 0x58, 0x57, 0x56, 0x55,
    0x54, 0x53, 0x53, 0x52, 0x51, 0x50, 0x4F, 0x4E, 0x4D, 0x4D, 0x4C, 0x4B, 0x4A, 0x49, 0x48, 0x48,
    0x47, 0x46, 0x45, 0x44, 0x43, 0x43, 0x42, 0x41, 0x40, 0x3F, 0x3F, 0x3E, 0x3D, 0x3C, 0x3C, 0x3B,
    0x3A, 0x39, 0x39, 0x38, 0x37, 0x36, 0x36, 0x35, 0x34, 0x33, 0x33, 0x32, 0x31, 0x31, 0x30, 0x2F,
    0x2E, 0x2E, 0x2D, 0x2C, 0x2C, 0x2B, 0x2A, 0x2A, 0x29, 0x28, 0x28, 0x27, 0x26, 0x26, 0x25, 0x24,
    0x24, 0x23, 0x22, 0x22, 0x21, 0x20, 0x20, 0x1F, 0x1E, 0x1E, 0x1D, 0x1D, 0x1C, 0x1B, 0x1B, 0x1A,
    0x19, 0x19, 0x18, 0x18, 0x17, 0x16, 0x16, 0x15, 0x15, 0x14, 0x14, 0x13, 0x12, 0x12, 0x11, 0x11,
    0x10, 0x0F, 0x0F, 0x0E, 0x0E, 0x0D, 0x0D, 0x0C, 0x0C, 0x0B, 0x0A, 0x0A, 0x09, 0x09, 0x08, 0x08,
    0x07, 0x07, 0x06, 0x06, 0x05, 0x05, 0x04, 0x04, 0x03, 0x03, 0x02, 0x02, 0x01, 0x01, 0x00, 0x00,
    0x00
};

u32 count_leading_same(u32 v) {
    const u32 sign_bit = v >> 31;
    u32 count = 0;
    for (int i = 31; i >= 0; --i) {
        if (((v >> i) & 1u) == sign_bit) {
            ++count;
        } else {
            break;
        }
    }
    return count;
}

u32 pack_s16_pair(s16 lo, s16 hi) {
    return static_cast<u32>(static_cast<u16>(lo)) | (static_cast<u32>(static_cast<u16>(hi)) << 16);
}

u32 pack_rgba(const u8 c[4]) {
    return static_cast<u32>(c[0])
         | (static_cast<u32>(c[1]) << 8)
         | (static_cast<u32>(c[2]) << 16)
         | (static_cast<u32>(c[3]) << 24);
}

void unpack_rgba(u32 v, u8 c[4]) {
    c[0] = static_cast<u8>(v & 0xFF);
    c[1] = static_cast<u8>((v >> 8) & 0xFF);
    c[2] = static_cast<u8>((v >> 16) & 0xFF);
    c[3] = static_cast<u8>((v >> 24) & 0xFF);
}

s64 sign_extend_44(s64 val) {
    return (val << 20) >> 20;
}

} // namespace

Gte::Gte() {
    reset();
}

void Gte::reset() {
    std::memset(v_, 0, sizeof(v_));
    std::memset(rgbc_, 0, sizeof(rgbc_));
    otz_ = 0;
    std::memset(ir_, 0, sizeof(ir_));
    std::memset(sxy_, 0, sizeof(sxy_));
    std::memset(sz_, 0, sizeof(sz_));
    std::memset(rgb_fifo_, 0, sizeof(rgb_fifo_));
    res1_ = 0;
    std::memset(mac_, 0, sizeof(mac_));
    lzcs_ = 0;
    lzcr_ = 32;

    std::memset(rt_, 0, sizeof(rt_));
    std::memset(tr_, 0, sizeof(tr_));
    std::memset(llm_, 0, sizeof(llm_));
    std::memset(bk_, 0, sizeof(bk_));
    std::memset(lcm_, 0, sizeof(lcm_));
    std::memset(fc_, 0, sizeof(fc_));
    ofx_ = ofy_ = 0;
    h_ = 0;
    dqa_ = 0;
    dqb_ = 0;
    zsf3_ = zsf4_ = 0;
    flag_ = 0;
}

u32 Gte::read_data(u8 reg) const {
    switch (reg & 31u) {
        case 0:  return pack_s16_pair(v_[0][0], v_[0][1]);
        case 1:  return static_cast<u32>(static_cast<s32>(v_[0][2]));
        case 2:  return pack_s16_pair(v_[1][0], v_[1][1]);
        case 3:  return static_cast<u32>(static_cast<s32>(v_[1][2]));
        case 4:  return pack_s16_pair(v_[2][0], v_[2][1]);
        case 5:  return static_cast<u32>(static_cast<s32>(v_[2][2]));
        case 6:  return pack_rgba(rgbc_);
        case 7:  return static_cast<u32>(otz_);
        case 8:  return static_cast<u32>(static_cast<s32>(ir_[0]));
        case 9:  return static_cast<u32>(static_cast<s32>(ir_[1]));
        case 10: return static_cast<u32>(static_cast<s32>(ir_[2]));
        case 11: return static_cast<u32>(static_cast<s32>(ir_[3]));
        case 12: return pack_s16_pair(sxy_[0][0], sxy_[0][1]);
        case 13: return pack_s16_pair(sxy_[1][0], sxy_[1][1]);
        case 14: return pack_s16_pair(sxy_[2][0], sxy_[2][1]);
        case 15: return pack_s16_pair(sxy_[2][0], sxy_[2][1]); // SXYP reads SXY2
        case 16: return static_cast<u32>(sz_[0]);
        case 17: return static_cast<u32>(sz_[1]);
        case 18: return static_cast<u32>(sz_[2]);
        case 19: return static_cast<u32>(sz_[3]);
        case 20: return pack_rgba(rgb_fifo_[0]);
        case 21: return pack_rgba(rgb_fifo_[1]);
        case 22: return pack_rgba(rgb_fifo_[2]);
        case 23: return res1_;
        case 24: return static_cast<u32>(mac_[0]);
        case 25: return static_cast<u32>(mac_[1]);
        case 26: return static_cast<u32>(mac_[2]);
        case 27: return static_cast<u32>(mac_[3]);
        case 28:
        case 29: { // IRGB / ORGB
            const u32 r = static_cast<u32>(std::clamp(ir_[1] >> 7, 0, 0x1F));
            const u32 g = static_cast<u32>(std::clamp(ir_[2] >> 7, 0, 0x1F));
            const u32 b = static_cast<u32>(std::clamp(ir_[3] >> 7, 0, 0x1F));
            return r | (g << 5) | (b << 10);
        }
        case 30: return lzcs_;
        case 31: return lzcr_;
        default: return 0;
    }
}

void Gte::write_data(u8 reg, u32 value) {
    switch (reg & 31u) {
        case 0:  v_[0][0] = static_cast<s16>(value); v_[0][1] = static_cast<s16>(value >> 16); break;
        case 1:  v_[0][2] = static_cast<s16>(value); break;
        case 2:  v_[1][0] = static_cast<s16>(value); v_[1][1] = static_cast<s16>(value >> 16); break;
        case 3:  v_[1][2] = static_cast<s16>(value); break;
        case 4:  v_[2][0] = static_cast<s16>(value); v_[2][1] = static_cast<s16>(value >> 16); break;
        case 5:  v_[2][2] = static_cast<s16>(value); break;
        case 6:  unpack_rgba(value, rgbc_); break;
        case 7:  otz_ = static_cast<u16>(value); break;
        case 8:  ir_[0] = static_cast<s16>(value); break;
        case 9:  ir_[1] = static_cast<s16>(value); break;
        case 10: ir_[2] = static_cast<s16>(value); break;
        case 11: ir_[3] = static_cast<s16>(value); break;
        case 12: sxy_[0][0] = static_cast<s16>(value); sxy_[0][1] = static_cast<s16>(value >> 16); break;
        case 13: sxy_[1][0] = static_cast<s16>(value); sxy_[1][1] = static_cast<s16>(value >> 16); break;
        case 14: sxy_[2][0] = static_cast<s16>(value); sxy_[2][1] = static_cast<s16>(value >> 16); break;
        case 15: push_sxy(static_cast<s16>(value), static_cast<s16>(value >> 16)); break;
        case 16: sz_[0] = static_cast<u16>(value); break;
        case 17: sz_[1] = static_cast<u16>(value); break;
        case 18: sz_[2] = static_cast<u16>(value); break;
        case 19: sz_[3] = static_cast<u16>(value); break;
        case 20: unpack_rgba(value, rgb_fifo_[0]); break;
        case 21: unpack_rgba(value, rgb_fifo_[1]); break;
        case 22: unpack_rgba(value, rgb_fifo_[2]); break;
        case 23: res1_ = value; break;
        case 24: mac_[0] = static_cast<s32>(value); break;
        case 25: mac_[1] = static_cast<s32>(value); break;
        case 26: mac_[2] = static_cast<s32>(value); break;
        case 27: mac_[3] = static_cast<s32>(value); break;
        case 28: // IRGB write unpacks 5-bit RGB into IR1..IR3 << 7
            ir_[1] = static_cast<s16>((value & 0x1Fu) << 7);
            ir_[2] = static_cast<s16>(((value >> 5) & 0x1Fu) << 7);
            ir_[3] = static_cast<s16>(((value >> 10) & 0x1Fu) << 7);
            break;
        case 29: break; // ORGB is read-only
        case 30:
            lzcs_ = value;
            lzcr_ = count_leading_same(value);
            break;
        case 31: break; // LZCR is read-only
    }
}

u32 Gte::read_ctrl(u8 reg) const {
    switch (reg & 31u) {
        case 0:  return pack_s16_pair(rt_[0][0], rt_[0][1]);
        case 1:  return pack_s16_pair(rt_[0][2], rt_[1][0]);
        case 2:  return pack_s16_pair(rt_[1][1], rt_[1][2]);
        case 3:  return pack_s16_pair(rt_[2][0], rt_[2][1]);
        case 4:  return static_cast<u32>(static_cast<s32>(rt_[2][2]));
        case 5:  return static_cast<u32>(tr_[0]);
        case 6:  return static_cast<u32>(tr_[1]);
        case 7:  return static_cast<u32>(tr_[2]);
        case 8:  return pack_s16_pair(llm_[0][0], llm_[0][1]);
        case 9:  return pack_s16_pair(llm_[0][2], llm_[1][0]);
        case 10: return pack_s16_pair(llm_[1][1], llm_[1][2]);
        case 11: return pack_s16_pair(llm_[2][0], llm_[2][1]);
        case 12: return static_cast<u32>(static_cast<s32>(llm_[2][2]));
        case 13: return static_cast<u32>(bk_[0]);
        case 14: return static_cast<u32>(bk_[1]);
        case 15: return static_cast<u32>(bk_[2]);
        case 16: return pack_s16_pair(lcm_[0][0], lcm_[0][1]);
        case 17: return pack_s16_pair(lcm_[0][2], lcm_[1][0]);
        case 18: return pack_s16_pair(lcm_[1][1], lcm_[1][2]);
        case 19: return pack_s16_pair(lcm_[2][0], lcm_[2][1]);
        case 20: return static_cast<u32>(static_cast<s32>(lcm_[2][2]));
        case 21: return static_cast<u32>(fc_[0]);
        case 22: return static_cast<u32>(fc_[1]);
        case 23: return static_cast<u32>(fc_[2]);
        case 24: return static_cast<u32>(ofx_);
        case 25: return static_cast<u32>(ofy_);
        case 26: return static_cast<u32>(static_cast<s32>(static_cast<s16>(h_))); // hardware quirk: sign-extended on read!
        case 27: return static_cast<u32>(static_cast<s32>(dqa_));
        case 28: return static_cast<u32>(dqb_);
        case 29: return static_cast<u32>(static_cast<s32>(zsf3_));
        case 30: return static_cast<u32>(static_cast<s32>(zsf4_));
        case 31: return flag_;
        default: return 0;
    }
}

void Gte::write_ctrl(u8 reg, u32 value) {
    switch (reg & 31u) {
        case 0:  rt_[0][0] = static_cast<s16>(value); rt_[0][1] = static_cast<s16>(value >> 16); break;
        case 1:  rt_[0][2] = static_cast<s16>(value); rt_[1][0] = static_cast<s16>(value >> 16); break;
        case 2:  rt_[1][1] = static_cast<s16>(value); rt_[1][2] = static_cast<s16>(value >> 16); break;
        case 3:  rt_[2][0] = static_cast<s16>(value); rt_[2][1] = static_cast<s16>(value >> 16); break;
        case 4:  rt_[2][2] = static_cast<s16>(value); break;
        case 5:  tr_[0] = static_cast<s32>(value); break;
        case 6:  tr_[1] = static_cast<s32>(value); break;
        case 7:  tr_[2] = static_cast<s32>(value); break;
        case 8:  llm_[0][0] = static_cast<s16>(value); llm_[0][1] = static_cast<s16>(value >> 16); break;
        case 9:  llm_[0][2] = static_cast<s16>(value); llm_[1][0] = static_cast<s16>(value >> 16); break;
        case 10: llm_[1][1] = static_cast<s16>(value); llm_[1][2] = static_cast<s16>(value >> 16); break;
        case 11: llm_[2][0] = static_cast<s16>(value); llm_[2][1] = static_cast<s16>(value >> 16); break;
        case 12: llm_[2][2] = static_cast<s16>(value); break;
        case 13: bk_[0] = static_cast<s32>(value); break;
        case 14: bk_[1] = static_cast<s32>(value); break;
        case 15: bk_[2] = static_cast<s32>(value); break;
        case 16: lcm_[0][0] = static_cast<s16>(value); lcm_[0][1] = static_cast<s16>(value >> 16); break;
        case 17: lcm_[0][2] = static_cast<s16>(value); lcm_[1][0] = static_cast<s16>(value >> 16); break;
        case 18: lcm_[1][1] = static_cast<s16>(value); lcm_[1][2] = static_cast<s16>(value >> 16); break;
        case 19: lcm_[2][0] = static_cast<s16>(value); lcm_[2][1] = static_cast<s16>(value >> 16); break;
        case 20: lcm_[2][2] = static_cast<s16>(value); break;
        case 21: fc_[0] = static_cast<s32>(value); break;
        case 22: fc_[1] = static_cast<s32>(value); break;
        case 23: fc_[2] = static_cast<s32>(value); break;
        case 24: ofx_ = static_cast<s32>(value); break;
        case 25: ofy_ = static_cast<s32>(value); break;
        case 26: h_ = static_cast<u16>(value); break;
        case 27: dqa_ = static_cast<s16>(value); break;
        case 28: dqb_ = static_cast<s32>(value); break;
        case 29: zsf3_ = static_cast<s16>(value); break;
        case 30: zsf4_ = static_cast<s16>(value); break;
        case 31:
            flag_ = value & 0x7FFFF000u;
            finalize_flag();
            break;
    }
}

s64 Gte::check_mac_overflow(int idx, s64 val) {
    constexpr s64 kMax44 = (1LL << 43) - 1;
    constexpr s64 kMin44 = -(1LL << 43);
    if (val > kMax44) flag_ |= (1u << (31 - idx)); // MAC1=bit30, MAC2=bit29, MAC3=bit28
    if (val < kMin44) flag_ |= (1u << (28 - idx)); // MAC1=bit27, MAC2=bit26, MAC3=bit25
    return sign_extend_44(val);
}

s64 Gte::check_mac0_overflow(s64 val) {
    if (val > 0x7FFFFFFFLL) flag_ |= (1u << 16);
    if (val < -0x80000000LL) flag_ |= (1u << 15);
    return val;
}

s16 Gte::clamp_ir(int idx, s32 val, bool lm) {
    const s32 min_v = lm ? 0 : -0x8000;
    const s32 max_v = 0x7FFF;
    if (val < min_v) {
        flag_ |= (1u << (25 - idx)); // IR1=24, IR2=23, IR3=22
        return static_cast<s16>(min_v);
    }
    if (val > max_v) {
        flag_ |= (1u << (25 - idx));
        return static_cast<s16>(max_v);
    }
    return static_cast<s16>(val);
}

s16 Gte::clamp_ir0(s32 val) {
    if (val < 0) {
        flag_ |= (1u << 12);
        return 0;
    }
    if (val > 0x1000) {
        flag_ |= (1u << 12);
        return 0x1000;
    }
    return static_cast<s16>(val);
}

s16 Gte::clamp_sxy(int axis, s32 val) {
    if (val < -0x400) {
        flag_ |= (axis == 0) ? (1u << 14) : (1u << 13);
        return -0x400;
    }
    if (val > 0x3FF) {
        flag_ |= (axis == 0) ? (1u << 14) : (1u << 13);
        return 0x3FF;
    }
    return static_cast<s16>(val);
}

u16 Gte::clamp_sz(s32 val) {
    if (val < 0) {
        flag_ |= (1u << 18);
        return 0;
    }
    if (val > 0xFFFF) {
        flag_ |= (1u << 18);
        return 0xFFFF;
    }
    return static_cast<u16>(val);
}

u8 Gte::clamp_color(int ch, s32 val) {
    if (val < 0) {
        flag_ |= (1u << (21 - ch)); // R=21, G=20, B=19
        return 0;
    }
    if (val > 0xFF) {
        flag_ |= (1u << (21 - ch));
        return 0xFF;
    }
    return static_cast<u8>(val);
}

void Gte::push_sxy(s16 sx, s16 sy) {
    sxy_[0][0] = sxy_[1][0]; sxy_[0][1] = sxy_[1][1];
    sxy_[1][0] = sxy_[2][0]; sxy_[1][1] = sxy_[2][1];
    sxy_[2][0] = sx;         sxy_[2][1] = sy;
}

void Gte::push_sz(u16 sz) {
    sz_[0] = sz_[1];
    sz_[1] = sz_[2];
    sz_[2] = sz_[3];
    sz_[3] = sz;
}

void Gte::push_rgb(u8 r, u8 g, u8 b, u8 c) {
    std::memcpy(rgb_fifo_[0], rgb_fifo_[1], 4);
    std::memcpy(rgb_fifo_[1], rgb_fifo_[2], 4);
    rgb_fifo_[2][0] = r;
    rgb_fifo_[2][1] = g;
    rgb_fifo_[2][2] = b;
    rgb_fifo_[2][3] = c;
}

u32 Gte::divide_unr(u16 h, u16 sz3) {
    if (sz3 == 0 || h >= static_cast<u32>(sz3) * 2u) {
        flag_ |= (1u << 17); // Divide overflow
        return 0x1FFFFu;
    }
    u32 z = sz3;
    u32 shift = 0;
    while ((z & 0x8000u) == 0) {
        z <<= 1;
        ++shift;
    }
    const u32 n = static_cast<u32>(h) << shift;
    const u32 d = z;
    const u32 u = static_cast<u32>(kUnrTable[((d & 0x7FFFu) + 0x40u) >> 7]) + 0x101u;
    const u32 d2 = (0x2000080u - d * u) >> 8;
    const u32 r = (0x80u + d2 * u) >> 8;
    const u32 res = static_cast<u32>((static_cast<u64>(n) * r + 0x8000u) >> 16);
    return std::min<u32>(res, 0x1FFFFu);
}

void Gte::finalize_flag() {
    if ((flag_ & 0x7F87E000u) != 0) {
        flag_ |= (1u << 31);
    } else {
        flag_ &= ~(1u << 31);
    }
}

void Gte::cmd_rtps(int v_idx, bool sf, bool lm, bool calc_dq) {
    const int shift = sf ? 12 : 0;
    s64 acc_z = 0;
    for (int row = 0; row < 3; ++row) {
        s64 acc = static_cast<s64>(tr_[row]) << 12;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(rt_[row][0]) * v_[v_idx][0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(rt_[row][1]) * v_[v_idx][1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(rt_[row][2]) * v_[v_idx][2]);
        if (row == 2) acc_z = acc;
        mac_[row + 1] = static_cast<s32>(acc >> shift);
    }

    ir_[1] = clamp_ir(1, mac_[1], lm);
    ir_[2] = clamp_ir(2, mac_[2], lm);
    // Hardware quirk: IR3 flag checks unshifted (acc_z >> 12) against [-0x8000, 0x7FFF],
    // while IR3 value itself clamps mac_[3] using lm (and SZ3 always uses full 64-bit acc_z >> 12).
    const s32 z_shifted = static_cast<s32>(acc_z >> 12);
    if (z_shifted < -0x8000 || z_shifted > 0x7FFF) {
        flag_ |= (1u << 22);
    }
    ir_[3] = static_cast<s16>(std::clamp<s32>(mac_[3], lm ? 0 : -0x8000, 0x7FFF));

    push_sz(clamp_sz(z_shifted));

    const u32 h_div_sz = divide_unr(h_, sz_[3]);
    const s64 sx_term = static_cast<s64>(h_div_sz) * ir_[1];
    const s64 sx_scaled = widescreen_16_9_ ? ((sx_term * 3) / 4) : sx_term;
    const s64 sx_mac = check_mac0_overflow(sx_scaled + ofx_);
    const s64 sy_mac = check_mac0_overflow(static_cast<s64>(h_div_sz) * ir_[2] + ofy_);
    push_sxy(
        clamp_sxy(0, static_cast<s32>(sx_mac >> 16)),
        clamp_sxy(1, static_cast<s32>(sy_mac >> 16)));

    if (calc_dq) {
        const s64 dq = check_mac0_overflow(static_cast<s64>(dqa_) * h_div_sz + dqb_);
        mac_[0] = static_cast<s32>(dq);
        ir_[0] = clamp_ir0(static_cast<s32>(dq >> 12));
    }
}

void Gte::cmd_nclip() {
    const s64 val =
        static_cast<s64>(sxy_[0][0]) * sxy_[1][1] +
        static_cast<s64>(sxy_[1][0]) * sxy_[2][1] +
        static_cast<s64>(sxy_[2][0]) * sxy_[0][1] -
        static_cast<s64>(sxy_[0][0]) * sxy_[2][1] -
        static_cast<s64>(sxy_[1][0]) * sxy_[0][1] -
        static_cast<s64>(sxy_[2][0]) * sxy_[1][1];
    mac_[0] = static_cast<s32>(check_mac0_overflow(val));
}

void Gte::cmd_avsz3() {
    const s64 val = static_cast<s64>(zsf3_) * (static_cast<s64>(sz_[1]) + sz_[2] + sz_[3]);
    mac_[0] = static_cast<s32>(check_mac0_overflow(val));
    otz_ = clamp_sz(static_cast<s32>(val >> 12));
}

void Gte::cmd_avsz4() {
    const s64 val = static_cast<s64>(zsf4_) * (static_cast<s64>(sz_[0]) + sz_[1] + sz_[2] + sz_[3]);
    mac_[0] = static_cast<s32>(check_mac0_overflow(val));
    otz_ = clamp_sz(static_cast<s32>(val >> 12));
}

void Gte::cmd_op(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    const s64 d1 = rt_[0][0];
    const s64 d2 = rt_[1][1];
    const s64 d3 = rt_[2][2];
    mac_[1] = static_cast<s32>(check_mac_overflow(1, d2 * ir_[3] - d3 * ir_[2]) >> shift);
    mac_[2] = static_cast<s32>(check_mac_overflow(2, d3 * ir_[1] - d1 * ir_[3]) >> shift);
    mac_[3] = static_cast<s32>(check_mac_overflow(3, d1 * ir_[2] - d2 * ir_[1]) >> shift);
    ir_[1] = clamp_ir(1, mac_[1], lm);
    ir_[2] = clamp_ir(2, mac_[2], lm);
    ir_[3] = clamp_ir(3, mac_[3], lm);
}

void Gte::cmd_mvmva(u32 cmd) {
    const bool sf = (cmd & (1u << 19)) != 0;
    const bool lm = (cmd & (1u << 10)) != 0;
    const u32 mx = (cmd >> 17) & 3u;
    const u32 vx = (cmd >> 15) & 3u;
    const u32 tx = (cmd >> 13) & 3u;
    const int shift = sf ? 12 : 0;

    s16 mat[3][3] = {};
    if (mx == 0) std::memcpy(mat, rt_, sizeof(mat));
    else if (mx == 1) std::memcpy(mat, llm_, sizeof(mat));
    else if (mx == 2) std::memcpy(mat, lcm_, sizeof(mat));

    s16 vec[3] = {};
    if (vx < 3) {
        vec[0] = v_[vx][0]; vec[1] = v_[vx][1]; vec[2] = v_[vx][2];
    } else {
        vec[0] = ir_[1]; vec[1] = ir_[2]; vec[2] = ir_[3];
    }

    s32 trv[3] = {};
    if (tx == 0) std::memcpy(trv, tr_, sizeof(trv));
    else if (tx == 1) std::memcpy(trv, bk_, sizeof(trv));
    else if (tx == 2) std::memcpy(trv, fc_, sizeof(trv));

    for (int row = 0; row < 3; ++row) {
        s64 acc = static_cast<s64>(trv[row]) << 12;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(mat[row][0]) * vec[0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(mat[row][1]) * vec[1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(mat[row][2]) * vec[2]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
}

void Gte::cmd_sqr(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int i = 1; i <= 3; ++i) {
        mac_[i] = static_cast<s32>(check_mac_overflow(i, static_cast<s64>(ir_[i]) * ir_[i]) >> shift);
        ir_[i] = clamp_ir(i, mac_[i], lm);
    }
}

void Gte::cmd_gpf(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int i = 1; i <= 3; ++i) {
        mac_[i] = static_cast<s32>(check_mac_overflow(i, static_cast<s64>(ir_[0]) * ir_[i]) >> shift);
        ir_[i] = clamp_ir(i, mac_[i], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::cmd_gpl(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int i = 1; i <= 3; ++i) {
        const s64 base = static_cast<s64>(mac_[i]) << shift;
        mac_[i] = static_cast<s32>(check_mac_overflow(i, base + static_cast<s64>(ir_[0]) * ir_[i]) >> shift);
        ir_[i] = clamp_ir(i, mac_[i], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::cmd_dpcs(bool sf, bool lm, bool use_fifo) {
    const int shift = sf ? 12 : 0;
    const u8* src = use_fifo ? rgb_fifo_[0] : rgbc_;
    for (int i = 0; i < 3; ++i) {
        const s64 col = static_cast<s64>(src[i]) << 16;
        const s64 diff = check_mac_overflow(i + 1, (static_cast<s64>(fc_[i]) << 12) - col);
        const s16 tmp_ir = clamp_ir(i + 1, static_cast<s32>(diff >> shift), false);
        const s64 res = check_mac_overflow(i + 1, col + static_cast<s64>(ir_[0]) * tmp_ir);
        mac_[i + 1] = static_cast<s32>(res >> shift);
        ir_[i + 1] = clamp_ir(i + 1, mac_[i + 1], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::cmd_intpl(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int i = 0; i < 3; ++i) {
        const s64 ir_val = static_cast<s64>(ir_[i + 1]) << 12;
        const s64 diff = check_mac_overflow(i + 1, (static_cast<s64>(fc_[i]) << 12) - ir_val);
        const s16 tmp_ir = clamp_ir(i + 1, static_cast<s32>(diff >> shift), false);
        const s64 res = check_mac_overflow(i + 1, ir_val + static_cast<s64>(ir_[0]) * tmp_ir);
        mac_[i + 1] = static_cast<s32>(res >> shift);
        ir_[i + 1] = clamp_ir(i + 1, mac_[i + 1], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::cmd_ncs(int v_idx, bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int row = 0; row < 3; ++row) {
        s64 acc = 0;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][0]) * v_[v_idx][0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][1]) * v_[v_idx][1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][2]) * v_[v_idx][2]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
    for (int row = 0; row < 3; ++row) {
        s64 acc = static_cast<s64>(bk_[row]) << 12;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][0]) * ir_[1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][1]) * ir_[2]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][2]) * ir_[3]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::cmd_nccs(int v_idx, bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int row = 0; row < 3; ++row) {
        s64 acc = 0;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][0]) * v_[v_idx][0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][1]) * v_[v_idx][1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][2]) * v_[v_idx][2]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
    cmd_cc(sf, lm);
}

void Gte::cmd_ncds(int v_idx, bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int row = 0; row < 3; ++row) {
        s64 acc = 0;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][0]) * v_[v_idx][0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][1]) * v_[v_idx][1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(llm_[row][2]) * v_[v_idx][2]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
    cmd_cdp(sf, lm);
}

void Gte::cmd_cc(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    s16 tmp[3] = {ir_[1], ir_[2], ir_[3]};
    for (int row = 0; row < 3; ++row) {
        s64 acc = static_cast<s64>(bk_[row]) << 12;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][0]) * tmp[0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][1]) * tmp[1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][2]) * tmp[2]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
    for (int i = 0; i < 3; ++i) {
        mac_[i + 1] = static_cast<s32>(check_mac_overflow(i + 1, (static_cast<s64>(rgbc_[i]) * ir_[i + 1]) << 4) >> shift);
        ir_[i + 1] = clamp_ir(i + 1, mac_[i + 1], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::cmd_cdp(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    s16 tmp[3] = {ir_[1], ir_[2], ir_[3]};
    for (int row = 0; row < 3; ++row) {
        s64 acc = static_cast<s64>(bk_[row]) << 12;
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][0]) * tmp[0]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][1]) * tmp[1]);
        acc = check_mac_overflow(row + 1, acc + static_cast<s64>(lcm_[row][2]) * tmp[2]);
        mac_[row + 1] = static_cast<s32>(acc >> shift);
        ir_[row + 1] = clamp_ir(row + 1, mac_[row + 1], lm);
    }
    cmd_dcpl(sf, lm);
}

void Gte::cmd_dcpl(bool sf, bool lm) {
    const int shift = sf ? 12 : 0;
    for (int i = 0; i < 3; ++i) {
        const s64 base = (static_cast<s64>(rgbc_[i]) * ir_[i + 1]) << 4;
        const s64 diff = check_mac_overflow(i + 1, (static_cast<s64>(fc_[i]) << 12) - base);
        const s16 tmp_ir = clamp_ir(i + 1, static_cast<s32>(diff >> shift), false);
        const s64 res = check_mac_overflow(i + 1, base + static_cast<s64>(ir_[0]) * tmp_ir);
        mac_[i + 1] = static_cast<s32>(res >> shift);
        ir_[i + 1] = clamp_ir(i + 1, mac_[i + 1], lm);
    }
    push_rgb(
        clamp_color(0, mac_[1] >> 4),
        clamp_color(1, mac_[2] >> 4),
        clamp_color(2, mac_[3] >> 4),
        rgbc_[3]);
}

void Gte::execute(u32 cmd) {
    flag_ = 0;
    const bool sf = (cmd & (1u << 19)) != 0;
    const bool lm = (cmd & (1u << 10)) != 0;

    switch (cmd & 0x3Fu) {
        case 0x01: cmd_rtps(0, sf, lm, true); break;
        case 0x06: cmd_nclip(); break;
        case 0x0C: cmd_op(sf, lm); break;
        case 0x10: cmd_dpcs(sf, lm, false); break;
        case 0x11: cmd_intpl(sf, lm); break;
        case 0x12: cmd_mvmva(cmd); break;
        case 0x13: cmd_ncds(0, sf, lm); break;
        case 0x14: cmd_cdp(sf, lm); break;
        case 0x16: cmd_ncds(0, sf, lm); cmd_ncds(1, sf, lm); cmd_ncds(2, sf, lm); break;
        case 0x1B: cmd_nccs(0, sf, lm); break;
        case 0x1C: cmd_cc(sf, lm); break;
        case 0x1E: cmd_ncs(0, sf, lm); break;
        case 0x20: cmd_ncs(0, sf, lm); cmd_ncs(1, sf, lm); cmd_ncs(2, sf, lm); break;
        case 0x28: cmd_sqr(sf, lm); break;
        case 0x29: cmd_dcpl(sf, lm); break;
        case 0x2A: cmd_dpcs(sf, lm, true); cmd_dpcs(sf, lm, true); cmd_dpcs(sf, lm, true); break;
        case 0x2D: cmd_avsz3(); break;
        case 0x2E: cmd_avsz4(); break;
        case 0x30:
            cmd_rtps(0, sf, lm, false);
            cmd_rtps(1, sf, lm, false);
            cmd_rtps(2, sf, lm, true);
            break;
        case 0x3D: cmd_gpf(sf, lm); break;
        case 0x3E: cmd_gpl(sf, lm); break;
        case 0x3F: cmd_nccs(0, sf, lm); cmd_nccs(1, sf, lm); cmd_nccs(2, sf, lm); break;
        default: break;
    }

    finalize_flag();
}

} // namespace spyro3::runtime

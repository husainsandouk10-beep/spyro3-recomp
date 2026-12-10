#pragma once

#include "common/types.hpp"
#include <array>

namespace spyro3::runtime {

// PlayStation 1 Geometry Transformation Engine (COP2).
// Implements the 32 data registers, 32 control registers, UNR division,
// FLAG saturation reporting, and standard GTE commands.
class Gte {
public:
    Gte();
    void reset();

    u32 read_data(u8 reg) const;
    void write_data(u8 reg, u32 value);

    u32 read_ctrl(u8 reg) const;
    void write_ctrl(u8 reg, u32 value);

    void execute(u32 cmd);

    // True 16:9 widescreen projection: scales horizontal offset by 3/4 around OFX
    // so 3D geometry renders unstretched with 33% wider FOV on 16:9 displays.
    void set_widescreen(bool enabled) { widescreen_16_9_ = enabled; }
    bool widescreen() const { return widescreen_16_9_; }

private:
    // GTE Data Registers
    s16 v_[3][3] = {};       // V0, V1, V2 (x, y, z)
    u8  rgbc_[4] = {};       // R, G, B, Code
    u16 otz_ = 0;
    s16 ir_[4] = {};         // IR0..IR3
    s16 sxy_[4][2] = {};     // SXY0..SXY2 (+ SXYP mirror)
    u16 sz_[4] = {};         // SZ0..SZ3
    u8  rgb_fifo_[3][4] = {};// RGB0..RGB2
    u32 res1_ = 0;
    s32 mac_[4] = {};        // MAC0..MAC3
    u32 lzcs_ = 0;
    u32 lzcr_ = 32;

    // GTE Control Registers
    s16 rt_[3][3] = {};      // Rotation matrix
    s32 tr_[3] = {};         // Translation vector
    s16 llm_[3][3] = {};     // Light matrix
    s32 bk_[3] = {};         // Background color
    s16 lcm_[3][3] = {};     // Light color matrix
    s32 fc_[3] = {};         // Far color
    s32 ofx_ = 0;
    s32 ofy_ = 0;
    u16 h_ = 0;
    s16 dqa_ = 0;
    s32 dqb_ = 0;
    s16 zsf3_ = 0;
    s16 zsf4_ = 0;
    u32 flag_ = 0;
    bool widescreen_16_9_ = false;

    // Internal helpers
    s64 check_mac_overflow(int idx, s64 val);
    s64 check_mac0_overflow(s64 val);
    s16 clamp_ir(int idx, s32 val, bool lm);
    s16 clamp_ir0(s32 val);
    s16 clamp_sxy(int axis, s32 val);
    u16 clamp_sz(s32 val);
    u8  clamp_color(int ch, s32 val);
    void push_sxy(s16 sx, s16 sy);
    void push_sz(u16 sz);
    void push_rgb(u8 r, u8 g, u8 b, u8 c);
    u32 divide_unr(u16 h, u16 sz3);
    void finalize_flag();

    // Commands
    void cmd_rtps(int v_idx, bool sf, bool lm, bool calc_dq);
    void cmd_nclip();
    void cmd_avsz3();
    void cmd_avsz4();
    void cmd_op(bool sf, bool lm);
    void cmd_mvmva(u32 cmd);
    void cmd_sqr(bool sf, bool lm);
    void cmd_gpf(bool sf, bool lm);
    void cmd_gpl(bool sf, bool lm);
    void cmd_dpcs(bool sf, bool lm, bool use_fifo);
    void cmd_intpl(bool sf, bool lm);
    void cmd_ncs(int v_idx, bool sf, bool lm);
    void cmd_nccs(int v_idx, bool sf, bool lm);
    void cmd_ncds(int v_idx, bool sf, bool lm);
    void cmd_cc(bool sf, bool lm);
    void cmd_cdp(bool sf, bool lm);
    void cmd_dcpl(bool sf, bool lm);
};

} // namespace spyro3::runtime

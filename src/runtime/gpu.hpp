#pragma once

#include "common/types.hpp"
#include <array>
#include <filesystem>
#include <vector>

namespace spyro3::runtime {

struct GpuPrim {
    float x[3]{};
    float y[3]{};
    u32   col[3]{};
    float u[3]{};
    float v[3]{};
    u16   clut = 0;
    u16   tpage = 0;
    u32   tex_win = 0;
    s16   clip_x1 = 0, clip_y1 = 0, clip_x2 = 1023, clip_y2 = 511;
    bool  textured = false;
    bool  shaded = false;
    bool  raw_tex = false;
    bool  semi_transp = false;
    bool  direct_vram = false;
};

class Gpu {
public:
    static constexpr u32 kVramWidth = 1024;
    static constexpr u32 kVramHeight = 512;

    Gpu();
    void reset();

    void write_gp0(u32 val);
    void write_gp1(u32 val);
    u32 read_gpuread();
    u32 read_gpustat() const;

    const u16* vram() const { return vram_.data(); }
    u16* vram() { return vram_.data(); }

    u32 display_x() const { return disp_x_; }
    u32 display_y() const { return disp_y_; }
    u32 display_width() const;
    u32 display_height() const;
    bool display_enabled() const { return !display_disabled_; }

    u64 gp0_command_count() const { return gp0_cmd_count_; }
    u64 gp1_command_count() const { return gp1_cmd_count_; }
    u64 vram_uploads() const { return vram_uploads_; }
    u64 draw_calls() const { return draw_calls_; }
    u64 display_flips() const { return display_flips_; }

    // Saves either the full 1024x512 VRAM or the active display area as a 24-bit PPM image.
    bool dump_vram_ppm(const std::filesystem::path& path) const;
    bool dump_display_ppm(const std::filesystem::path& path) const;

    // Hardware HD Renderer interface (records exact PS1 primitives for Direct3D 11).
    void set_hw_render_mode(bool enabled) { hw_render_mode_ = enabled; }
    bool hw_render_mode() const { return hw_render_mode_; }
    bool consume_vram_dirty() { const bool d = vram_dirty_; vram_dirty_ = false; return d; }
    void mark_vram_dirty() { vram_dirty_ = true; }

    const std::vector<GpuPrim>& hd_prims() const;
    u64 hd_version() const { return !front_prims_.empty() ? front_prims_version_ : live_prims_version_; }
    u32 hd_disp_x() const { return !front_prims_.empty() ? front_disp_x_ : disp_x_; }
    u32 hd_disp_y() const { return !front_prims_.empty() ? front_disp_y_ : disp_y_; }
    u32 hd_disp_w() const { return !front_prims_.empty() ? front_disp_w_ : display_width(); }
    u32 hd_disp_h() const { return !front_prims_.empty() ? front_disp_h_ : display_height(); }

    void set_log(bool enabled) { log_ = enabled; }

private:
    enum class Gp0Mode {
        Command,
        CpuToVram,
        Polyline,
    };

    void execute_gp0_command();
    void draw_fill_rect(u32 color, s32 x, s32 y, s32 w, s32 h);
    void draw_rect(u32 cmd, s32 x, s32 y, s32 w, s32 h, u32 color, u8 u0, u8 v0, u16 clut);
    void draw_triangle(s32 x0, s32 y0, u32 c0, s32 x1, s32 y1, u32 c1, s32 x2, s32 y2, u32 c2,
                       bool textured, bool shaded, u8 u0, u8 v0, u8 u1, u8 v1, u8 u2, u8 v2,
                       u16 clut, u16 tpage, bool raw_tex, bool semi_transp);
    void copy_vram_to_vram(s32 sx, s32 sy, s32 dx, s32 dy, s32 w, s32 h);
    u16 sample_texel(u32 u, u32 v, u16 clut, u16 tpage, bool& transparent) const;
    void plot_pixel(s32 x, s32 y, u16 rgb555, bool blend, u32 abr, bool tex_stp = false);

    std::vector<u16> vram_; // 1024 * 512 RGB555

    // GP0 packet buffer
    Gp0Mode mode_ = Gp0Mode::Command;
    std::array<u32, 16> cmd_buf_{};
    u32 cmd_len_ = 0;
    u32 cmd_expected_ = 0;

    // VRAM transfer state (CPU <-> VRAM)
    u32 tx_x_ = 0, tx_y_ = 0, tx_w_ = 0, tx_h_ = 0;
    u32 tx_cur_x_ = 0, tx_cur_y_ = 0;
    bool vram_to_cpu_active_ = false;

    // Drawing state
    u16 draw_tpage_ = 0;
    u32 tex_win_ = 0;
    s32 clip_x1_ = 0, clip_y1_ = 0;
    s32 clip_x2_ = 1023, clip_y2_ = 511;
    s32 draw_off_x_ = 0, draw_off_y_ = 0;
    bool set_mask_bit_ = false;
    bool check_mask_bit_ = false;

    // Display state (GP1)
    u32 disp_x_ = 0, disp_y_ = 0;
    u32 disp_x1_ = 0x200, disp_x2_ = 0xC00;
    u32 disp_y1_ = 0x10, disp_y2_ = 0x100;
    u32 disp_mode_ = 0;
    u32 dma_dir_ = 0;
    bool display_disabled_ = true;
    u32 gpuread_latch_ = 0;

    // Stats
    u64 gp0_cmd_count_ = 0;
    u64 gp1_cmd_count_ = 0;
    u64 vram_uploads_ = 0;
    u64 draw_calls_ = 0;
    u64 display_flips_ = 0;
    bool log_ = false;

    // Hardware HD primitive recording (double-buffered by VRAM Y half: 0=y<200, 1=y>=200)
    static constexpr u32 kBufSplitY = 200u;
    bool hw_render_mode_ = false;
    bool vram_dirty_ = true;
    bool tx_touches_front_display_ = false;
    std::vector<GpuPrim> cmds_buf_[2];
    std::vector<GpuPrim> front_prims_;
    int front_buf_idx_ = -1;
    u64 front_prims_version_ = 0;
    u64 live_prims_version_ = 0;
    u32 front_disp_x_ = 0, front_disp_y_ = 0;
    u32 front_disp_w_ = 320, front_disp_h_ = 240;

    void record_prim(const GpuPrim& prim, int buf_idx);
};

} // namespace spyro3::runtime

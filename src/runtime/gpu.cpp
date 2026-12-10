#include "runtime/gpu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace spyro3::runtime {

namespace {

constexpr s8 kPsxDither[4][4] = {
    {-4, +0, -3, +1},
    {+2, -2, +3, -1},
    {-3, +1, -4, +0},
    {+3, -1, +2, -2},
};

inline u8 rgb5_to_8(u32 c5) {
    return static_cast<u8>((c5 << 3) | (c5 >> 2));
}

inline u16 rgb888_to_555_dither(int r, int g, int b, int d) {
    const u16 r5 = static_cast<u16>(std::clamp(r + d, 0, 255) >> 3);
    const u16 g5 = static_cast<u16>(std::clamp(g + d, 0, 255) >> 3);
    const u16 b5 = static_cast<u16>(std::clamp(b + d, 0, 255) >> 3);
    return static_cast<u16>(r5 | (g5 << 5) | (b5 << 10));
}

u16 rgb888_to_555(u32 rgb) {
    const u16 r = static_cast<u16>((rgb >> 3) & 0x1Fu);
    const u16 g = static_cast<u16>((rgb >> 11) & 0x1Fu);
    const u16 b = static_cast<u16>((rgb >> 19) & 0x1Fu);
    return static_cast<u16>(r | (g << 5) | (b << 10));
}

inline u16 blend_rgb555(u16 back, u16 front, u32 abr) {
    const int br = back & 0x1F;
    const int bg = (back >> 5) & 0x1F;
    const int bb = (back >> 10) & 0x1F;
    const int fr = front & 0x1F;
    const int fg = (front >> 5) & 0x1F;
    const int fb = (front >> 10) & 0x1F;

    int r = fr, g = fg, b = fb;
    switch (abr & 3u) {
        case 0: // 0.5*B + 0.5*F (50% translucent: dialogue boxes, water, fades)
            r = (br + fr) >> 1;
            g = (bg + fg) >> 1;
            b = (bb + fb) >> 1;
            break;
        case 1: // B + F (additive glow: fire breath, Sparx aura, sparkles)
            r = std::min(31, br + fr);
            g = std::min(31, bg + fg);
            b = std::min(31, bb + fb);
            break;
        case 2: // B - F (subtractive: shadows, dark fades)
            r = std::max(0, br - fr);
            g = std::max(0, bg - fg);
            b = std::max(0, bb - fb);
            break;
        case 3: // B + 0.25*F (soft additive glow)
            r = std::min(31, br + (fr >> 2));
            g = std::min(31, bg + (fg >> 2));
            b = std::min(31, bb + (fb >> 2));
            break;
    }
    return static_cast<u16>((r & 0x1F) | ((g & 0x1F) << 5) | ((b & 0x1F) << 10));
}

s32 sign_extend_11(u32 v) {
    v &= 0x7FFu;
    return (v & 0x400u) ? static_cast<s32>(v | 0xFFFFF800u) : static_cast<s32>(v);
}

u32 gp0_command_length(u8 op) {
    if (op == 0x00 || op == 0x01 || (op >= 0xE1 && op <= 0xE6)) return 1;
    if (op == 0x02) return 3;
    if (op >= 0x80 && op <= 0x9F) return 4;
    if (op >= 0xA0 && op <= 0xDF) return 3;

    // Polygons (0x20..0x3F)
    if (op >= 0x20 && op <= 0x3F) {
        const bool quad = (op & 0x08) != 0;
        const bool shaded = (op & 0x10) != 0;
        const bool textured = (op & 0x04) != 0;
        const u32 verts = quad ? 4u : 3u;
        u32 words = 1 + verts;
        if (textured) words += verts;
        if (shaded) words += (verts - 1);
        return words;
    }

    // Lines (0x40..0x5F)
    if (op >= 0x40 && op <= 0x5F) {
        const bool shaded = (op & 0x10) != 0;
        return shaded ? 4u : 3u;
    }

    // Rectangles (0x60..0x7F)
    if (op >= 0x60 && op <= 0x7F) {
        const bool textured = (op & 0x04) != 0;
        const u32 sz = (op >> 3) & 3u;
        u32 words = 2; // cmd+color, xy
        if (textured) words += 1;
        if (sz == 0) words += 1; // variable size wh
        return words;
    }

    return 1;
}

} // namespace

Gpu::Gpu()
    : vram_(kVramWidth * kVramHeight, 0) {
    reset();
}

void Gpu::reset() {
    std::fill(vram_.begin(), vram_.end(), u16{0});
    mode_ = Gp0Mode::Command;
    cmd_len_ = 0;
    cmd_expected_ = 0;
    vram_to_cpu_active_ = false;
    draw_tpage_ = 0;
    tex_win_ = 0;
    clip_x1_ = 0; clip_y1_ = 0;
    clip_x2_ = 1023; clip_y2_ = 511;
    draw_off_x_ = 0; draw_off_y_ = 0;
    set_mask_bit_ = false;
    check_mask_bit_ = false;
    disp_x_ = 0; disp_y_ = 0;
    disp_mode_ = 0;
    dma_dir_ = 0;
    display_disabled_ = true;
    gpuread_latch_ = 0;
    gp0_cmd_count_ = 0;
    gp1_cmd_count_ = 0;
    vram_uploads_ = 0;
    draw_calls_ = 0;
    display_flips_ = 0;
    vram_dirty_ = true;
    tx_touches_front_display_ = false;
    cmds_buf_[0].clear();
    cmds_buf_[1].clear();
    front_prims_.clear();
    front_buf_idx_ = -1;
    front_prims_version_ = 0;
    live_prims_version_ = 0;
    front_disp_x_ = 0; front_disp_y_ = 0;
    front_disp_w_ = 320; front_disp_h_ = 240;
}

void Gpu::record_prim(const GpuPrim& prim, int buf_idx) {
    auto& dst = cmds_buf_[buf_idx & 1];
    if (dst.size() < 65536u) {
        dst.push_back(prim);
        if (front_prims_.empty()) {
            ++live_prims_version_;
        }
    }
}

float Gpu::screen_2d_coverage() const {
    const auto& prims = hd_prims();
    const float dw = static_cast<float>(hd_disp_w());
    const float dh = static_cast<float>(hd_disp_h());
    if (prims.empty() || dw <= 0.0f || dh <= 0.0f) return 0.0f;
    double area = 0.0;
    for (const auto& p : prims) {
        if (!p.uv_limited && !p.direct_vram) continue;
        const double a = 0.5 * std::abs((p.x[1] - p.x[0]) * (p.y[2] - p.y[0]) - (p.x[2] - p.x[0]) * (p.y[1] - p.y[0]));
        area += a;
    }
    return static_cast<float>(area / (static_cast<double>(dw) * static_cast<double>(dh)));
}

const std::vector<GpuPrim>& Gpu::hd_prims() const {
    if (!front_prims_.empty()) return front_prims_;
    return cmds_buf_[(disp_y_ >= kBufSplitY) ? 1 : 0];
}

u32 Gpu::display_width() const {
    if (disp_mode_ & 0x40u) return 368;
    switch (disp_mode_ & 3u) {
        case 0: return 256;
        case 1: return 320;
        case 2: return 512;
        case 3: return 640;
    }
    return 320;
}

u32 Gpu::display_height() const {
    return (disp_mode_ & 0x04u) ? 480u : 240u;
}

u32 Gpu::visible_width() const {
    const u32 w = display_width();
    if (disp_x2_ <= disp_x1_) return w;
    u32 div = 8;
    if (disp_mode_ & 0x40u) {
        div = 7;
    } else {
        switch (disp_mode_ & 3u) {
            case 0: div = 10; break;
            case 1: div = 8; break;
            case 2: div = 5; break;
            case 3: div = 4; break;
        }
    }
    const u32 vis = (((disp_x2_ - disp_x1_) / div) + 2u) & ~3u; // GPU outputs whole groups of 4 pixels
    return (vis < 16u) ? w : std::min(vis, w);
}

u32 Gpu::visible_height() const {
    const u32 h = display_height();
    if (disp_y2_ <= disp_y1_) return h;
    u32 lines = disp_y2_ - disp_y1_;
    if (h == 480u) lines *= 2u; // interlaced: each scanline range covers two fields
    return (lines < 16u) ? h : std::min(lines, h);
}

Gpu::ShownArea Gpu::shown_area(float edge_mask_frac) const {
    const u32 w = display_width();
    const u32 m = static_cast<u32>(std::lround(static_cast<double>(w) * std::clamp(edge_mask_frac, 0.0f, 0.25f)));
    ShownArea a{m, std::min(visible_width(), w - m), visible_height()};
    if (a.x_end < a.x_begin) a.x_end = a.x_begin;
    return a;
}

u32 Gpu::read_gpustat() const {
    u32 s = 0;
    s |= (draw_tpage_ & 0x7FFu);
    s |= (set_mask_bit_ ? (1u << 11) : 0u);
    s |= (check_mask_bit_ ? (1u << 12) : 0u);
    s |= (1u << 13); // interlace field
    s |= ((disp_mode_ & 0x3Fu) << 17);
    s |= ((disp_mode_ & 0x40u) ? (1u << 16) : 0u);
    s |= (display_disabled_ ? (1u << 23) : 0u);
    s |= (1u << 26); // ready to receive cmd word
    s |= (vram_to_cpu_active_ ? (1u << 27) : (1u << 27)); // ready to send VRAM to CPU
    s |= (1u << 28); // ready to receive DMA block
    s |= ((dma_dir_ & 3u) << 29);
    if (dma_dir_ != 0) s |= (1u << 25); // DMA request active
    return s;
}

u32 Gpu::read_gpuread() {
    if (!vram_to_cpu_active_) {
        return gpuread_latch_;
    }

    auto next_pixel = [&]() -> u16 {
        const u32 px = (tx_x_ + tx_cur_x_) & 1023u;
        const u32 py = (tx_y_ + tx_cur_y_) & 511u;
        const u16 val = vram_[py * kVramWidth + px];
        if (++tx_cur_x_ >= tx_w_) {
            tx_cur_x_ = 0;
            if (++tx_cur_y_ >= tx_h_) {
                vram_to_cpu_active_ = false;
            }
        }
        return val;
    };

    const u16 lo = next_pixel();
    const u16 hi = vram_to_cpu_active_ ? next_pixel() : 0;
    return static_cast<u32>(lo) | (static_cast<u32>(hi) << 16);
}

void Gpu::write_gp1(u32 val) {
    ++gp1_cmd_count_;
    const u8 cmd = static_cast<u8>((val >> 24) & 0xFFu);
    const u32 param = val & 0x00FFFFFFu;

    switch (cmd) {
        case 0x00: // Reset GPU
            mode_ = Gp0Mode::Command;
            cmd_len_ = 0;
            cmd_expected_ = 0;
            vram_to_cpu_active_ = false;
            display_disabled_ = true;
            dma_dir_ = 0;
            disp_x_ = 0; disp_y_ = 0;
            disp_mode_ = 0;
            draw_tpage_ = 0;
            break;
        case 0x01: // Reset Command Buffer
            mode_ = Gp0Mode::Command;
            cmd_len_ = 0;
            cmd_expected_ = 0;
            break;
        case 0x02: // Ack GPU Interrupt
            break;
        case 0x03: // Display Enable (0=on, 1=off)
            display_disabled_ = (param & 1u) != 0;
            break;
        case 0x04: // DMA Direction
            dma_dir_ = param & 3u;
            break;
        case 0x05: { // Display Area Start
            const u32 new_x = param & 0x3FEu;
            const u32 new_y = (param >> 10) & 0x1FFu;
            // Spyro 3 double-buffers at y=0 and y=228 (some PS1 games use y=224/240/256).
            const int new_buf = (new_y >= kBufSplitY) ? 1 : 0;
            disp_x_ = new_x;
            disp_y_ = new_y;
            ++display_flips_;

            // O(1) swap into front_prims_ and immediately clear cmds_buf_[new_buf] so stale
            // frames can NEVER accumulate across multiple flips!
            if (!cmds_buf_[new_buf].empty()) {
                front_prims_.swap(cmds_buf_[new_buf]);
                cmds_buf_[new_buf].clear();
                front_buf_idx_ = new_buf;
                front_disp_x_ = disp_x_;
                front_disp_y_ = disp_y_;
                front_disp_w_ = display_width();
                front_disp_h_ = display_height();
                ++front_prims_version_;
            }
            break;
        }
        case 0x06: // Horizontal Display Range
            disp_x1_ = param & 0xFFFu;
            disp_x2_ = (param >> 12) & 0xFFFu;
            break;
        case 0x07: // Vertical Display Range
            disp_y1_ = param & 0x3FFu;
            disp_y2_ = (param >> 10) & 0x3FFu;
            break;
        case 0x08: // Display Mode
            disp_mode_ = param & 0xFFu;
            break;
        case 0x10: // Get GPU Info
            switch (param & 0xFu) {
                case 2: gpuread_latch_ = tex_win_; break;
                case 3: gpuread_latch_ = static_cast<u32>(clip_x1_) | (static_cast<u32>(clip_y1_) << 10); break;
                case 4: gpuread_latch_ = static_cast<u32>(clip_x2_) | (static_cast<u32>(clip_y2_) << 10); break;
                case 5: gpuread_latch_ = (static_cast<u32>(draw_off_x_) & 0x7FFu) | ((static_cast<u32>(draw_off_y_) & 0x7FFu) << 11); break;
                case 7: gpuread_latch_ = 2; break; // GPU v2
                default: gpuread_latch_ = 0; break;
            }
            break;
        default:
            break;
    }
}

void Gpu::write_gp0(u32 val) {
    if (mode_ == Gp0Mode::CpuToVram) {
        auto write_pixel = [&](u16 pix) {
            const u32 px = (tx_x_ + tx_cur_x_) & 1023u;
            const u32 py = (tx_y_ + tx_cur_y_) & 511u;
            vram_[py * kVramWidth + px] = pix;
            if (++tx_cur_x_ >= tx_w_) {
                tx_cur_x_ = 0;
                if (++tx_cur_y_ >= tx_h_) {
                    mode_ = Gp0Mode::Command;
                    vram_dirty_ = true;
                    if (tx_touches_front_display_) {
                        tx_touches_front_display_ = false;
                        ++front_prims_version_;
                        ++live_prims_version_;
                    }
                }
            }
        };
        write_pixel(static_cast<u16>(val & 0xFFFFu));
        if (mode_ == Gp0Mode::CpuToVram) {
            write_pixel(static_cast<u16>(val >> 16));
        }
        return;
    }

    if (mode_ == Gp0Mode::Polyline) {
        if ((val & 0xF000F000u) == 0x50005000u) {
            mode_ = Gp0Mode::Command;
            cmd_len_ = 0;
        }
        return;
    }

    if (cmd_len_ == 0) {
        const u8 op = static_cast<u8>(val >> 24);
        // Polyline commands (bit 27 set in 0x48..0x5F) terminate on 0x55555555
        if (op >= 0x40 && op <= 0x5F && (op & 0x08u) != 0) {
            ++gp0_cmd_count_;
            ++draw_calls_;
            mode_ = Gp0Mode::Polyline;
            return;
        }
        cmd_expected_ = gp0_command_length(op);
    }

    if (cmd_len_ < cmd_buf_.size()) {
        cmd_buf_[cmd_len_++] = val;
    }

    if (cmd_len_ >= cmd_expected_) {
        execute_gp0_command();
        cmd_len_ = 0;
        cmd_expected_ = 0;
    }
}

void Gpu::plot_pixel(s32 x, s32 y, u16 rgb555, bool blend, u32 abr, bool tex_stp) {
    if (x < clip_x1_ || x > clip_x2_ || y < clip_y1_ || y > clip_y2_) return;
    if (x < 0 || x >= static_cast<s32>(kVramWidth) || y < 0 || y >= static_cast<s32>(kVramHeight)) return;
    u16& dst = vram_[static_cast<u32>(y) * kVramWidth + static_cast<u32>(x)];
    if (check_mask_bit_ && (dst & 0x8000u) != 0) return;
    u16 out = blend ? blend_rgb555(dst, rgb555, abr) : static_cast<u16>(rgb555 & 0x7FFFu);
    if (set_mask_bit_ || tex_stp) out |= 0x8000u;
    dst = out;
}

u16 Gpu::sample_texel(u32 u, u32 v, u16 clut, u16 tpage, bool& transparent) const {
    if (tex_win_ != 0) {
        const u32 mask_x = (tex_win_ & 0x1Fu) * 8u;
        const u32 mask_y = ((tex_win_ >> 5) & 0x1Fu) * 8u;
        const u32 off_x  = ((tex_win_ >> 10) & 0x1Fu) * 8u;
        const u32 off_y  = ((tex_win_ >> 15) & 0x1Fu) * 8u;
        u = (u & ~mask_x) | (off_x & mask_x);
        v = (v & ~mask_y) | (off_y & mask_y);
    }
    const u32 tx_base = (tpage & 0xFu) * 64u;
    const u32 ty_base = ((tpage >> 4) & 1u) * 256u;
    const u32 depth = (tpage >> 7) & 3u;
    const u32 clut_x = (clut & 0x3Fu) * 16u;
    const u32 clut_y = (clut >> 6) & 0x1FFu;

    u16 texel = 0;
    if (depth == 0) { // 4-bit CLUT
        const u32 vx = (tx_base + (u >> 2)) & 1023u;
        const u32 vy = (ty_base + v) & 511u;
        const u16 word = vram_[vy * kVramWidth + vx];
        const u32 idx = (word >> ((u & 3u) * 4u)) & 0xFu;
        texel = vram_[clut_y * kVramWidth + ((clut_x + idx) & 1023u)];
    } else if (depth == 1) { // 8-bit CLUT
        const u32 vx = (tx_base + (u >> 1)) & 1023u;
        const u32 vy = (ty_base + v) & 511u;
        const u16 word = vram_[vy * kVramWidth + vx];
        const u32 idx = (word >> ((u & 1u) * 8u)) & 0xFFu;
        texel = vram_[clut_y * kVramWidth + ((clut_x + idx) & 1023u)];
    } else { // 15-bit direct
        const u32 vx = (tx_base + u) & 1023u;
        const u32 vy = (ty_base + v) & 511u;
        texel = vram_[vy * kVramWidth + vx];
    }

    transparent = (texel == 0);
    return texel;
}

void Gpu::draw_fill_rect(u32 color, s32 x, s32 y, s32 w, s32 h) {
    const u16 c15 = rgb888_to_555(color);
    const u32 rx = static_cast<u32>(x) & 0x3F0u;
    const u32 ry = static_cast<u32>(y) & 0x1FFu;
    const u32 rw = ((static_cast<u32>(w) & 0x3FFu) + 0xFu) & ~0xFu;
    const u32 rh = static_cast<u32>(h) & 0x1FFu;

    // In hardware HD mode, skip CPU VRAM writes & dirty flags for display-area clears
    // (textures live at x >= 512 and CLUTs start at y >= 456 in Spyro 3's 228-line buffers).
    const bool touches_tex_or_clut = (rx + rw > 512u) || (ry + rh > 456u);
    if (!hw_render_mode_ || touches_tex_or_clut) {
        for (u32 dy = 0; dy < rh; ++dy) {
            const u32 py = (ry + dy) & 511u;
            for (u32 dx = 0; dx < rw; ++dx) {
                const u32 px = (rx + dx) & 1023u;
                vram_[py * kVramWidth + px] = c15;
            }
        }
        vram_dirty_ = true;
    }

    // Record screen-area FillRects for HD renderer (and reset buffer list on full-screen clear).
    if (rx < 640u && rw > 0u && rh > 0u) {
        const int buf_idx = (ry >= kBufSplitY) ? 1 : 0;
        if (rw >= 256u && rh >= 200u) {
            cmds_buf_[buf_idx].clear();
        }
        const float x0 = static_cast<float>(rx);
        const float y0 = static_cast<float>(ry);
        const float x1 = x0 + static_cast<float>(rw);
        const float y1 = y0 + static_cast<float>(rh);
        GpuPrim p1{};
        p1.x[0] = x0; p1.y[0] = y0; p1.x[1] = x1; p1.y[1] = y0; p1.x[2] = x0; p1.y[2] = y1;
        p1.col[0] = p1.col[1] = p1.col[2] = color & 0xFFFFFFu;
        p1.clip_x1 = 0; p1.clip_y1 = 0; p1.clip_x2 = 1023; p1.clip_y2 = 511;
        GpuPrim p2 = p1;
        p2.x[0] = x1; p2.y[0] = y0; p2.x[1] = x1; p2.y[1] = y1; p2.x[2] = x0; p2.y[2] = y1;
        record_prim(p1, buf_idx);
        record_prim(p2, buf_idx);
    }
}

void Gpu::draw_rect(u32 cmd, s32 x, s32 y, s32 w, s32 h, u32 color, u8 u0, u8 v0, u16 clut) {
    const u8 op = static_cast<u8>(cmd >> 24);
    const bool textured = (op & 0x04u) != 0;
    const bool semi_transp = (op & 0x02u) != 0;
    const bool raw_tex = (op & 0x01u) != 0;
    const u32 abr = (draw_tpage_ >> 5) & 3u;
    const u16 flat_c = rgb888_to_555(color);
    const s32 sx0 = x + draw_off_x_;
    const s32 sy0 = y + draw_off_y_;

    const bool flip_x = (draw_tpage_ & 0x1000u) != 0;
    const bool flip_y = (draw_tpage_ & 0x2000u) != 0;

    if (w > 0 && h > 0) {
        const int buf_idx = (clip_y1_ >= static_cast<s32>(kBufSplitY) || draw_off_y_ >= static_cast<s32>(kBufSplitY)) ? 1 : 0;
        const float x0 = static_cast<float>(sx0);
        const float y0 = static_cast<float>(sy0);
        const float x1 = x0 + static_cast<float>(w);
        const float y1 = y0 + static_cast<float>(h);
        const float fu0 = flip_x ? (static_cast<float>(u0) + 1.0f) : static_cast<float>(u0);
        const float fv0 = flip_y ? (static_cast<float>(v0) + 1.0f) : static_cast<float>(v0);
        const float fu1 = flip_x ? (fu0 - static_cast<float>(w)) : (fu0 + static_cast<float>(w));
        const float fv1 = flip_y ? (fv0 - static_cast<float>(h)) : (fv0 + static_cast<float>(h));

        GpuPrim p1{};
        p1.x[0] = x0; p1.y[0] = y0; p1.u[0] = fu0; p1.v[0] = fv0;
        p1.x[1] = x1; p1.y[1] = y0; p1.u[1] = fu1; p1.v[1] = fv0;
        p1.x[2] = x0; p1.y[2] = y1; p1.u[2] = fu0; p1.v[2] = fv1;
        p1.col[0] = p1.col[1] = p1.col[2] = color & 0xFFFFFFu;
        p1.clut = clut;
        p1.tpage = draw_tpage_;
        p1.tex_win = tex_win_;
        p1.clip_x1 = static_cast<s16>(clip_x1_); p1.clip_y1 = static_cast<s16>(clip_y1_);
        p1.clip_x2 = static_cast<s16>(clip_x2_); p1.clip_y2 = static_cast<s16>(clip_y2_);
        p1.textured = textured;
        p1.shaded = false;
        p1.raw_tex = raw_tex;
        p1.semi_transp = semi_transp;
        if (textured) {
            // Exactly the texels the PS1 samples for this sprite: u0..u0+w-1 (or u0-w+1..u0 when flipped).
            const float um = static_cast<float>(u0), vm = static_cast<float>(v0);
            p1.uv_lim[0] = flip_x ? (um - static_cast<float>(w - 1)) : um;
            p1.uv_lim[2] = flip_x ? um : (um + static_cast<float>(w - 1));
            p1.uv_lim[1] = flip_y ? (vm - static_cast<float>(h - 1)) : vm;
            p1.uv_lim[3] = flip_y ? vm : (vm + static_cast<float>(h - 1));
            p1.uv_limited = true;
        }

        GpuPrim p2 = p1;
        p2.x[0] = x1; p2.y[0] = y0; p2.u[0] = fu1; p2.v[0] = fv0;
        p2.x[1] = x1; p2.y[1] = y1; p2.u[1] = fu1; p2.v[1] = fv1;
        p2.x[2] = x0; p2.y[2] = y1; p2.u[2] = fu0; p2.v[2] = fv1;
        record_prim(p1, buf_idx);
        record_prim(p2, buf_idx);
    }

    // In hardware HD mode, skip CPU rasterization for display-buffer draws (keep offscreen texture draws).
    const bool offscreen_tex = (clip_x2_ >= 512 || clip_y2_ >= 456);
    if (hw_render_mode_ && !offscreen_tex) return;

    for (s32 dy = 0; dy < h; ++dy) {
        for (s32 dx = 0; dx < w; ++dx) {
            if (!textured) {
                plot_pixel(sx0 + dx, sy0 + dy, flat_c, semi_transp, abr, false);
            } else {
                bool transp = false;
                const u32 su = flip_x ? (static_cast<u32>(u0 - dx) & 0xFFu) : (static_cast<u32>(u0 + dx) & 0xFFu);
                const u32 sv = flip_y ? (static_cast<u32>(v0 - dy) & 0xFFu) : (static_cast<u32>(v0 + dy) & 0xFFu);
                u16 tex = sample_texel(su, sv, clut, draw_tpage_, transp);
                if (!transp) {
                    const bool stp = (tex & 0x8000u) != 0;
                    if (!raw_tex) {
                        const u32 tr = ((tex & 0x1Fu) * (color & 0xFFu) + 64u) >> 7;
                        const u32 tg = (((tex >> 5) & 0x1Fu) * ((color >> 8) & 0xFFu) + 64u) >> 7;
                        const u32 tb = (((tex >> 10) & 0x1Fu) * ((color >> 16) & 0xFFu) + 64u) >> 7;
                        tex = static_cast<u16>(std::min(tr, 31u) | (std::min(tg, 31u) << 5) | (std::min(tb, 31u) << 10));
                    }
                    plot_pixel(sx0 + dx, sy0 + dy, tex, semi_transp && stp, abr, stp);
                }
            }
        }
    }
    if (offscreen_tex) {
        vram_dirty_ = true;
    }
}

bool Gpu::compute_quad_uv_limits(const s32* vx, const s32* vy, const u8* tu, const u8* tv, float out[4]) {
    // Only screen-axis-aligned rectangles whose U follows X and V follows Y (2D quads). 3D polygons
    // keep their unclamped interpolation.
    const s32 xmin = std::min({vx[0], vx[1], vx[2], vx[3]}), xmax = std::max({vx[0], vx[1], vx[2], vx[3]});
    const s32 ymin = std::min({vy[0], vy[1], vy[2], vy[3]}), ymax = std::max({vy[0], vy[1], vy[2], vy[3]});
    if (xmin == xmax || ymin == ymax) return false;
    int corners = 0;
    int u_at[2] = {-1, -1}, v_at[2] = {-1, -1}; // [0]=left/top edge, [1]=right/bottom edge
    for (int i = 0; i < 4; ++i) {
        const bool left = (vx[i] == xmin), right = (vx[i] == xmax);
        const bool top = (vy[i] == ymin), bottom = (vy[i] == ymax);
        if (!(left || right) || !(top || bottom)) return false;
        corners |= 1 << ((right ? 1 : 0) + (bottom ? 2 : 0));
        const int xi = right ? 1 : 0, yi = bottom ? 1 : 0;
        if (u_at[xi] < 0) u_at[xi] = tu[i]; else if (u_at[xi] != tu[i]) return false;
        if (v_at[yi] < 0) v_at[yi] = tv[i]; else if (v_at[yi] != tv[i]) return false;
    }
    if (corners != 0xF) return false;
    // The PS1 never samples the texel at the right/bottom edge (that pixel column/row is not drawn),
    // so when U grows to the right the last sampled texel is u_right - 1 (same for V downward).
    auto axis = [](int near_edge, int far_edge, float& lo, float& hi) {
        if (far_edge > near_edge) { lo = static_cast<float>(near_edge); hi = static_cast<float>(far_edge - 1); }
        else { lo = static_cast<float>(far_edge); hi = static_cast<float>(near_edge); }
    };
    axis(u_at[0], u_at[1], out[0], out[2]);
    axis(v_at[0], v_at[1], out[1], out[3]);
    return true;
}

void Gpu::draw_triangle(
    s32 x0, s32 y0, u32 c0,
    s32 x1, s32 y1, u32 c1,
    s32 x2, s32 y2, u32 c2,
    bool textured, bool shaded,
    u8 u0, u8 v0, u8 u1, u8 v1, u8 u2, u8 v2,
    u16 clut, u16 tpage, bool raw_tex, bool semi_transp) {

    x0 += draw_off_x_; y0 += draw_off_y_;
    x1 += draw_off_x_; y1 += draw_off_y_;
    x2 += draw_off_x_; y2 += draw_off_y_;

    // Authentic PS1 GPU hardware limit: discard any polygon whose horizontal span >= 1024
    // or vertical span >= 512 (prevents near-plane saturated spikes from shooting across the screen!).
    const s32 span_x = std::max({x0, x1, x2}) - std::min({x0, x1, x2});
    const s32 span_y = std::max({y0, y1, y2}) - std::min({y0, y1, y2});
    if (span_x >= 1024 || span_y >= 512) return;

    {
        const int buf_idx = (clip_y1_ >= static_cast<s32>(kBufSplitY) || draw_off_y_ >= static_cast<s32>(kBufSplitY)) ? 1 : 0;
        GpuPrim p{};
        p.x[0] = static_cast<float>(x0); p.y[0] = static_cast<float>(y0);
        p.x[1] = static_cast<float>(x1); p.y[1] = static_cast<float>(y1);
        p.x[2] = static_cast<float>(x2); p.y[2] = static_cast<float>(y2);
        p.col[0] = c0; p.col[1] = c1; p.col[2] = c2;
        p.u[0] = static_cast<float>(u0); p.v[0] = static_cast<float>(v0);
        p.u[1] = static_cast<float>(u1); p.v[1] = static_cast<float>(v1);
        p.u[2] = static_cast<float>(u2); p.v[2] = static_cast<float>(v2);
        p.clut = clut;
        p.tpage = textured ? tpage : draw_tpage_;
        p.tex_win = tex_win_;
        p.clip_x1 = static_cast<s16>(clip_x1_); p.clip_y1 = static_cast<s16>(clip_y1_);
        p.clip_x2 = static_cast<s16>(clip_x2_); p.clip_y2 = static_cast<s16>(clip_y2_);
        p.textured = textured;
        p.shaded = shaded;
        p.raw_tex = raw_tex;
        p.semi_transp = semi_transp;
        if (textured && pending_uv_limited_) {
            for (int k = 0; k < 4; ++k) p.uv_lim[k] = pending_uv_lim_[k];
            p.uv_limited = true;
        }
        record_prim(p, buf_idx);
    }

    const bool offscreen_tex = (clip_x2_ >= 512 || clip_y2_ >= 456);
    if (hw_render_mode_ && !offscreen_tex) return;

    s32 min_x = std::max({s32{0}, clip_x1_, std::min({x0, x1, x2})});
    s32 max_x = std::min({static_cast<s32>(kVramWidth) - 1, clip_x2_, std::max({x0, x1, x2})});
    s32 min_y = std::max({s32{0}, clip_y1_, std::min({y0, y1, y2})});
    s32 max_y = std::min({static_cast<s32>(kVramHeight) - 1, clip_y2_, std::max({y0, y1, y2})});
    if (min_x > max_x || min_y > max_y) return;

    auto edge = [](s32 ax, s32 ay, s32 bx, s32 by, s32 px, s32 py) -> s64 {
        return static_cast<s64>(px - ax) * (by - ay) - static_cast<s64>(py - ay) * (bx - ax);
    };

    s64 area = edge(x0, y0, x1, y1, x2, y2);
    if (area == 0) return;
    if (area < 0) {
        std::swap(x1, x2); std::swap(y1, y2); std::swap(c1, c2);
        std::swap(u1, u2); std::swap(v1, v2);
        area = -area;
    }

    const u32 abr = ((textured ? tpage : draw_tpage_) >> 5) & 3u;
    const bool dither = ((draw_tpage_ & 0x0200u) != 0) && (shaded || (textured && !raw_tex));
    const s32 r0 = c0 & 0xFF, g0 = (c0 >> 8) & 0xFF, b0 = (c0 >> 16) & 0xFF;
    const s32 r1 = c1 & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = (c1 >> 16) & 0xFF;
    const s32 r2 = c2 & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = (c2 >> 16) & 0xFF;

    // Incremental edge & attribute stepping: zero per-pixel divisions (5-10x faster!).
    const s64 w0_dx = static_cast<s64>(y2 - y1);
    const s64 w1_dx = static_cast<s64>(y0 - y2);
    const s64 w2_dx = static_cast<s64>(y1 - y0);
    const s64 w0_dy = static_cast<s64>(x1 - x2);
    const s64 w1_dy = static_cast<s64>(x2 - x0);
    const s64 w2_dy = static_cast<s64>(x0 - x1);

    const float inv_area = 1.0f / static_cast<float>(area);
    s64 w0_row = edge(x1, y1, x2, y2, min_x, min_y);
    s64 w1_row = edge(x2, y2, x0, y0, min_x, min_y);
    s64 w2_row = edge(x0, y0, x1, y1, min_x, min_y);

    const float dr_dx = (w0_dx * r0 + w1_dx * r1 + w2_dx * r2) * inv_area;
    const float dg_dx = (w0_dx * g0 + w1_dx * g1 + w2_dx * g2) * inv_area;
    const float db_dx = (w0_dx * b0 + w1_dx * b1 + w2_dx * b2) * inv_area;
    const float dr_dy = (w0_dy * r0 + w1_dy * r1 + w2_dy * r2) * inv_area;
    const float dg_dy = (w0_dy * g0 + w1_dy * g1 + w2_dy * g2) * inv_area;
    const float db_dy = (w0_dy * b0 + w1_dy * b1 + w2_dy * b2) * inv_area;

    const float du_dx = textured ? (w0_dx * u0 + w1_dx * u1 + w2_dx * u2) * inv_area : 0.0f;
    const float dv_dx = textured ? (w0_dx * v0 + w1_dx * v1 + w2_dx * v2) * inv_area : 0.0f;
    const float du_dy = textured ? (w0_dy * u0 + w1_dy * u1 + w2_dy * u2) * inv_area : 0.0f;
    const float dv_dy = textured ? (w0_dy * v0 + w1_dy * v1 + w2_dy * v2) * inv_area : 0.0f;

    float r_row = (w0_row * r0 + w1_row * r1 + w2_row * r2) * inv_area;
    float g_row = (w0_row * g0 + w1_row * g1 + w2_row * g2) * inv_area;
    float b_row = (w0_row * b0 + w1_row * b1 + w2_row * b2) * inv_area;
    float u_row = textured ? (w0_row * u0 + w1_row * u1 + w2_row * u2) * inv_area : 0.0f;
    float v_row = textured ? (w0_row * v0 + w1_row * v1 + w2_row * v2) * inv_area : 0.0f;

    const u16 flat_c15 = rgb888_to_555(c0);
    const bool fast_opaque = !semi_transp && !check_mask_bit_ && !set_mask_bit_;
    const s32 min_u = std::min({static_cast<s32>(u0), static_cast<s32>(u1), static_cast<s32>(u2)});
    const s32 max_u = std::max({static_cast<s32>(u0), static_cast<s32>(u1), static_cast<s32>(u2)});
    const s32 min_v = std::min({static_cast<s32>(v0), static_cast<s32>(v1), static_cast<s32>(v2)});
    const s32 max_v = std::max({static_cast<s32>(v0), static_cast<s32>(v1), static_cast<s32>(v2)});

    // Authentic PS1 top-left edge fill rule (excludes bottom/right edges so 2D HUD quads never bleed
    // into adjacent atlas rows and semi-transparent quads never double-blend shared diagonals!).
    auto is_top_left = [](s32 ax, s32 ay, s32 bx, s32 by) -> bool {
        return (by > ay) || (by == ay && bx < ax);
    };
    const s64 bias0 = is_top_left(x1, y1, x2, y2) ? 0 : -1;
    const s64 bias1 = is_top_left(x2, y2, x0, y0) ? 0 : -1;
    const s64 bias2 = is_top_left(x0, y0, x1, y1) ? 0 : -1;

    for (s32 py = min_y; py <= max_y; ++py) {
        const s8* drow = kPsxDither[py & 3];
        u16* vram_row = vram_.data() + static_cast<u32>(py) * kVramWidth;
        s64 w0 = w0_row;
        s64 w1 = w1_row;
        s64 w2 = w2_row;
        float rf = r_row, gf = g_row, bf = b_row;
        float uf = u_row, vf = v_row;

        for (s32 px = min_x; px <= max_x; ++px) {
            if (((w0 + bias0) | (w1 + bias1) | (w2 + bias2)) >= 0) {
                const int dv = dither ? static_cast<int>(drow[px & 3]) : 0;
                if (!textured) {
                    const u16 c15 = shaded ? rgb888_to_555_dither(static_cast<int>(rf), static_cast<int>(gf), static_cast<int>(bf), dv) : flat_c15;
                    if (fast_opaque) {
                        vram_row[px] = c15;
                    } else {
                        plot_pixel(px, py, c15, semi_transp, abr, false);
                    }
                } else {
                    const u32 u = static_cast<u32>(std::clamp(static_cast<s32>(uf), min_u, max_u)) & 0xFFu;
                    const u32 v = static_cast<u32>(std::clamp(static_cast<s32>(vf), min_v, max_v)) & 0xFFu;
                    bool transp = false;
                    u16 tex = sample_texel(u, v, clut, tpage, transp);
                    if (!transp) {
                        const bool stp = (tex & 0x8000u) != 0;
                        if (!raw_tex) {
                            const int ri = shaded ? std::clamp(static_cast<int>(rf), 0, 255) : r0;
                            const int gi = shaded ? std::clamp(static_cast<int>(gf), 0, 255) : g0;
                            const int bi = shaded ? std::clamp(static_cast<int>(bf), 0, 255) : b0;
                            const int tr8 = std::min(255, (static_cast<int>(tex & 0x1Fu) * ri) >> 4);
                            const int tg8 = std::min(255, (static_cast<int>((tex >> 5) & 0x1Fu) * gi) >> 4);
                            const int tb8 = std::min(255, (static_cast<int>((tex >> 10) & 0x1Fu) * bi) >> 4);
                            tex = rgb888_to_555_dither(tr8, tg8, tb8, dv);
                        }
                        if (fast_opaque) {
                            vram_row[px] = static_cast<u16>((tex & 0x7FFFu) | (stp ? 0x8000u : 0u));
                        } else {
                            plot_pixel(px, py, tex, semi_transp && stp, abr, stp);
                        }
                    }
                }
            }
            w0 += w0_dx; w1 += w1_dx; w2 += w2_dx;
            if (shaded) { rf += dr_dx; gf += dg_dx; bf += db_dx; }
            if (textured) { uf += du_dx; vf += dv_dx; }
        }
        w0_row += w0_dy; w1_row += w1_dy; w2_row += w2_dy;
        if (shaded) { r_row += dr_dy; g_row += dg_dy; b_row += db_dy; }
        if (textured) { u_row += du_dy; v_row += dv_dy; }
    }
    if (offscreen_tex) {
        vram_dirty_ = true;
    }
}

void Gpu::copy_vram_to_vram(s32 sx, s32 sy, s32 dx, s32 dy, s32 w, s32 h) {
    if (w <= 0) w = 1024;
    if (h <= 0) h = 512;

    const bool display_only_copy = (w >= 256 && h >= 200 && sx >= 0 && dx >= 0 &&
                                    sx + w <= 512 && dx + w <= 512 &&
                                    sy >= 0 && dy >= 0 && sy + h <= 456 && dy + h <= 456);
    if (!hw_render_mode_ || !display_only_copy) {
        for (s32 y = 0; y < h; ++y) {
            const u32 spy = static_cast<u32>(sy + y) & 511u;
            const u32 dpy = static_cast<u32>(dy + y) & 511u;
            for (s32 x = 0; x < w; ++x) {
                const u32 spx = static_cast<u32>(sx + x) & 1023u;
                const u32 dpx = static_cast<u32>(dx + x) & 1023u;
                vram_[dpy * kVramWidth + dpx] = vram_[spy * kVramWidth + spx];
            }
        }
        vram_dirty_ = true;
    }

    // Mirror full-screen buffer copies (e.g. Pause/Atlas backdrop) at full HD resolution!
    if (w >= 256 && h >= 200 && sx < 512 && dx < 512) {
        const int src_buf = (sy >= static_cast<s32>(kBufSplitY)) ? 1 : 0;
        const int dst_buf = (dy >= static_cast<s32>(kBufSplitY)) ? 1 : 0;
        const auto& src_list = !cmds_buf_[src_buf].empty()
            ? cmds_buf_[src_buf]
            : ((src_buf == front_buf_idx_) ? front_prims_ : cmds_buf_[src_buf]);
        if (src_buf != dst_buf && !src_list.empty()) {
            const float dy_off = static_cast<float>(dy - sy);
            const s16 dy_clip = static_cast<s16>(dy - sy);
            cmds_buf_[dst_buf] = src_list;
            for (auto& p : cmds_buf_[dst_buf]) {
                p.y[0] += dy_off; p.y[1] += dy_off; p.y[2] += dy_off;
                p.clip_y1 = static_cast<s16>(p.clip_y1 + dy_clip);
                p.clip_y2 = static_cast<s16>(p.clip_y2 + dy_clip);
            }
        }
    }
}

void Gpu::execute_gp0_command() {
    ++gp0_cmd_count_;
    const u32 cmd = cmd_buf_[0];
    const u8 op = static_cast<u8>(cmd >> 24);

    if (op == 0x00 || op == 0x01) return;

    if (op == 0x02) { // Quick Rectangle Fill
        ++draw_calls_;
        const s32 x = static_cast<s32>(cmd_buf_[1] & 0xFFFFu);
        const s32 y = static_cast<s32>(cmd_buf_[1] >> 16);
        const s32 w = static_cast<s32>(cmd_buf_[2] & 0xFFFFu);
        const s32 h = static_cast<s32>(cmd_buf_[2] >> 16);
        draw_fill_rect(cmd & 0xFFFFFFu, x, y, w, h);
        return;
    }

    if (op >= 0x80 && op <= 0x9F) { // VRAM to VRAM copy
        copy_vram_to_vram(
            static_cast<s32>(cmd_buf_[1] & 0x3FFu), static_cast<s32>((cmd_buf_[1] >> 16) & 0x1FFu),
            static_cast<s32>(cmd_buf_[2] & 0x3FFu), static_cast<s32>((cmd_buf_[2] >> 16) & 0x1FFu),
            static_cast<s32>(cmd_buf_[3] & 0x3FFu), static_cast<s32>((cmd_buf_[3] >> 16) & 0x1FFu));
        return;
    }

    if (op >= 0xA0 && op <= 0xBF) { // CPU to VRAM image upload
        tx_x_ = cmd_buf_[1] & 0x3FFu;
        tx_y_ = (cmd_buf_[1] >> 16) & 0x1FFu;
        tx_w_ = cmd_buf_[2] & 0x3FFu; if (tx_w_ == 0) tx_w_ = 1024;
        tx_h_ = (cmd_buf_[2] >> 16) & 0x1FFu; if (tx_h_ == 0) tx_h_ = 512;
        tx_cur_x_ = 0; tx_cur_y_ = 0;
        mode_ = Gp0Mode::CpuToVram;
        ++vram_uploads_;
        tx_touches_front_display_ = false;

        // Direct CPU->VRAM uploads into the display framebuffer (Sony/Universal/Insomniac boot logos,
        // splash screens, and FMV strips): record direct VRAM quads so HD mode displays them too,
        // while avoiding stomping active 3D scenes with tiny partial uploads.
        if (tx_x_ < 512u && (tx_x_ + tx_w_) <= 512u && tx_y_ < 456u && tx_w_ >= 16u && tx_h_ >= 16u) {
            const int buf_idx = (tx_y_ >= kBufSplitY) ? 1 : 0;
            const float x0 = static_cast<float>(tx_x_);
            const float y0 = static_cast<float>(tx_y_);
            const float x1 = x0 + static_cast<float>(tx_w_);
            const float y1 = y0 + static_cast<float>(tx_h_);

            GpuPrim p1{};
            p1.x[0] = x0; p1.y[0] = y0; p1.u[0] = x0; p1.v[0] = y0;
            p1.x[1] = x1; p1.y[1] = y0; p1.u[1] = x1; p1.v[1] = y0;
            p1.x[2] = x0; p1.y[2] = y1; p1.u[2] = x0; p1.v[2] = y1;
            p1.col[0] = p1.col[1] = p1.col[2] = 0xFFFFFFu;
            p1.clip_x1 = 0; p1.clip_y1 = 0; p1.clip_x2 = 1023; p1.clip_y2 = 511;
            p1.direct_vram = true;

            GpuPrim p2 = p1;
            p2.x[0] = x1; p2.y[0] = y0; p2.u[0] = x1; p2.v[0] = y0;
            p2.x[1] = x1; p2.y[1] = y1; p2.u[1] = x1; p2.v[1] = y1;
            p2.x[2] = x0; p2.y[2] = y1; p2.u[2] = x0; p2.v[2] = y1;

            record_prim(p1, buf_idx);
            record_prim(p2, buf_idx);

            // If uploading directly into the currently displayed front buffer (no GP1(0x05) flip),
            // mirror into front_prims_ so the logo appears live as soon as the upload finishes!
            const int disp_buf = (disp_y_ >= kBufSplitY) ? 1 : 0;
            if (buf_idx == disp_buf && front_prims_.size() < 128u) {
                tx_touches_front_display_ = true;
                if (front_buf_idx_ == buf_idx) {
                    if (tx_w_ >= 256u && tx_h_ >= 200u) {
                        front_prims_.clear();
                    }
                    if (front_prims_.size() + 2u <= 65536u) {
                        front_prims_.push_back(p1);
                        front_prims_.push_back(p2);
                    }
                    front_disp_x_ = disp_x_;
                    front_disp_y_ = disp_y_;
                    front_disp_w_ = display_width();
                    front_disp_h_ = display_height();
                }
            }
        }

        if (log_) {
            std::printf("[GPU] VRAM Upload (%u,%u) %ux%u\n", tx_x_, tx_y_, tx_w_, tx_h_);
        }
        return;
    }

    if (op >= 0xC0 && op <= 0xDF) { // VRAM to CPU download
        tx_x_ = cmd_buf_[1] & 0x3FFu;
        tx_y_ = (cmd_buf_[1] >> 16) & 0x1FFu;
        tx_w_ = cmd_buf_[2] & 0x3FFu; if (tx_w_ == 0) tx_w_ = 1024;
        tx_h_ = (cmd_buf_[2] >> 16) & 0x1FFu; if (tx_h_ == 0) tx_h_ = 512;
        tx_cur_x_ = 0; tx_cur_y_ = 0;
        vram_to_cpu_active_ = true;
        return;
    }

    if (op == 0xE1) { draw_tpage_ = static_cast<u16>(cmd & 0x3FFFu); return; }
    if (op == 0xE2) { tex_win_ = cmd & 0xFFFFFu; return; }
    if (op == 0xE3) { clip_x1_ = static_cast<s32>(cmd & 0x3FFu); clip_y1_ = static_cast<s32>((cmd >> 10) & 0x1FFu); return; }
    if (op == 0xE4) { clip_x2_ = static_cast<s32>(cmd & 0x3FFu); clip_y2_ = static_cast<s32>((cmd >> 10) & 0x1FFu); return; }
    if (op == 0xE5) { draw_off_x_ = sign_extend_11(cmd); draw_off_y_ = sign_extend_11(cmd >> 11); return; }
    if (op == 0xE6) { set_mask_bit_ = (cmd & 1u) != 0; check_mask_bit_ = (cmd & 2u) != 0; return; }

    // Polygons (0x20..0x3F)
    if (op >= 0x20 && op <= 0x3F) {
        ++draw_calls_;
        const bool quad = (op & 0x08u) != 0;
        const bool shaded = (op & 0x10u) != 0;
        const bool textured = (op & 0x04u) != 0;
        const bool semi_transp = (op & 0x02u) != 0;
        const bool raw_tex = (op & 0x01u) != 0;
        const u32 verts = quad ? 4u : 3u;

        s32 vx[4]{}, vy[4]{};
        u32 col[4]{};
        u8 tu[4]{}, tv[4]{};
        u16 clut = 0;
        u16 tpage = draw_tpage_;

        u32 idx = 0;
        for (u32 i = 0; i < verts; ++i) {
            if (i == 0 || shaded) {
                col[i] = cmd_buf_[idx++] & 0xFFFFFFu;
            } else {
                col[i] = col[0];
            }
            const u32 xy = cmd_buf_[idx++];
            vx[i] = sign_extend_11(xy);
            vy[i] = sign_extend_11(xy >> 16);
            if (textured) {
                const u32 uv = cmd_buf_[idx++];
                tu[i] = static_cast<u8>(uv & 0xFFu);
                tv[i] = static_cast<u8>((uv >> 8) & 0xFFu);
                if (i == 0) clut = static_cast<u16>(uv >> 16);
                if (i == 1) {
                    tpage = static_cast<u16>(uv >> 16);
                    draw_tpage_ = (draw_tpage_ & ~0x1FFu) | (tpage & 0x1FFu);
                }
            }
        }

        pending_uv_limited_ = textured && quad && compute_quad_uv_limits(vx, vy, tu, tv, pending_uv_lim_);
        draw_triangle(vx[0], vy[0], col[0], vx[1], vy[1], col[1], vx[2], vy[2], col[2],
                      textured, shaded, tu[0], tv[0], tu[1], tv[1], tu[2], tv[2], clut, tpage, raw_tex, semi_transp);
        if (quad) {
            draw_triangle(vx[1], vy[1], col[1], vx[2], vy[2], col[2], vx[3], vy[3], col[3],
                          textured, shaded, tu[1], tv[1], tu[2], tv[2], tu[3], tv[3], clut, tpage, raw_tex, semi_transp);
        }
        pending_uv_limited_ = false;
        return;
    }

    // Lines (0x40..0x5F, non-polyline)
    if (op >= 0x40 && op <= 0x5F && (op & 0x08u) == 0) {
        ++draw_calls_;
        const bool shaded = (op & 0x10u) != 0;
        const bool semi_transp = (op & 0x02u) != 0;
        const u32 c0 = cmd_buf_[0] & 0xFFFFFFu;
        const s32 x0 = sign_extend_11(cmd_buf_[1]) + draw_off_x_;
        const s32 y0 = sign_extend_11(cmd_buf_[1] >> 16) + draw_off_y_;
        const u32 c1 = shaded ? (cmd_buf_[2] & 0xFFFFFFu) : c0;
        const u32 xy1 = shaded ? cmd_buf_[3] : cmd_buf_[2];
        const s32 x1 = sign_extend_11(xy1) + draw_off_x_;
        const s32 y1 = sign_extend_11(xy1 >> 16) + draw_off_y_;
        if (std::abs(x1 - x0) >= 1024 || std::abs(y1 - y0) >= 512) return;

        // Record thin 1px quad for HD renderer
        const int buf_idx = (clip_y1_ >= static_cast<s32>(kBufSplitY) || draw_off_y_ >= static_cast<s32>(kBufSplitY)) ? 1 : 0;
        const float dx = static_cast<float>(x1 - x0);
        const float dy = static_cast<float>(y1 - y0);
        const float ox = (std::abs(dy) >= std::abs(dx)) ? 1.0f : 0.0f;
        const float oy = (std::abs(dy) >= std::abs(dx)) ? 0.0f : 1.0f;
        GpuPrim p1{};
        p1.x[0] = static_cast<float>(x0);      p1.y[0] = static_cast<float>(y0);      p1.col[0] = c0;
        p1.x[1] = static_cast<float>(x1);      p1.y[1] = static_cast<float>(y1);      p1.col[1] = c1;
        p1.x[2] = static_cast<float>(x0) + ox; p1.y[2] = static_cast<float>(y0) + oy; p1.col[2] = c0;
        p1.tpage = draw_tpage_;
        p1.clip_x1 = static_cast<s16>(clip_x1_); p1.clip_y1 = static_cast<s16>(clip_y1_);
        p1.clip_x2 = static_cast<s16>(clip_x2_); p1.clip_y2 = static_cast<s16>(clip_y2_);
        p1.shaded = shaded;
        p1.semi_transp = semi_transp;
        GpuPrim p2 = p1;
        p2.x[0] = static_cast<float>(x1);      p2.y[0] = static_cast<float>(y1);      p2.col[0] = c1;
        p2.x[1] = static_cast<float>(x1) + ox; p2.y[1] = static_cast<float>(y1) + oy; p2.col[1] = c1;
        p2.x[2] = static_cast<float>(x0) + ox; p2.y[2] = static_cast<float>(y0) + oy; p2.col[2] = c0;
        record_prim(p1, buf_idx);
        record_prim(p2, buf_idx);

        if (!hw_render_mode_ || clip_x2_ >= 512 || clip_y2_ >= 456) {
            const u32 abr = (draw_tpage_ >> 5) & 3u;
            const s32 steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
            const s32 r0 = c0 & 0xFF, g0 = (c0 >> 8) & 0xFF, b0 = (c0 >> 16) & 0xFF;
            const s32 r1 = c1 & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = (c1 >> 16) & 0xFF;
            for (s32 s = 0; s <= steps; ++s) {
                const s32 px = (steps == 0) ? x0 : (x0 + (x1 - x0) * s / steps);
                const s32 py = (steps == 0) ? y0 : (y0 + (y1 - y0) * s / steps);
                const u16 col15 = (shaded && steps > 0)
                    ? rgb888_to_555_dither(r0 + (r1 - r0) * s / steps, g0 + (g1 - g0) * s / steps, b0 + (b1 - b0) * s / steps, 0)
                    : rgb888_to_555(c0);
                plot_pixel(px, py, col15, semi_transp, abr, false);
            }
        }
        return;
    }

    // Rectangles / Sprites (0x60..0x7F)
    if (op >= 0x60 && op <= 0x7F) {
        ++draw_calls_;
        const bool textured = (op & 0x04u) != 0;
        const u32 sz_code = (op >> 3) & 3u;
        const u32 color = cmd & 0xFFFFFFu;
        const s32 x = sign_extend_11(cmd_buf_[1]);
        const s32 y = sign_extend_11(cmd_buf_[1] >> 16);

        u32 idx = 2;
        u8 u0 = 0, v0 = 0;
        u16 clut = 0;
        if (textured) {
            const u32 uv = cmd_buf_[idx++];
            u0 = static_cast<u8>(uv & 0xFFu);
            v0 = static_cast<u8>((uv >> 8) & 0xFFu);
            clut = static_cast<u16>(uv >> 16);
        }

        s32 w = 1, h = 1;
        if (sz_code == 0) {
            w = static_cast<s32>(cmd_buf_[idx] & 0x3FFu);
            h = static_cast<s32>((cmd_buf_[idx] >> 16) & 0x1FFu);
        } else if (sz_code == 2) {
            w = 8; h = 8;
        } else if (sz_code == 3) {
            w = 16; h = 16;
        }
        draw_rect(cmd, x, y, w, h, color, u0, v0, clut);
        return;
    }
}

bool Gpu::dump_vram_ppm(const std::filesystem::path& path) const {
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    f << "P6\n" << kVramWidth << " " << kVramHeight << "\n255\n";
    std::vector<u8> row(kVramWidth * 3);
    for (u32 y = 0; y < kVramHeight; ++y) {
        for (u32 x = 0; x < kVramWidth; ++x) {
            const u16 c = vram_[y * kVramWidth + x];
            row[x * 3 + 0] = rgb5_to_8(c & 0x1Fu);
            row[x * 3 + 1] = rgb5_to_8((c >> 5) & 0x1Fu);
            row[x * 3 + 2] = rgb5_to_8((c >> 10) & 0x1Fu);
        }
        f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return true;
}

bool Gpu::dump_display_ppm(const std::filesystem::path& path) const {
    const u32 w = display_width();
    const u32 h = display_height();
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    f << "P6\n" << w << " " << h << "\n255\n";
    std::vector<u8> row(w * 3);
    for (u32 y = 0; y < h; ++y) {
        const u32 py = (disp_y_ + y) & 511u;
        for (u32 x = 0; x < w; ++x) {
            const u32 px = (disp_x_ + x) & 1023u;
            const u16 c = vram_[py * kVramWidth + px];
            row[x * 3 + 0] = rgb5_to_8(c & 0x1Fu);
            row[x * 3 + 1] = rgb5_to_8((c >> 5) & 0x1Fu);
            row[x * 3 + 2] = rgb5_to_8((c >> 10) & 0x1Fu);
        }
        f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return true;
}

} // namespace spyro3::runtime

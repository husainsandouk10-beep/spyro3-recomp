#pragma once

#include "common/types.hpp"
#include "runtime/gpu.hpp"
#include <filesystem>
#include <memory>
#include <string>

namespace spyro3::runtime {

// Hardware-accelerated Direct3D 11 HD renderer for PlayStation 1 GPU primitives.
// Renders PS1 polygons/sprites at native window / 1080p / 4K resolution using live
// 1024x512 R16_UINT VRAM texture lookups and exact PS1 4-mode semi-transparency.
class RendererD3D11 {
public:
    RendererD3D11();
    ~RendererD3D11();

    RendererD3D11(const RendererD3D11&) = delete;
    RendererD3D11& operator=(const RendererD3D11&) = delete;

    bool init(void* hwnd, int width, int height);
    // Initializes Direct3D 11 in offscreen/headless mode (no HWND or swapchain required) for automated HD QA.
    bool init_headless(int width, int height);
    void shutdown();

    void resize(int width, int height);

    // Renders the current frame in either HD D3D11 mode, Classic software VRAM mode, or Full VRAM view.
    // If `save_bmp_path` is provided, captures the HD backbuffer cleanly right before Present().
    void render(Gpu& gpu, bool hd_mode, bool widescreen_16_9, bool show_full_vram,
                const std::filesystem::path* save_bmp_path = nullptr);

    // Saves the currently rendered HD D3D11 backbuffer as a 24-bit Windows BMP screenshot.
    bool save_backbuffer_bmp(const std::filesystem::path& path);

    bool is_ready() const;
    bool is_warp() const;
    std::string adapter_name() const;
    // Wall time spent in D3DCompile during init (for [BOOT] timing).
    double shader_compile_ms() const { return shader_compile_ms_; }
    // Blacks out this fraction of the picture width at the left and right edge (TV-style overscan
    // mask for full-screen 2D screens whose images do not reach the screen edges). 0 = off.
    void set_edge_mask(float frac) { edge_mask_frac_ = frac; }
    u32 last_prim_count() const;
    u32 last_batch_count() const;
    int width() const { return width_; }
    int height() const { return height_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    int width_ = 0;
    double shader_compile_ms_ = 0.0;
    float edge_mask_frac_ = 0.0f;
    int height_ = 0;
};

} // namespace spyro3::runtime

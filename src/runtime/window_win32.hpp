#pragma once

#include "common/types.hpp"
#include "runtime/gpu.hpp"
#include "runtime/renderer_d3d11.hpp"
#include "runtime/sio0.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace spyro3::runtime {

// Lightweight native Win32 display window + Keyboard & XInput gamepad reader.
class Win32Window {
public:
    Win32Window();
    ~Win32Window();

    bool create(const std::string& title, int width = 1280, int height = 720);
    void destroy();

    // Pumps window events; returns false if the user closed the window.
    bool poll_events();

    // Presents via Direct3D 11 HD hardware renderer (falling back to Win32 GDI if D3D11 is unavailable).
    void present(Gpu& gpu, const std::filesystem::path* save_bmp_path = nullptr);

    // Combines live keyboard keys + XInput gamepad #0..3 into a PS1 DualShock PadState.
    PadState read_pad_state() const;

    // Sends DualShock vibration strength (0..255) to the active Xbox/PC XInput controller.
    void set_rumble(u8 small_motor, u8 large_motor);

    // Toggles borderless fullscreen (also bound to Alt+Enter and F11).
    void toggle_fullscreen();
    bool is_fullscreen() const { return fullscreen_; }
    bool hd_mode() const { return hd_mode_ && d3d11_.is_ready(); }
    bool widescreen_mode() const { return widescreen_16_9_; }
    void set_hd_mode(bool enabled) { hd_mode_ = enabled; }
    void set_widescreen_mode(bool enabled) { widescreen_16_9_ = enabled; }
    // Shows the current screen 4:3 with black side bars even in 16:9 mode (full-screen 2D screens).
    void set_force_4_3(bool force) { force_4_3_ = force; }
    // Blacks out this fraction of the picture width at each side (see RendererD3D11::set_edge_mask).
    void set_edge_mask(float frac) { edge_mask_frac_ = frac; }
    bool d3d11_ready() const { return d3d11_.is_ready(); }
    std::string gpu_adapter_name() const { return d3d11_.adapter_name(); }
    double d3d11_init_ms() const { return d3d11_init_ms_; }
    double d3d11_shader_ms() const { return d3d11_.shader_compile_ms(); }
    u32 last_hd_prims() const { return d3d11_.last_prim_count(); }
    u32 last_hd_batches() const { return d3d11_.last_batch_count(); }

    bool is_open() const { return open_; }
    // True if the window was closed with Esc (player quit) rather than the close button / Alt+F4.
    bool quit_by_player() const { return quit_by_player_; }
    // Leaves fullscreen and shows a modal error message box owned by the game window (if any).
    void show_error_box(const std::string& title, const std::string& text);
    bool show_full_vram() const { return show_full_vram_; }
    bool consume_snapshot_request();
    void set_status_banner(const std::string& msg, u32 frames = 120);

private:
    void* hwnd_ = nullptr;
    void* hdc_ = nullptr;
    RendererD3D11 d3d11_;
    bool open_ = false;
    bool show_full_vram_ = false;
    bool fullscreen_ = false;
    bool hd_mode_ = true;
    bool widescreen_16_9_ = true;
    bool force_4_3_ = false;
    float edge_mask_frac_ = 0.0f;
    bool snapshot_requested_ = false;
    bool quit_by_player_ = false;
    double d3d11_init_ms_ = 0.0;
    std::string status_banner_;
    u32 banner_frames_ = 0;
    u16 kb_buttons_ = 0xFFFFu;
    std::vector<u32> rgba_buf_;
    u64 frame_counter_ = 0;
    mutable int active_xinput_slot_ = 0;
    u8 last_rumble_small_ = 0;
    u8 last_rumble_large_ = 0;
    u32 saved_placement_[11]{}; // WINDOWPLACEMENT storage without pulling <windows.h> into header

    void update_key(u32 vk, bool down);
    static long long __stdcall wnd_proc(void* hwnd, u32 msg, unsigned long long wparam, long long lparam);
};

} // namespace spyro3::runtime

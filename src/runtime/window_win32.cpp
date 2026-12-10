#include "runtime/window_win32.hpp"

#include <chrono>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xinput.h>
#endif

#include <algorithm>
#include <cstdio>

namespace spyro3::runtime {

namespace {

#ifdef _WIN32
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using XInputSetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);

HMODULE get_xinput_module() {
    static bool loaded = false;
    static HMODULE mod = nullptr;
    if (!loaded) {
        loaded = true;
        mod = LoadLibraryA("xinput1_4.dll");
        if (!mod) mod = LoadLibraryA("xinput1_3.dll");
        if (!mod) mod = LoadLibraryA("xinput9_1_0.dll");
    }
    return mod;
}

XInputGetStateFn get_xinput_fn() {
    static XInputGetStateFn fn = []() -> XInputGetStateFn {
        HMODULE mod = get_xinput_module();
        return mod ? reinterpret_cast<XInputGetStateFn>(GetProcAddress(mod, "XInputGetState")) : nullptr;
    }();
    return fn;
}

XInputSetStateFn get_xinput_set_fn() {
    static XInputSetStateFn fn = []() -> XInputSetStateFn {
        HMODULE mod = get_xinput_module();
        return mod ? reinterpret_cast<XInputSetStateFn>(GetProcAddress(mod, "XInputSetState")) : nullptr;
    }();
    return fn;
}

u8 axis_to_psx(SHORT val, bool invert = false) {
    int v = invert ? -static_cast<int>(val) : static_cast<int>(val);
    if (v > -6000 && v < 6000) return 0x80; // deadzone
    int mapped = ((v + 32768) * 255) / 65535;
    return static_cast<u8>(std::clamp(mapped, 0, 255));
}
#endif

} // namespace

Win32Window::Win32Window() = default;

Win32Window::~Win32Window() {
    destroy();
}

#ifdef _WIN32

long long __stdcall Win32Window::wnd_proc(void* raw_hwnd, u32 msg, unsigned long long wparam, long long lparam) {
    HWND hwnd = reinterpret_cast<HWND>(raw_hwnd);
    auto* self = reinterpret_cast<Win32Window*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CLOSE:
            if (self) self->open_ = false;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (self) self->open_ = false;
            PostQuitMessage(0);
            return 0;
        case WM_SYSKEYDOWN:
            if (self && wparam == VK_RETURN && (lparam & (1LL << 29)) != 0) {
                if ((lparam & 0x40000000LL) == 0) {
                    self->toggle_fullscreen();
                }
                return 0; // Suppress Windows Alt+Enter system beep
            }
            return DefWindowProcA(hwnd, msg, wparam, lparam);
        case WM_KEYDOWN:
            if (self) {
                if (wparam == VK_ESCAPE) {
                    if (self->fullscreen_) {
                        self->toggle_fullscreen();
                    } else {
                        self->quit_by_player_ = true;
                        self->open_ = false;
                        PostMessageA(hwnd, WM_CLOSE, 0, 0);
                    }
                } else if (wparam == VK_F1 && (lparam & 0x40000000LL) == 0) {
                    self->hd_mode_ = !self->hd_mode_;
                    self->set_status_banner(self->hd_mode_ ? "Renderer: Direct3D 11 HD" : "Renderer: Classic PS1 Software", 90);
                } else if (wparam == VK_F2 && (lparam & 0x40000000LL) == 0) {
                    self->widescreen_16_9_ = !self->widescreen_16_9_;
                    self->set_status_banner(self->widescreen_16_9_ ? "Aspect: True 16:9 Widescreen" : "Aspect: Classic 4:3", 90);
                } else if (wparam == VK_F11 && (lparam & 0x40000000LL) == 0) {
                    self->toggle_fullscreen();
                } else if (wparam == VK_TAB) {
                    self->show_full_vram_ = !self->show_full_vram_;
                } else if (wparam == VK_F12 && (lparam & 0x40000000LL) == 0) {
                    self->snapshot_requested_ = true;
                } else {
                    self->update_key(static_cast<u32>(wparam), true);
                }
            }
            return 0;
        case WM_KEYUP:
            if (self) {
                self->update_key(static_cast<u32>(wparam), false);
            }
            return 0;
        case WM_ERASEBKGND:
            if (self && self->frame_counter_ > 0) return 1;
            return DefWindowProcA(hwnd, msg, wparam, lparam);
        case WM_KILLFOCUS:
            if (self) {
                self->kb_buttons_ = 0xFFFFu;
                self->set_rumble(0, 0);
            }
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wparam, lparam);
    }
}

void Win32Window::update_key(u32 vk, bool down) {
    // PS1 Digital/DualShock bit positions (active-low: 0 = pressed):
    // 0:Select, 3:Start, 4:Up, 5:Right, 6:Down, 7:Left,
    // 8:L2, 9:R2, 10:L1, 11:R1, 12:Triangle, 13:Circle, 14:Cross, 15:Square
    int bit = -1;
    switch (vk) {
        case VK_BACK:
        case VK_RSHIFT: bit = 0; break;  // Select (Guidebook / Atlas)
        case VK_RETURN: bit = 3; break;  // Start
        case VK_UP:
        case 'W':       bit = 4; break;  // Up
        case VK_RIGHT:
        case 'D':       bit = 5; break;  // Right
        case VK_DOWN:
        case 'S':       bit = 6; break;  // Down
        case VK_LEFT:
        case 'A':       bit = 7; break;  // Left
        case 'Q':       bit = 8; break;  // L2 (Camera Left)
        case 'E':       bit = 9; break;  // R2 (Camera Right)
        case '1':       bit = 10; break; // L1
        case '3':       bit = 11; break; // R1
        case 'V':
        case 'R':       bit = 12; break; // Triangle (Look / Hover)
        case 'C':
        case 'G':       bit = 13; break; // Circle (Flame!)
        case 'Z':
        case VK_SPACE:  bit = 14; break; // Cross (Jump / Confirm!)
        case 'X':
        case 'F':       bit = 15; break; // Square (Charge!)
        default:        return;
    }
    if (down) kb_buttons_ &= static_cast<u16>(~(1u << bit));
    else      kb_buttons_ |= static_cast<u16>(1u << bit);
}

PadState Win32Window::read_pad_state() const {
    PadState st{};
    u16 kb = kb_buttons_;
    if (hwnd_ && GetForegroundWindow() == reinterpret_cast<HWND>(hwnd_)) {
        auto key_down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        auto press_kb = [&](int bit) { kb &= static_cast<u16>(~(1u << bit)); };
        if (key_down(VK_BACK) || key_down(VK_RSHIFT)) press_kb(0);  // Select
        if (key_down(VK_RETURN))                      press_kb(3);  // Start
        if (key_down(VK_UP) || key_down('W'))         press_kb(4);  // Up
        if (key_down(VK_RIGHT) || key_down('D'))      press_kb(5);  // Right
        if (key_down(VK_DOWN) || key_down('S'))       press_kb(6);  // Down
        if (key_down(VK_LEFT) || key_down('A'))       press_kb(7);  // Left
        if (key_down('Q'))                            press_kb(8);  // L2
        if (key_down('E'))                            press_kb(9);  // R2
        if (key_down('1'))                            press_kb(10); // L1
        if (key_down('3'))                            press_kb(11); // R1
        if (key_down('V') || key_down('R'))           press_kb(12); // Triangle
        if (key_down('C') || key_down('G'))           press_kb(13); // Circle (Flame)
        if (key_down('Z') || key_down(VK_SPACE))      press_kb(14); // Cross (Jump / Confirm)
        if (key_down('X') || key_down('F'))           press_kb(15); // Square (Charge)
    }
    st.buttons = kb;
    st.lx = 0x80; st.ly = 0x80;
    st.rx = 0x80; st.ry = 0x80;

    // Mirror keyboard D-Pad onto Left Analog Stick too so movement works in Analog mode!
    if ((kb & (1u << 7)) == 0) st.lx = 0x00; // Left
    if ((kb & (1u << 5)) == 0) st.lx = 0xFF; // Right
    if ((kb & (1u << 4)) == 0) st.ly = 0x00; // Up
    if ((kb & (1u << 6)) == 0) st.ly = 0xFF; // Down

    // Merge first connected Xbox / PC XInput controller (slots 0..3).
    if (auto xinput_get = get_xinput_fn()) {
        for (DWORD slot = 0; slot < 4; ++slot) {
            XINPUT_STATE xs{};
            if (xinput_get(slot, &xs) == ERROR_SUCCESS) {
                active_xinput_slot_ = static_cast<int>(slot);
                const WORD b = xs.Gamepad.wButtons;
                auto press = [&](int psx_bit) { st.buttons &= static_cast<u16>(~(1u << psx_bit)); };
                if (b & XINPUT_GAMEPAD_BACK)           press(0);  // Select
                if (b & XINPUT_GAMEPAD_LEFT_THUMB)     press(1);  // L3
                if (b & XINPUT_GAMEPAD_RIGHT_THUMB)    press(2);  // R3
                if (b & XINPUT_GAMEPAD_START)          press(3);  // Start
                if (b & XINPUT_GAMEPAD_DPAD_UP)        press(4);  // Up
                if (b & XINPUT_GAMEPAD_DPAD_RIGHT)     press(5);  // Right
                if (b & XINPUT_GAMEPAD_DPAD_DOWN)      press(6);  // Down
                if (b & XINPUT_GAMEPAD_DPAD_LEFT)      press(7);  // Left
                if (xs.Gamepad.bLeftTrigger > 64)      press(8);  // L2
                if (xs.Gamepad.bRightTrigger > 64)     press(9);  // R2
                if (b & XINPUT_GAMEPAD_LEFT_SHOULDER)  press(10); // L1
                if (b & XINPUT_GAMEPAD_RIGHT_SHOULDER) press(11); // R1
                if (b & XINPUT_GAMEPAD_Y)              press(12); // Triangle
                if (b & XINPUT_GAMEPAD_B)              press(13); // Circle (Flame)
                if (b & XINPUT_GAMEPAD_A)              press(14); // Cross (Jump)
                if (b & XINPUT_GAMEPAD_X)              press(15); // Square (Charge)

                const u8 lx = axis_to_psx(xs.Gamepad.sThumbLX, false);
                const u8 ly = axis_to_psx(xs.Gamepad.sThumbLY, true);
                const u8 rx = axis_to_psx(xs.Gamepad.sThumbRX, false);
                const u8 ry = axis_to_psx(xs.Gamepad.sThumbRY, true);
                if (lx != 0x80 || ly != 0x80) { st.lx = lx; st.ly = ly; }
                if (rx != 0x80 || ry != 0x80) { st.rx = rx; st.ry = ry; }
                break;
            }
        }
    }
    return st;
}

bool Win32Window::create(const std::string& title, int width, int height) {
    HINSTANCE hinst = GetModuleHandleA(nullptr);
    static bool class_registered = false;
    const char* kClassName = "Spyro3RecompWindowClass";

    if (!class_registered) {
        WNDCLASSA wc{};
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
        wc.lpfnWndProc = reinterpret_cast<WNDPROC>(&Win32Window::wnd_proc);
        wc.hInstance = hinst;
        wc.hIcon = static_cast<HICON>(LoadImageA(hinst, MAKEINTRESOURCEA(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_DEFAULTCOLOR));
        wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        wc.lpszClassName = kClassName;
        if (!RegisterClassA(&wc)) return false;
        class_registered = true;
    }

    RECT rc{0, 0, width, height};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

    HWND hwnd = CreateWindowExA(
        0, kClassName, title.c_str(),
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hinst, nullptr);
    if (!hwnd) return false;

    SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    hwnd_ = hwnd;
    hdc_ = GetDC(hwnd);
    open_ = true;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    RECT client{};
    GetClientRect(hwnd, &client);
    const int cw = std::max(1, static_cast<int>(client.right - client.left));
    const int ch = std::max(1, static_cast<int>(client.bottom - client.top));
    const auto t_d3d = std::chrono::steady_clock::now();
    const bool d3d_ok = d3d11_.init(hwnd, cw, ch);
    d3d11_init_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_d3d).count();
    if (d3d_ok) {
        std::printf("Direct3D 11 HD Renderer initialized (%dx%d, GPU: %s) | F1=HD/Classic, F2=16:9/4:3\n",
            cw, ch, d3d11_.adapter_name().c_str());
    } else {
        std::printf("[WARN] Direct3D 11 unavailable; using Win32 GDI software display.\n");
        hd_mode_ = false;
    }
    return true;
}

void Win32Window::show_error_box(const std::string& title, const std::string& text) {
    if (fullscreen_) toggle_fullscreen();
    HWND owner = (hwnd_ && IsWindow(reinterpret_cast<HWND>(hwnd_))) ? reinterpret_cast<HWND>(hwnd_) : nullptr;
    MessageBoxA(owner, text.c_str(), title.c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

void Win32Window::destroy() {
    set_rumble(0, 0);
    d3d11_.shutdown();
    if (fullscreen_) {
        ShowCursor(TRUE);
        fullscreen_ = false;
    }
    if (hwnd_) {
        HWND hwnd = reinterpret_cast<HWND>(hwnd_);
        if (hdc_) {
            ReleaseDC(hwnd, reinterpret_cast<HDC>(hdc_));
            hdc_ = nullptr;
        }
        DestroyWindow(hwnd);
        hwnd_ = nullptr;
    }
    open_ = false;
}

bool Win32Window::poll_events() {
    if (!open_) return false;
    MSG msg{};
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            open_ = false;
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return open_;
}

void Win32Window::present(Gpu& gpu, const std::filesystem::path* save_bmp_path) {
    if (!open_ || !hwnd_ || !hdc_) return;

    RECT client{};
    GetClientRect(reinterpret_cast<HWND>(hwnd_), &client);
    const int dst_w = client.right - client.left;
    const int dst_h = client.bottom - client.top;
    if (dst_w <= 0 || dst_h <= 0) return;

    if (d3d11_.is_ready()) {
        if (dst_w != d3d11_.width() || dst_h != d3d11_.height()) {
            d3d11_.resize(dst_w, dst_h);
        }
        d3d11_.set_edge_mask(edge_mask_frac_);
        d3d11_.render(gpu, hd_mode_, widescreen_16_9_ && !force_4_3_, show_full_vram_, save_bmp_path);
    } else {
        const u32 src_w = show_full_vram_ ? Gpu::kVramWidth : gpu.display_width();
        const u32 src_h = show_full_vram_ ? Gpu::kVramHeight : gpu.display_height();
        const u32 off_x = show_full_vram_ ? 0u : gpu.display_x();
        const u32 off_y = show_full_vram_ ? 0u : gpu.display_y();

        rgba_buf_.resize(static_cast<std::size_t>(src_w) * src_h);
        const u16* vram = gpu.vram();
        const Gpu::ShownArea shown = show_full_vram_ ? Gpu::ShownArea{0u, src_w, src_h} : gpu.shown_area(edge_mask_frac_);
        for (u32 y = 0; y < src_h; ++y) {
            const u32 py = (off_y + y) & 511u;
            for (u32 x = 0; x < src_w; ++x) {
                if (x < shown.x_begin || x >= shown.x_end || y >= shown.y_end) {
                    rgba_buf_[y * src_w + x] = 0;
                    continue;
                }
                const u32 px = (off_x + x) & 1023u;
                const u16 c = vram[py * Gpu::kVramWidth + px];
                const u32 r5 = c & 0x1Fu;
                const u32 g5 = (c >> 5) & 0x1Fu;
                const u32 b5 = (c >> 10) & 0x1Fu;
                const u32 r = (r5 << 3) | (r5 >> 2);
                const u32 g = (g5 << 3) | (g5 >> 2);
                const u32 b = (b5 << 3) | (b5 >> 2);
                rgba_buf_[y * src_w + x] = (r << 16) | (g << 8) | b;
            }
        }

        const double target_aspect = show_full_vram_ ? 2.0 : ((widescreen_16_9_ && !force_4_3_) ? (16.0 / 9.0) : (4.0 / 3.0));
        int view_w = dst_w, view_h = dst_h, view_x = 0, view_y = 0;
        if (static_cast<double>(dst_w) / static_cast<double>(dst_h) > target_aspect) {
            view_w = static_cast<int>(dst_h * target_aspect + 0.5);
            view_x = (dst_w - view_w) / 2;
        } else {
            view_h = static_cast<int>(dst_w / target_aspect + 0.5);
            view_y = (dst_h - view_h) / 2;
        }

        HDC hdc = reinterpret_cast<HDC>(hdc_);
        HBRUSH black = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        if (view_x > 0) {
            RECT left_bar{0, 0, view_x, dst_h};
            RECT right_bar{view_x + view_w, 0, dst_w, dst_h};
            FillRect(hdc, &left_bar, black);
            FillRect(hdc, &right_bar, black);
        }
        if (view_y > 0) {
            RECT top_bar{0, 0, dst_w, view_y};
            RECT bot_bar{0, view_y + view_h, dst_w, dst_h};
            FillRect(hdc, &top_bar, black);
            FillRect(hdc, &bot_bar, black);
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(src_w);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(src_h);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        SetStretchBltMode(hdc, COLORONCOLOR);
        StretchDIBits(
            hdc,
            view_x, view_y, view_w, view_h,
            0, 0, static_cast<int>(src_w), static_cast<int>(src_h),
            rgba_buf_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    }

    ++frame_counter_;
    if (banner_frames_ > 0) {
        --banner_frames_;
        if (banner_frames_ == 0) {
            status_banner_.clear();
        }
    }
    if ((frame_counter_ & 15u) == 0 || banner_frames_ == 119u) {
        char title[224];
        if (!status_banner_.empty()) {
            std::snprintf(title, sizeof(title),
                "Spyro 3 PS1 Recomp | %s", status_banner_.c_str());
        } else {
            const char* mode_str = show_full_vram_ ? "FULL VRAM" : (hd_mode() ? "D3D11 HD" : "PS1 SW");
            const char* asp_str = widescreen_16_9_ ? "16:9" : "4:3";
            std::snprintf(title, sizeof(title),
                "Spyro 3 PS1 Recomp | %s %dx%d (%s) | Draws: %llu | [F1=HD/SW, F2=16:9/4:3, F11=Full, F12=Snap]",
                mode_str, dst_w, dst_h, asp_str,
                static_cast<unsigned long long>(gpu.draw_calls()));
        }
        SetWindowTextA(reinterpret_cast<HWND>(hwnd_), title);
    }
}

bool Win32Window::consume_snapshot_request() {
    const bool req = snapshot_requested_;
    snapshot_requested_ = false;
    return req;
}

void Win32Window::set_status_banner(const std::string& msg, u32 frames) {
    status_banner_ = msg;
    banner_frames_ = frames;
    if (hwnd_) {
        std::string title = "Spyro 3 PS1 Recomp | " + status_banner_;
        SetWindowTextA(reinterpret_cast<HWND>(hwnd_), title.c_str());
    }
}

void Win32Window::set_rumble(u8 small_motor, u8 large_motor) {
    if (small_motor == last_rumble_small_ && large_motor == last_rumble_large_) return;
    last_rumble_small_ = small_motor;
    last_rumble_large_ = large_motor;
    if (auto xinput_set = get_xinput_set_fn()) {
        XINPUT_VIBRATION vib{};
        vib.wLeftMotorSpeed = static_cast<WORD>(static_cast<u32>(large_motor) * 257u);
        vib.wRightMotorSpeed = static_cast<WORD>(static_cast<u32>(small_motor) * 257u);
        xinput_set(static_cast<DWORD>(active_xinput_slot_), &vib);
    }
}

void Win32Window::toggle_fullscreen() {
    if (!hwnd_) return;
    HWND hwnd = reinterpret_cast<HWND>(hwnd_);
    const LONG style = GetWindowLongA(hwnd, GWL_STYLE);
    static_assert(sizeof(saved_placement_) >= sizeof(WINDOWPLACEMENT), "saved_placement_ too small");
    auto* wp = reinterpret_cast<WINDOWPLACEMENT*>(saved_placement_);

    if (!fullscreen_) {
        wp->length = sizeof(WINDOWPLACEMENT);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetWindowPlacement(hwnd, wp) &&
            GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongA(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(hwnd, HWND_TOP,
                mi.rcMonitor.left, mi.rcMonitor.top,
                mi.rcMonitor.right - mi.rcMonitor.left,
                mi.rcMonitor.bottom - mi.rcMonitor.top,
                SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            ShowCursor(FALSE);
            fullscreen_ = true;
        }
    } else {
        SetWindowLongA(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, wp);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        ShowCursor(TRUE);
        fullscreen_ = false;
    }
}

#else
bool Win32Window::create(const std::string&, int, int) { return false; }
void Win32Window::destroy() {}
bool Win32Window::poll_events() { return false; }
void Win32Window::show_error_box(const std::string&, const std::string&) {}
void Win32Window::present(Gpu&, const std::filesystem::path*) {}
PadState Win32Window::read_pad_state() const { return {}; }
void Win32Window::set_rumble(u8, u8) {}
void Win32Window::toggle_fullscreen() {}
bool Win32Window::consume_snapshot_request() { return false; }
void Win32Window::set_status_banner(const std::string&, u32) {}
#endif

} // namespace spyro3::runtime

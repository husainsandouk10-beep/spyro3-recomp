#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "common/disc_verify.hpp"

#include <windows.h>
#ifdef DrawText
#undef DrawText
#endif
#include <commdlg.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT WM_APP_LOG_UPDATE   = WM_APP + 1;
constexpr UINT WM_APP_STATE_UPDATE = WM_APP + 2;

constexpr float kWinWidth  = 880.0f;
constexpr float kWinHeight = 600.0f;

struct RectF {
    float l = 0, t = 0, r = 0, b = 0;
    bool contains(float x, float y) const { return x >= l && x <= r && y >= t && y <= b; }
    D2D1_RECT_F d2d() const { return D2D1::RectF(l, t, r, b); }
    D2D1_ROUNDED_RECT rounded(float rad) const { return D2D1::RoundedRect(d2d(), rad, rad); }
};

enum class ButtonId {
    None = 0,
    BrowseRom,
    RendererHD,
    RendererSW,
    Aspect169,
    Aspect43,
    DisplayWin,
    DisplayFull,
    OpenSaves,
    OpenLogs,
    ToggleControls,
    Rebuild,
    PrimaryPlay,
    CloseControls,
};

struct UiButton {
    ButtonId id = ButtonId::None;
    RectF rect{};
};

enum class RomStatus {
    Unset,
    Verifying,
    Verified,
    Invalid,
};

struct LauncherConfig {
    std::string rom_path;
    bool hd_mode = true;
    bool widescreen = true;
    bool fullscreen = false;
};

std::string trim_ws(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

fs::path detect_project_root() {
    wchar_t exe_buf[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, exe_buf, static_cast<DWORD>(std::size(exe_buf)));
    fs::path dir = fs::path(exe_buf).parent_path();
    // If launched from build/, step up to project root containing CMakeLists.txt.
    if (!fs::exists(dir / "CMakeLists.txt") && fs::exists(dir.parent_path() / "CMakeLists.txt")) {
        return dir.parent_path();
    }
    if (fs::exists(fs::current_path() / "CMakeLists.txt")) {
        return fs::current_path();
    }
    return dir;
}

LauncherConfig load_config(const fs::path& cfg_path) {
    LauncherConfig cfg;
    std::ifstream f(cfg_path);
    if (!f.is_open()) return cfg;
    std::string line;
    while (std::getline(f, line)) {
        line = trim_ws(line);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim_ws(line.substr(0, eq));
        const std::string v = trim_ws(line.substr(eq + 1));
        if (k == "rom_path") cfg.rom_path = v;
        else if (k == "hd_mode") cfg.hd_mode = (v != "0" && v != "false");
        else if (k == "widescreen") cfg.widescreen = (v != "0" && v != "false");
        else if (k == "fullscreen") cfg.fullscreen = (v == "1" || v == "true");
    }
    return cfg;
}

void save_config(const fs::path& cfg_path, const LauncherConfig& cfg) {
    std::ofstream f(cfg_path, std::ios::out | std::ios::trunc);
    if (!f.is_open()) return;
    f << "# Spyro 3 PS1 Static Recomp Configuration\n";
    f << "rom_path=" << cfg.rom_path << "\n";
    f << "hd_mode=" << (cfg.hd_mode ? 1 : 0) << "\n";
    f << "widescreen=" << (cfg.widescreen ? 1 : 0) << "\n";
    f << "fullscreen=" << (cfg.fullscreen ? 1 : 0) << "\n";
}

// Runs a child process hidden (no extra black console box) and streams stdout/stderr lines live.
int run_command_captured(const std::wstring& cmdline, const fs::path& workdir,
                         const std::function<void(const std::string&)>& on_line) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr, write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        return -1;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::wstring mutable_cmd = cmdline;
    const BOOL ok = CreateProcessW(
        nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, workdir.wstring().c_str(), &si, &pi);

    CloseHandle(write_pipe);
    if (!ok) {
        CloseHandle(read_pipe);
        return -1;
    }

    std::string pending;
    char chunk[1024];
    DWORD bytes_read = 0;
    while (ReadFile(read_pipe, chunk, sizeof(chunk) - 1, &bytes_read, nullptr) && bytes_read > 0) {
        chunk[bytes_read] = '\0';
        pending.append(chunk, bytes_read);
        std::size_t pos = 0;
        while ((pos = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, pos);
            pending.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && on_line) on_line(line);
        }
    }
    if (!pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        if (!pending.empty() && on_line) on_line(pending);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(read_pipe);
    return static_cast<int>(exit_code);
}

class SpyroLauncherApp {
public:
    bool create(HINSTANCE hinst, const std::string& initial_rom = {}) {
        hinst_ = hinst;
        root_ = detect_project_root();
        // The portable release ships only the pre-built game; Rebuild needs the source tree + build tools.
        has_source_tree_ = fs::exists(root_ / "build.ps1") && fs::exists(root_ / "CMakeLists.txt");
        cfg_path_ = root_ / "config.ini";
        cfg_ = load_config(cfg_path_);

        if (!initial_rom.empty() && fs::exists(initial_rom)) {
            cfg_.rom_path = initial_rom;
            save_config(cfg_path_, cfg_);
        }

        // Auto-detect ROM in rom/ if config.ini has none yet.
        if (cfg_.rom_path.empty() || !fs::exists(cfg_.rom_path)) {
            const fs::path rom_dir = root_ / "rom";
            if (fs::exists(rom_dir)) {
                for (const auto& entry : fs::directory_iterator(rom_dir)) {
                    if (!entry.is_regular_file()) continue;
                    std::string ext = entry.path().extension().string();
                    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (ext == ".bin" || ext == ".cue" || ext == ".iso") {
                        cfg_.rom_path = entry.path().string();
                        save_config(cfg_path_, cfg_);
                        break;
                    }
                }
            }
        }

        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.GetAddressOf()))) return false;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) return false;

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &SpyroLauncherApp::wnd_proc_static;
        wc.hInstance = hinst;
        wc.hIcon = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
        wc.hIconSm = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"Spyro3RecompLauncherClass";
        if (!RegisterClassExW(&wc)) return false;

        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT rc{0, 0, static_cast<LONG>(kWinWidth), static_cast<LONG>(kWinHeight)};
        AdjustWindowRect(&rc, style, FALSE);
        const int win_w = rc.right - rc.left;
        const int win_h = rc.bottom - rc.top;
        const int scr_w = GetSystemMetrics(SM_CXSCREEN);
        const int scr_h = GetSystemMetrics(SM_CYSCREEN);

        hwnd_ = CreateWindowExW(
            WS_EX_ACCEPTFILES,
            wc.lpszClassName,
            L"Spyro: Year of the Dragon — Static Recomp Launcher",
            style,
            (scr_w - win_w) / 2, (scr_h - win_h) / 2,
            win_w, win_h,
            nullptr, nullptr, hinst, this);
        if (!hwnd_) return false;

        // Enable Windows 10/11 dark title bar.
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));

        if (!create_resources()) return false;

        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);

        append_log("Spyro 3 PS1 Static Recompiler Launcher ready.");
        if (!cfg_.rom_path.empty() && fs::exists(cfg_.rom_path)) {
            start_verify_async(cfg_.rom_path);
        } else {
            append_log("Drop your Spyro 3 (USA v1.1) .bin or .cue anywhere on this window, or click Browse ROM.");
        }
        return true;
    }

    int run() {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (worker_.joinable()) worker_.join();
        return static_cast<int>(msg.wParam);
    }

private:
    bool create_resources() {
        if (rt_) return true;
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const D2D1_SIZE_U sz = D2D1::SizeU(
            static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
            static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
        if (FAILED(d2d_factory_->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(),
                D2D1::HwndRenderTargetProperties(hwnd_, sz),
                &rt_))) {
            return false;
        }
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);

        auto make_fmt = [&](const wchar_t* font, float size, DWRITE_FONT_WEIGHT weight,
                            DWRITE_TEXT_ALIGNMENT align, ComPtr<IDWriteTextFormat>& out) {
            dwrite_->CreateTextFormat(font, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &out);
            if (out) {
                out->SetTextAlignment(align);
                out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        };

        make_fmt(L"Segoe UI", 26.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, fmt_title_);
        make_fmt(L"Segoe UI", 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, fmt_sub_);
        make_fmt(L"Segoe UI", 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, fmt_label_);
        make_fmt(L"Segoe UI", 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, fmt_btn_);
        make_fmt(L"Segoe UI", 16.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, fmt_primary_);
        make_fmt(L"Segoe UI", 11.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, fmt_pill_);
        make_fmt(L"Consolas", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, fmt_mono_);
        if (fmt_mono_) fmt_mono_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

        rt_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &brush_);
        return true;
    }

    void discard_resources() {
        brush_.Reset();
        rt_.Reset();
    }

    fs::path find_game_exe() const {
        if (fs::exists(root_ / "spyro3_game.exe")) return root_ / "spyro3_game.exe";
        if (fs::exists(root_ / "build" / "spyro3_game.exe")) return root_ / "build" / "spyro3_game.exe";
        return {};
    }

    fs::path find_recomp_exe() const {
        if (fs::exists(root_ / "spyro3_recomp.exe")) return root_ / "spyro3_recomp.exe";
        if (fs::exists(root_ / "build" / "spyro3_recomp.exe")) return root_ / "build" / "spyro3_recomp.exe";
        return {};
    }

    bool is_game_built() const {
        return !find_game_exe().empty();
    }

    void append_log(const std::string& line) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            log_lines_.push_back(line);
            if (log_lines_.size() > 80) {
                log_lines_.erase(log_lines_.begin());
            }
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_LOG_UPDATE, 0, 0);
    }

    void set_status(const std::string& stage, float progress) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stage_text_ = stage;
            progress_ = progress;
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_STATE_UPDATE, 0, 0);
    }

    void set_rom_path(const std::string& path) {
        if (busy_.load()) return;
        cfg_.rom_path = path;
        save_config(cfg_path_, cfg_);
        start_verify_async(path);
    }

    void start_verify_async(const std::string& path) {
        if (busy_.load()) return;
        if (worker_.joinable()) worker_.join();

        {
            std::lock_guard<std::mutex> lk(mu_);
            rom_status_ = RomStatus::Verifying;
            rom_msg_ = "Checking disc image...";
        }
        InvalidateRect(hwnd_, nullptr, FALSE);

        busy_.store(true);
        worker_ = std::thread([this, path]() {
            // SHA-256 check of SCUS_944.67 + WAD.WAD/SPEECH.STR presence, done in-process.
            const spyro3::DiscVerifyResult vr = spyro3::verify_spyro3_disc(fs::path(utf8_to_wide(path)));
            for (const auto& line : vr.lines) append_log(line);
            const std::string first_err = (!vr.ok() && !vr.lines.empty()) ? vr.lines.front() : std::string();
            const int rc = vr.code;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (rc == 0) {
                    rom_status_ = RomStatus::Verified;
                    rom_msg_ = "Verified: Spyro: Year of the Dragon (USA v1.1 / SCUS_944.67)";
                } else {
                    rom_status_ = RomStatus::Invalid;
                    rom_msg_ = first_err.empty() ? "Invalid ROM (requires Spyro 3 USA v1.1 .bin/.cue)" : first_err;
                }
            }
            busy_.store(false);
            if (hwnd_) PostMessageW(hwnd_, WM_APP_STATE_UPDATE, 0, 0);
        });
    }

    void start_build_and_play(bool force_rebuild) {
        if (busy_.load()) return;
        if (cfg_.rom_path.empty() || !fs::exists(cfg_.rom_path)) {
            open_rom_browser();
            if (cfg_.rom_path.empty() || !fs::exists(cfg_.rom_path)) return;
        }
        if (worker_.joinable()) worker_.join();

        save_config(cfg_path_, cfg_);
        busy_.store(true);
        SetTimer(hwnd_, 1, 50, nullptr); // Smooth progress shimmer while building

        const std::string rom = cfg_.rom_path;
        worker_ = std::thread([this, rom, force_rebuild]() {
            auto fail = [&](const std::string& msg) {
                append_log("[ERROR] " + msg);
                set_status(msg, 0.0f);
                busy_.store(false);
                if (hwnd_) PostMessageW(hwnd_, WM_APP_STATE_UPDATE, 0, 0);
            };

            fs::path recomp_exe         = find_recomp_exe();
            fs::path game_exe           = find_game_exe();
            const fs::path gen_manifest = root_ / "generated" / "scus_94467_manifest.cmake";
            const fs::path build_ps1    = root_ / "build.ps1";
            const bool has_source_tree  = fs::exists(build_ps1) && fs::exists(root_ / "CMakeLists.txt");

            if (force_rebuild && !has_source_tree) {
                fail("Rebuild is only available in a source checkout; this portable release is already pre-built!");
                return;
            }

            const bool need_recomp = (force_rebuild || recomp_exe.empty()) && has_source_tree;
            const bool need_gen    = (force_rebuild || (game_exe.empty() && !fs::exists(gen_manifest))) && has_source_tree;
            const bool need_game   = (force_rebuild || game_exe.empty()) && has_source_tree;

            // Step 1: Build spyro3_recomp.exe if needed (source builds only)
            if (need_recomp) {
                set_status("Step 1/4: Building static recompiler tool...", 0.15f);
                append_log("--- [1/4] Building spyro3_recomp.exe ---");
                const std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" +
                                         build_ps1.wstring() + L"\"";
                const int rc = run_command_captured(cmd, root_, [&](const std::string& l) { append_log(l); });
                recomp_exe = find_recomp_exe();
                if (rc != 0 || recomp_exe.empty()) {
                    fail("Failed to build recompiler (is Visual Studio 2022 C++ Build Tools installed?).");
                    return;
                }
            }

            // Step 2: Verify ROM (in-process SHA-256 check of SCUS_944.67)
            if (need_gen || rom_status_ != RomStatus::Verified) {
                set_status("Verifying Spyro 3 disc image (SHA-256)...", 0.30f);
                append_log("--- Verifying ROM ---");
                const spyro3::DiscVerifyResult vr = spyro3::verify_spyro3_disc(fs::path(utf8_to_wide(rom)));
                for (const auto& l : vr.lines) append_log(l);
                if (!vr.ok()) {
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        rom_status_ = RomStatus::Invalid;
                        rom_msg_ = "ROM verification failed (need Spyro 3 USA v1.1)";
                    }
                    fail("ROM verification failed. Please select Spyro 3 (USA v1.1 / Rev 1).");
                    return;
                }
                std::lock_guard<std::mutex> lk(mu_);
                rom_status_ = RomStatus::Verified;
                rom_msg_ = "Verified: Spyro: Year of the Dragon (USA v1.1 / SCUS_944.67)";
            }

            // Step 3: Recompile SCUS_944.67 -> generated/ if building from source
            if (need_gen) {
                set_status("Step 3/4: Recompiling PS1 MIPS code to C++20...", 0.52f);
                append_log("--- [3/4] Statically recompiling SCUS_944.67 ---");
                const std::wstring cmd = L"\"" + recomp_exe.wstring() + L"\" recompile \"" +
                                         utf8_to_wide(rom) + L"\" \"" + (root_ / "generated").wstring() + L"\"";
                const int rc = run_command_captured(cmd, root_, [&](const std::string& l) { append_log(l); });
                if (rc != 0 || !fs::exists(gen_manifest)) {
                    fail("Static recompilation failed. Check log output above.");
                    return;
                }
            }

            // Step 4: Compile spyro3_game.exe if building from source
            if (need_game) {
                set_status("Step 4/4: Compiling native Windows HD game (~20-30s)...", 0.78f);
                append_log("--- [4/4] Compiling spyro3_game.exe ---");
                const std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" +
                                         build_ps1.wstring() + L"\" -BuildGame";
                const int rc = run_command_captured(cmd, root_, [&](const std::string& l) { append_log(l); });
                game_exe = find_game_exe();
                if (rc != 0 || game_exe.empty()) {
                    fail("Native compilation failed. Check log output above.");
                    return;
                }
                append_log("Build complete! Native Spyro 3 HD executable is ready.");
            }

            if (game_exe.empty()) {
                fail("spyro3_game.exe not found in the application folder.");
                return;
            }

            // Step 5: Launch Spyro 3!
            set_status("Running Spyro: Year of the Dragon...", 1.0f);
            append_log("Launching Spyro 3 HD...");
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            std::wstring launch_cmd = L"\"" + game_exe.wstring() + L"\" \"" + utf8_to_wide(rom) + L"\" --window";
            if (CreateProcessW(nullptr, launch_cmd.data(), nullptr, nullptr, FALSE,
                               CREATE_NO_WINDOW, nullptr, root_.wstring().c_str(), &si, &pi)) {
                WaitForSingleObject(pi.hProcess, INFINITE);
                DWORD game_rc = 0;
                GetExitCodeProcess(pi.hProcess, &game_rc);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
                // Reload config.ini in case user toggled F1/F2/F11 in-game!
                cfg_ = load_config(cfg_path_);
                if (game_rc == 0) {
                    append_log("Spyro 3 closed normally.");
                    set_status("Ready to play!", 1.0f);
                } else {
                    const char* why = (game_rc == 1) ? "could not load the disc image"
                                    : (game_rc == 2) ? "stopped because of an internal error"
                                    : (game_rc == 3) ? "crashed" : "exited with an error";
                    append_log("[ERROR] Spyro 3 " + std::string(why) + " (exit code " + std::to_string(game_rc) + ").");
                    if (game_rc == 2 || game_rc == 3) {
                        append_log("See the [FATAL] line in logs/latest_session.log and logs/crash_screen.bmp (Open Logs).");
                    }
                    set_status("Spyro 3 " + std::string(why) + " (exit code " + std::to_string(game_rc) + ") - see Open Logs", 0.0f);
                }
            } else {
                fail("Could not launch spyro3_game.exe.");
                return;
            }

            busy_.store(false);
            if (hwnd_) PostMessageW(hwnd_, WM_APP_STATE_UPDATE, 0, 0);
        });
    }

    void open_rom_browser() {
        wchar_t buf[MAX_PATH * 2]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrFilter = L"Spyro 3 PS1 Disc Image (*.bin;*.cue;*.iso)\0*.bin;*.cue;*.iso\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
        ofn.lpstrTitle = L"Select Spyro: Year of the Dragon (USA v1.1) .bin or .cue";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        const fs::path rom_dir = root_ / "rom";
        std::wstring init_dir = fs::exists(rom_dir) ? rom_dir.wstring() : L"";
        if (!init_dir.empty()) ofn.lpstrInitialDir = init_dir.c_str();
        if (GetOpenFileNameW(&ofn)) {
            set_rom_path(wide_to_utf8(buf));
        }
    }

    void open_folder(const fs::path& dir) {
        std::error_code ec;
        fs::create_directories(dir, ec);
        ShellExecuteW(hwnd_, L"open", dir.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void build_layout() {
        buttons_.clear();
        if (show_controls_) {
            buttons_.push_back({ButtonId::CloseControls, {670.0f, 110.0f, 770.0f, 144.0f}});
            return;
        }
        buttons_.push_back({ButtonId::BrowseRom,      {692.0f, 128.0f, 824.0f, 164.0f}});

        // Settings toggles (left/right segmented buttons)
        buttons_.push_back({ButtonId::RendererHD,     {160.0f, 232.0f, 294.0f, 264.0f}});
        buttons_.push_back({ButtonId::RendererSW,     {298.0f, 232.0f, 412.0f, 264.0f}});

        buttons_.push_back({ButtonId::Aspect169,      {558.0f, 232.0f, 694.0f, 264.0f}});
        buttons_.push_back({ButtonId::Aspect43,       {698.0f, 232.0f, 824.0f, 264.0f}});

        buttons_.push_back({ButtonId::DisplayWin,     {160.0f, 276.0f, 294.0f, 308.0f}});
        buttons_.push_back({ButtonId::DisplayFull,    {298.0f, 276.0f, 412.0f, 308.0f}});

        buttons_.push_back({ButtonId::OpenSaves,      {558.0f, 276.0f, 688.0f, 308.0f}});
        buttons_.push_back({ButtonId::OpenLogs,       {698.0f, 276.0f, 824.0f, 308.0f}});

        // Bottom bar buttons
        buttons_.push_back({ButtonId::ToggleControls, { 36.0f, 522.0f, 156.0f, 566.0f}});
        if (has_source_tree_) {
            buttons_.push_back({ButtonId::Rebuild,    {168.0f, 522.0f, 288.0f, 566.0f}});
        }
        buttons_.push_back({ButtonId::PrimaryPlay,    {564.0f, 520.0f, 844.0f, 568.0f}});
    }

    ButtonId hit_test(float x, float y) const {
        for (const auto& b : buttons_) {
            if (b.rect.contains(x, y)) return b.id;
        }
        return ButtonId::None;
    }

    void on_click(ButtonId id) {
        if (id == ButtonId::CloseControls) {
            show_controls_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (id == ButtonId::ToggleControls) {
            show_controls_ = !show_controls_;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (id == ButtonId::OpenSaves) { open_folder(root_ / "saves"); return; }
        if (id == ButtonId::OpenLogs)  { open_folder(root_ / "logs"); return; }

        if (id == ButtonId::RendererHD)  { cfg_.hd_mode = true; save_config(cfg_path_, cfg_); InvalidateRect(hwnd_, nullptr, FALSE); return; }
        if (id == ButtonId::RendererSW)  { cfg_.hd_mode = false; save_config(cfg_path_, cfg_); InvalidateRect(hwnd_, nullptr, FALSE); return; }
        if (id == ButtonId::Aspect169)   { cfg_.widescreen = true; save_config(cfg_path_, cfg_); InvalidateRect(hwnd_, nullptr, FALSE); return; }
        if (id == ButtonId::Aspect43)    { cfg_.widescreen = false; save_config(cfg_path_, cfg_); InvalidateRect(hwnd_, nullptr, FALSE); return; }
        if (id == ButtonId::DisplayWin)  { cfg_.fullscreen = false; save_config(cfg_path_, cfg_); InvalidateRect(hwnd_, nullptr, FALSE); return; }
        if (id == ButtonId::DisplayFull) { cfg_.fullscreen = true; save_config(cfg_path_, cfg_); InvalidateRect(hwnd_, nullptr, FALSE); return; }

        if (busy_.load()) return;

        if (id == ButtonId::BrowseRom)   { open_rom_browser(); return; }
        if (id == ButtonId::Rebuild)     { start_build_and_play(true); return; }
        if (id == ButtonId::PrimaryPlay) { start_build_and_play(false); return; }
    }

    void draw_text(const std::wstring& text, const RectF& r, IDWriteTextFormat* fmt, D2D1_COLOR_F col) {
        brush_->SetColor(col);
        rt_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, r.d2d(), brush_.Get());
    }

    void draw_seg_button(const RectF& r, const wchar_t* label, bool active, bool hovered) {
        D2D1_COLOR_F fill = active
            ? D2D1::ColorF(0x6D4AFF, 1.0f)
            : (hovered ? D2D1::ColorF(0x2B2848, 1.0f) : D2D1::ColorF(0x1E1C36, 1.0f));
        D2D1_COLOR_F border = active
            ? D2D1::ColorF(0x9D84FF, 1.0f)
            : D2D1::ColorF(0x363258, 1.0f);
        brush_->SetColor(fill);
        rt_->FillRoundedRectangle(r.rounded(7.0f), brush_.Get());
        brush_->SetColor(border);
        rt_->DrawRoundedRectangle(r.rounded(7.0f), brush_.Get(), 1.0f);
        draw_text(label, r, fmt_btn_.Get(), active ? D2D1::ColorF(1, 1, 1) : D2D1::ColorF(0xB8B5D1));
    }

    void render() {
        if (!create_resources()) return;
        build_layout();

        rt_->BeginDraw();

        // 1. Background vertical twilight gradient
        {
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, D2D1::ColorF(0x0E1024, 1.0f)},
                {1.0f, D2D1::ColorF(0x181332, 1.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> gsc;
            ComPtr<ID2D1LinearGradientBrush> grad;
            rt_->CreateGradientStopCollection(stops, 2, &gsc);
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, kWinHeight)),
                gsc.Get(), &grad);
            rt_->FillRectangle(D2D1::RectF(0, 0, kWinWidth, kWinHeight), grad.Get());
        }

        // 2. Hero Header Banner with Spyro Purple -> Gold accent glow
        {
            const RectF hdr{0, 0, kWinWidth, 94.0f};
            D2D1_GRADIENT_STOP stops[3] = {
                {0.0f, D2D1::ColorF(0x281B5A, 1.0f)},
                {0.65f, D2D1::ColorF(0x1C1740, 1.0f)},
                {1.0f, D2D1::ColorF(0x13112B, 1.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> gsc;
            ComPtr<ID2D1LinearGradientBrush> grad;
            rt_->CreateGradientStopCollection(stops, 3, &gsc);
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(kWinWidth, 94.0f)),
                gsc.Get(), &grad);
            rt_->FillRectangle(hdr.d2d(), grad.Get());

            // Gold accent bottom hairline
            brush_->SetColor(D2D1::ColorF(0xF5B82E, 0.7f));
            rt_->FillRectangle(D2D1::RectF(0, 92.0f, kWinWidth, 94.0f), brush_.Get());

            // Stylized Spyro Gem Emblem
            D2D1_POINT_2F gem_pts[4] = {{56, 20}, {76, 46}, {56, 72}, {36, 46}};
            ComPtr<ID2D1PathGeometry> gem;
            if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&gem))) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(gem->Open(&sink))) {
                    sink->BeginFigure(gem_pts[0], D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLines(gem_pts + 1, 3);
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                }
                brush_->SetColor(D2D1::ColorF(0x905EFF, 1.0f));
                rt_->FillGeometry(gem.Get(), brush_.Get());
                brush_->SetColor(D2D1::ColorF(0xF8C94C, 1.0f));
                rt_->DrawGeometry(gem.Get(), brush_.Get(), 2.0f);
            }

            draw_text(L"SPYRO: YEAR OF THE DRAGON", {96, 16, 640, 52}, fmt_title_.Get(), D2D1::ColorF(0xFFFFFF));
            draw_text(L"PS1 STATIC RECOMPILER  •  NATIVE DIRECT3D 11 HD  •  16:9 WIDESCREEN",
                      {96, 52, 660, 78}, fmt_sub_.Get(), D2D1::ColorF(0xF5B82E));

            // Status Pill (top right)
            const bool built = is_game_built();
            const bool is_busy = busy_.load();
            D2D1_COLOR_F pill_col = is_busy
                ? D2D1::ColorF(0x6D4AFF, 1.0f)
                : (built ? D2D1::ColorF(0x1E8E5A, 1.0f) : D2D1::ColorF(0xC28217, 1.0f));
            const wchar_t* pill_txt = is_busy ? L"WORKING..." : (built ? L"READY TO PLAY" : L"SETUP REQUIRED");
            const RectF pill{704, 30, 844, 60};
            brush_->SetColor(pill_col);
            rt_->FillRoundedRectangle(pill.rounded(15.0f), brush_.Get());
            draw_text(pill_txt, pill, fmt_pill_.Get(), D2D1::ColorF(1, 1, 1));
        }

        // Snapshot shared state under lock
        RomStatus rstat;
        std::string rmsg, stage;
        float prog = 0.0f;
        std::vector<std::string> logs;
        {
            std::lock_guard<std::mutex> lk(mu_);
            rstat = rom_status_;
            rmsg = rom_msg_;
            stage = stage_text_;
            prog = progress_;
            logs = log_lines_;
        }

        // 3. ROM Selection Card
        {
            const RectF card{36, 112, 844, 198};
            brush_->SetColor(D2D1::ColorF(0x181730, 1.0f));
            rt_->FillRoundedRectangle(card.rounded(10.0f), brush_.Get());
            brush_->SetColor(drag_hover_ ? D2D1::ColorF(0xF5B82E, 1.0f) : D2D1::ColorF(0x322E58, 1.0f));
            rt_->DrawRoundedRectangle(card.rounded(10.0f), brush_.Get(), drag_hover_ ? 2.0f : 1.0f);

            draw_text(L"PS1 DISC IMAGE  (Drag & drop .bin / .cue anywhere)",
                      {54, 120, 670, 140}, fmt_sub_.Get(), D2D1::ColorF(0xA6A2CC));

            std::wstring rom_disp = cfg_.rom_path.empty()
                ? L"No ROM selected — click Browse ROM or drop Spyro 3 (USA v1.1) here"
                : utf8_to_wide(cfg_.rom_path);
            draw_text(rom_disp, {54, 142, 674, 166}, fmt_label_.Get(), D2D1::ColorF(0xFFFFFF));

            D2D1_COLOR_F st_col = D2D1::ColorF(0x9E9AB8);
            if (rstat == RomStatus::Verified) st_col = D2D1::ColorF(0x4EE092);
            else if (rstat == RomStatus::Invalid) st_col = D2D1::ColorF(0xFF6B6B);
            else if (rstat == RomStatus::Verifying) st_col = D2D1::ColorF(0xF5B82E);
            draw_text(utf8_to_wide(rmsg), {54, 168, 824, 190}, fmt_sub_.Get(), st_col);

            // Browse button
            const RectF br{692, 128, 824, 164};
            const bool hov = (hovered_ == ButtonId::BrowseRom);
            brush_->SetColor(hov ? D2D1::ColorF(0x3E3870, 1.0f) : D2D1::ColorF(0x2B2752, 1.0f));
            rt_->FillRoundedRectangle(br.rounded(7.0f), brush_.Get());
            brush_->SetColor(D2D1::ColorF(0x5B529E, 1.0f));
            rt_->DrawRoundedRectangle(br.rounded(7.0f), brush_.Get(), 1.0f);
            draw_text(L"Browse ROM...", br, fmt_btn_.Get(), D2D1::ColorF(1, 1, 1));
        }

        // 4. Graphics & Utility Settings Card
        {
            const RectF card{36, 214, 844, 326};
            brush_->SetColor(D2D1::ColorF(0x181730, 1.0f));
            rt_->FillRoundedRectangle(card.rounded(10.0f), brush_.Get());
            brush_->SetColor(D2D1::ColorF(0x322E58, 1.0f));
            rt_->DrawRoundedRectangle(card.rounded(10.0f), brush_.Get(), 1.0f);

            draw_text(L"Renderer",     {54, 232, 152, 264}, fmt_label_.Get(), D2D1::ColorF(0xC9C6E3));
            draw_seg_button({160, 232, 294, 264}, L"Direct3D 11 HD", cfg_.hd_mode, hovered_ == ButtonId::RendererHD);
            draw_seg_button({298, 232, 412, 264}, L"Classic PS1",    !cfg_.hd_mode, hovered_ == ButtonId::RendererSW);

            draw_text(L"Aspect Ratio", {442, 232, 550, 264}, fmt_label_.Get(), D2D1::ColorF(0xC9C6E3));
            draw_seg_button({558, 232, 694, 264}, L"16:9 Widescreen", cfg_.widescreen, hovered_ == ButtonId::Aspect169);
            draw_seg_button({698, 232, 824, 264}, L"4:3 Classic",     !cfg_.widescreen, hovered_ == ButtonId::Aspect43);

            draw_text(L"Window Mode",  {54, 276, 152, 308}, fmt_label_.Get(), D2D1::ColorF(0xC9C6E3));
            draw_seg_button({160, 276, 294, 308}, L"Windowed",   !cfg_.fullscreen, hovered_ == ButtonId::DisplayWin);
            draw_seg_button({298, 276, 412, 308}, L"Fullscreen", cfg_.fullscreen, hovered_ == ButtonId::DisplayFull);

            draw_text(L"Game Folders", {442, 276, 550, 308}, fmt_label_.Get(), D2D1::ColorF(0xC9C6E3));
            draw_seg_button({558, 276, 688, 308}, L"Open Saves", false, hovered_ == ButtonId::OpenSaves);
            draw_seg_button({698, 276, 824, 308}, L"Open Logs",  false, hovered_ == ButtonId::OpenLogs);
        }

        // 5. Build Progress & Activity Log Panel
        {
            const RectF card{36, 342, 844, 504};
            brush_->SetColor(D2D1::ColorF(0x111022, 1.0f));
            rt_->FillRoundedRectangle(card.rounded(10.0f), brush_.Get());
            brush_->SetColor(D2D1::ColorF(0x2D2A4D, 1.0f));
            rt_->DrawRoundedRectangle(card.rounded(10.0f), brush_.Get(), 1.0f);

            const std::wstring stage_w = stage.empty()
                ? (is_game_built() ? L"Native HD build ready — click Play Spyro 3!" : L"Drop a Spyro 3 (v1.1) ROM and click Build & Play to compile automatically.")
                : utf8_to_wide(stage);
            draw_text(stage_w, {54, 350, 826, 372}, fmt_sub_.Get(), D2D1::ColorF(0xD8D5F0));

            // Progress bar track
            const RectF track{54, 376, 826, 386};
            brush_->SetColor(D2D1::ColorF(0x232040, 1.0f));
            rt_->FillRoundedRectangle(track.rounded(5.0f), brush_.Get());

            const float fill_frac = busy_.load() ? std::clamp(prog, 0.08f, 1.0f) : (is_game_built() ? 1.0f : 0.0f);
            if (fill_frac > 0.0f) {
                const float fw = (track.r - track.l) * fill_frac;
                const RectF fill_r{track.l, track.t, track.l + fw, track.b};
                D2D1_COLOR_F bar_col = busy_.load()
                    ? D2D1::ColorF(0xF5B82E, 1.0f)
                    : D2D1::ColorF(0x44CF86, 1.0f);
                brush_->SetColor(bar_col);
                rt_->FillRoundedRectangle(fill_r.rounded(5.0f), brush_.Get());
            }

            // Recent log lines (last 6 lines)
            const std::size_t max_show = 6;
            const std::size_t start_idx = (logs.size() > max_show) ? (logs.size() - max_show) : 0;
            float ly = 396.0f;
            for (std::size_t i = start_idx; i < logs.size(); ++i) {
                draw_text(utf8_to_wide(logs[i]), {54, ly, 828, ly + 17.0f}, fmt_mono_.Get(), D2D1::ColorF(0x9A97B8));
                ly += 17.0f;
            }
        }

        // 6. Bottom Action Bar
        {
            const bool is_busy = busy_.load();
            const bool built = is_game_built();

            // Controls button
            draw_seg_button({36, 522, 156, 566}, L"Controls", false, hovered_ == ButtonId::ToggleControls);
            // Rebuild button (source checkouts only; hidden in the portable release)
            if (has_source_tree_) {
                draw_seg_button({168, 522, 288, 566}, L"Rebuild", false, !is_busy && hovered_ == ButtonId::Rebuild);
            }

            // Primary Play / Build & Play button
            const RectF pb{564, 520, 844, 568};
            const bool phov = (!is_busy && hovered_ == ButtonId::PrimaryPlay);
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, is_busy ? D2D1::ColorF(0x474268, 1.0f) : (phov ? D2D1::ColorF(0x8D6BFF, 1.0f) : D2D1::ColorF(0x744EFF, 1.0f))},
                {1.0f, is_busy ? D2D1::ColorF(0x373352, 1.0f) : (phov ? D2D1::ColorF(0xFFCA48, 1.0f) : D2D1::ColorF(0xE8A824, 1.0f))},
            };
            ComPtr<ID2D1GradientStopCollection> gsc;
            ComPtr<ID2D1LinearGradientBrush> grad;
            rt_->CreateGradientStopCollection(stops, 2, &gsc);
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(pb.l, pb.t), D2D1::Point2F(pb.r, pb.b)),
                gsc.Get(), &grad);
            rt_->FillRoundedRectangle(pb.rounded(10.0f), grad.Get());

            const wchar_t* label = is_busy ? L"WORKING..." : (built ? L"PLAY SPYRO 3" : L"BUILD & PLAY");
            draw_text(label, pb, fmt_primary_.Get(), D2D1::ColorF(1, 1, 1));
        }

        // 7. Optional Controls Modal Overlay
        if (show_controls_) {
            brush_->SetColor(D2D1::ColorF(0x050610, 0.82f));
            rt_->FillRectangle(D2D1::RectF(0, 0, kWinWidth, kWinHeight), brush_.Get());

            const RectF modal{90, 96, 790, 504};
            brush_->SetColor(D2D1::ColorF(0x181730, 1.0f));
            rt_->FillRoundedRectangle(modal.rounded(12.0f), brush_.Get());
            brush_->SetColor(D2D1::ColorF(0xF5B82E, 0.85f));
            rt_->DrawRoundedRectangle(modal.rounded(12.0f), brush_.Get(), 1.5f);

            draw_text(L"CONTROLS & SHORTCUTS", {116, 110, 620, 144}, fmt_title_.Get(), D2D1::ColorF(0xFFFFFF));
            draw_seg_button({670, 110, 770, 144}, L"Close", true, hovered_ == ButtonId::CloseControls);

            const wchar_t* rows[][3] = {
                {L"Move",                 L"WASD / Arrow Keys",     L"Left Stick / D-Pad"},
                {L"Jump / Confirm",       L"Space or Z",            L"A (Cross)"},
                {L"Charge",               L"X or F",                L"X (Square)"},
                {L"Flame",                L"C or G",                L"B (Circle)"},
                {L"Look / Hover",         L"V or R",                L"Y (Triangle)"},
                {L"Camera Left / Right",  L"Q / E   (or 1 / 3)",    L"LT / RT  (or LB / RB)"},
                {L"Start / Atlas",        L"Enter / Backspace",     L"Start / Back"},
                {L"HD / Classic Mode",    L"F1",                    L"Live toggle in-game"},
                {L"16:9 / 4:3 Aspect",    L"F2",                    L"Live toggle in-game"},
                {L"Fullscreen / Snap",    L"Alt+Enter (F11) / F12", L"Saves HD BMP to logs/"},
            };

            draw_text(L"ACTION",     {118, 162, 320, 186}, fmt_sub_.Get(), D2D1::ColorF(0xF5B82E));
            draw_text(L"KEYBOARD",   {328, 162, 540, 186}, fmt_sub_.Get(), D2D1::ColorF(0xF5B82E));
            draw_text(L"CONTROLLER", {548, 162, 768, 186}, fmt_sub_.Get(), D2D1::ColorF(0xF5B82E));

            float ry = 192.0f;
            for (const auto& row : rows) {
                brush_->SetColor(D2D1::ColorF(0x232142, 0.7f));
                rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(112, ry, 768, ry + 26.0f), 4, 4), brush_.Get());
                draw_text(row[0], {118, ry, 320, ry + 26.0f}, fmt_label_.Get(), D2D1::ColorF(0xFFFFFF));
                draw_text(row[1], {328, ry, 540, ry + 26.0f}, fmt_sub_.Get(),   D2D1::ColorF(0xCFCBF0));
                draw_text(row[2], {548, ry, 764, ry + 26.0f}, fmt_sub_.Get(),   D2D1::ColorF(0x9FA0C8));
                ry += 29.0f;
            }
        }

        if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
            discard_resources();
        }
    }

    static LRESULT CALLBACK wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        SpyroLauncherApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            self = reinterpret_cast<SpyroLauncherApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<SpyroLauncherApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        return self ? self->wnd_proc(hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                render();
                EndPaint(hwnd, &ps);
                return 0;
            }
            case WM_ERASEBKGND:
                return 1;
            case WM_SETCURSOR: {
                if (LOWORD(lp) == HTCLIENT) {
                    SetCursor(LoadCursorW(nullptr, hovered_ != ButtonId::None ? IDC_HAND : IDC_ARROW));
                    return TRUE;
                }
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
            case WM_MOUSEMOVE: {
                const float x = static_cast<float>(static_cast<short>(LOWORD(lp)));
                const float y = static_cast<float>(static_cast<short>(HIWORD(lp)));
                const ButtonId h = hit_test(x, y);
                if (h != hovered_) {
                    hovered_ = h;
                    SetCursor(LoadCursorW(nullptr, h != ButtonId::None ? IDC_HAND : IDC_ARROW));
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_LBUTTONUP: {
                const float x = static_cast<float>(static_cast<short>(LOWORD(lp)));
                const float y = static_cast<float>(static_cast<short>(HIWORD(lp)));
                const ButtonId id = hit_test(x, y);
                if (id != ButtonId::None) on_click(id);
                return 0;
            }
            case WM_DROPFILES: {
                HDROP drop = reinterpret_cast<HDROP>(wp);
                wchar_t path[MAX_PATH * 2]{};
                if (DragQueryFileW(drop, 0, path, static_cast<DWORD>(std::size(path))) > 0) {
                    set_rom_path(wide_to_utf8(path));
                }
                DragFinish(drop);
                return 0;
            }
            case WM_TIMER:
                if (!busy_.load()) KillTimer(hwnd, 1);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_APP_LOG_UPDATE:
            case WM_APP_STATE_UPDATE:
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case WM_CLOSE:
                if (busy_.load()) {
                    MessageBoxW(hwnd, L"Please wait for the current build or game session to finish before closing.",
                                L"Spyro 3 Launcher", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                discard_resources();
                PostQuitMessage(0);
                return 0;
            default:
                return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    fs::path root_;
    fs::path cfg_path_;
    LauncherConfig cfg_;

    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1HwndRenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<IDWriteTextFormat> fmt_title_;
    ComPtr<IDWriteTextFormat> fmt_sub_;
    ComPtr<IDWriteTextFormat> fmt_label_;
    ComPtr<IDWriteTextFormat> fmt_btn_;
    ComPtr<IDWriteTextFormat> fmt_primary_;
    ComPtr<IDWriteTextFormat> fmt_pill_;
    ComPtr<IDWriteTextFormat> fmt_mono_;

    std::vector<UiButton> buttons_;
    ButtonId hovered_ = ButtonId::None;
    bool drag_hover_ = false;
    bool show_controls_ = false;
    bool has_source_tree_ = false;

    std::mutex mu_;
    RomStatus rom_status_ = RomStatus::Unset;
    std::string rom_msg_ = "Drop your Spyro 3 (USA v1.1) .bin/.cue file here";
    std::string stage_text_;
    float progress_ = 0.0f;
    std::vector<std::string> log_lines_;
    std::atomic<bool> busy_{false};
    std::thread worker_;
};

constexpr const char* kBuildVersion = "v0.1.1-alpha";

void write_stdout_line(const std::string& line) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    const std::string out = line + "\n";
    DWORD written = 0;
    WriteFile(h, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
}

int run_headless_prepare(const fs::path& root, const std::string& game_rom, const fs::path& data_dir) {
    const fs::path out_dir = data_dir.empty() ? root : data_dir;
    std::error_code ec;
    fs::create_directories(out_dir, ec);

    const fs::path target_game_exe = out_dir / "spyro3_game.exe";
    const fs::path version_marker  = out_dir / "build_version.txt";
    const fs::path built_game_exe  = root / "build" / "spyro3_game.exe";
    const fs::path recomp_exe      = root / "build" / "spyro3_recomp.exe";
    const fs::path gen_dir         = root / "generated";
    const fs::path gen_manifest    = gen_dir / "scus_94467_manifest.cmake";
    const fs::path build_ps1       = root / "build.ps1";

    // Skip rebuilding if this exact release version was already built cleanly into {data}.
    if (fs::exists(target_game_exe) && fs::exists(version_marker)) {
        std::ifstream vf(version_marker);
        std::string ver;
        std::getline(vf, ver);
        if (trim_ws(ver) == kBuildVersion) {
            write_stdout_line("progress 1 Already built");
            return 0;
        }
    }

    // Remove stale marker before writing so a cancelled build never looks finished.
    fs::remove(version_marker, ec);

    if (game_rom.empty() || !fs::exists(game_rom)) {
        write_stdout_line("wrong-input game Could not open the selected Spyro 3 disc image.");
        return 2;
    }

    // Step 1: Ensure spyro3_recomp.exe exists
    if (!fs::exists(recomp_exe)) {
        write_stdout_line("progress 0.15 Building static recompiler tool...");
        const std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + build_ps1.wstring() + L"\"";
        const int rc = run_command_captured(cmd, root, [](const std::string& l) { write_stdout_line(l); });
        if (rc != 0 || !fs::exists(recomp_exe)) {
            write_stdout_line("Missing: Visual Studio 2022 C++ Build Tools (Desktop development with C++).");
            write_stdout_line("Install them with: winget install Microsoft.VisualStudio.2022.BuildTools --override \"--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive\"");
            return 1;
        }
    }

    // Step 2: Verify ROM (SHA-256 of SCUS_944.67 v1.1 + WAD.WAD + SPEECH.STR)
    write_stdout_line("progress 0.30 Verifying Spyro 3 (USA v1.1) disc image...");
    {
        const spyro3::DiscVerifyResult vr = spyro3::verify_spyro3_disc(fs::path(utf8_to_wide(game_rom)));
        for (const auto& l : vr.lines) write_stdout_line(l);
        if (!vr.ok()) {
            write_stdout_line("wrong-input game Please select Spyro: Year of the Dragon (USA, v1.1 / Rev 1) .bin or .cue (SCUS-94467).");
            return 2;
        }
    }

    // Step 3: Statically recompile SCUS_944.67 -> generated/
    write_stdout_line("progress 0.50 Recompiling PS1 MIPS code to C++20...");
    {
        const std::wstring cmd = L"\"" + recomp_exe.wstring() + L"\" recompile \"" +
                                 utf8_to_wide(game_rom) + L"\" \"" + gen_dir.wstring() + L"\"";
        const int rc = run_command_captured(cmd, root, [](const std::string& l) { write_stdout_line(l); });
        if (rc != 0 || !fs::exists(gen_manifest)) {
            write_stdout_line("Static recompilation failed while processing SCUS_944.67.");
            return 3;
        }
    }

    // Step 4: Compile native Windows HD game executable
    write_stdout_line("progress 0.72 Compiling native Direct3D 11 HD game (~25s)...");
    {
        const std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + build_ps1.wstring() + L"\" -BuildGame";
        const int rc = run_command_captured(cmd, root, [](const std::string& l) { write_stdout_line(l); });
        if (rc != 0 || !fs::exists(built_game_exe)) {
            write_stdout_line("Missing: Visual Studio 2022 C++ Build Tools (Desktop development with C++).");
            write_stdout_line("Install them and press Set Up again: https://github.com/husainsandouk10-beep/spyro3-recomp#prerequisites");
            return 4;
        }
    }

    write_stdout_line("progress 0.95 Finalizing native build...");
    fs::copy_file(built_game_exe, target_game_exe, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        write_stdout_line("Failed to copy spyro3_game.exe into portable data folder.");
        return 5;
    }

    std::ofstream vf(version_marker, std::ios::out | std::ios::trunc);
    vf << kBuildVersion << "\n";
    vf.close();

    write_stdout_line("progress 1 Build complete!");
    return 0;
}

int run_direct_play(const fs::path& root, const std::string& game_rom, const fs::path& data_dir) {
    fs::path game_exe;
    if (!data_dir.empty() && fs::exists(data_dir / "spyro3_game.exe")) game_exe = data_dir / "spyro3_game.exe";
    else if (fs::exists(root / "spyro3_game.exe")) game_exe = root / "spyro3_game.exe";
    else if (fs::exists(root / "build" / "spyro3_game.exe")) game_exe = root / "build" / "spyro3_game.exe";
    if (game_exe.empty()) {
        return 1;
    }

    std::wstring cmd = L"\"" + game_exe.wstring() + L"\"";
    if (!game_rom.empty()) {
        cmd += L" \"" + utf8_to_wide(game_rom) + L"\"";
    }
    cmd += L" --window";
    if (!data_dir.empty()) {
        cmd += L" --data \"" + data_dir.wstring() + L"\"";
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, root.wstring().c_str(), &si, &pi)) {
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(exit_code);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int) {
    bool cli_prepare = false;
    bool cli_play = false;
    std::string initial_rom;
    fs::path data_dir;

    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            const std::string a = wide_to_utf8(argv[i]);
            if (a == "--prepare") {
                cli_prepare = true;
            } else if (a == "--play") {
                cli_play = true;
            } else if (a == "--game" && i + 1 < argc) {
                initial_rom = wide_to_utf8(argv[++i]);
            } else if (a.rfind("--game=", 0) == 0) {
                initial_rom = a.substr(7);
            } else if (a == "--data" && i + 1 < argc) {
                data_dir = fs::path(argv[++i]);
            } else if (a.rfind("--data=", 0) == 0) {
                data_dir = fs::path(utf8_to_wide(a.substr(7)));
            } else if (!a.empty() && a[0] != '-' && initial_rom.empty()) {
                initial_rom = a;
            }
        }
        LocalFree(argv);
    }

    if (data_dir.empty()) {
        wchar_t env_buf[MAX_PATH * 2]{};
        if (GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", env_buf, static_cast<DWORD>(std::size(env_buf))) > 0) {
            data_dir = fs::path(env_buf);
        }
    }

    const fs::path root = detect_project_root();
    if (cli_prepare) {
        return run_headless_prepare(root, initial_rom, data_dir);
    }
    if (cli_play) {
        return run_direct_play(root, initial_rom, data_dir);
    }

    SpyroLauncherApp app;
    if (!app.create(hinst, initial_rom)) {
        MessageBoxW(nullptr, L"Failed to initialize Spyro 3 Launcher window.", L"Error", MB_OK | MB_ICONERROR);
        return 1;
    }
    return app.run();
}

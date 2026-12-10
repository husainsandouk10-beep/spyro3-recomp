#include "common/psx_disc.hpp"
#include "common/psx_exe.hpp"
#include "mips/decoder.hpp"
#include "runtime/audio_out.hpp"
#include "runtime/playtest_logger.hpp"
#include "runtime/qa_runner.hpp"
#include "runtime/runtime.hpp"
#include "runtime/window_win32.hpp"
#include "scus_94467.hpp"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
// Hint NVIDIA Optimus / AMD Switchable Graphics drivers to run on the dedicated GPU if present.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
static spyro3::runtime::Runtime* g_crash_rt = nullptr;
static spyro3::runtime::CpuContext* g_crash_ctx = nullptr;
static spyro3::runtime::PlaytestLogger* g_crash_logger = nullptr;
static spyro3::runtime::QaRunner* g_crash_qa = nullptr;
static LONG WINAPI crash_handler(EXCEPTION_POINTERS* ep) {
    const DWORD code = ep ? ep->ExceptionRecord->ExceptionCode : 0;
    std::fprintf(stderr, "\n[CRASH] Win32 Exception 0x%08lX\n", static_cast<unsigned long>(code));
    if (g_crash_rt) {
        std::fprintf(stderr, "  last_func=0x%08X  last_dispatch=0x%08X  calls=%llu  pad_updates=%llu\n",
            g_crash_rt->last_func_addr(), g_crash_rt->last_dispatch_addr(),
            static_cast<unsigned long long>(g_crash_rt->dispatch_calls()),
            static_cast<unsigned long long>(g_crash_rt->pad_hle_updates()));
        g_crash_rt->dump_recent_calls();
    }
    if (g_crash_ctx) {
        std::fprintf(stderr, "  PC=0x%08X  SP=0x%08X  RA=0x%08X\n",
            g_crash_ctx->pc, g_crash_ctx->r[29], g_crash_ctx->r[31]);
    }
    if (g_crash_qa && g_crash_rt && g_crash_ctx) {
        g_crash_qa->log_crash(static_cast<spyro3::u32>(code), *g_crash_rt, *g_crash_ctx);
        std::fprintf(stderr, "  Saved QA crash event & screenshot to %s\n", g_crash_qa->out_dir().string().c_str());
    }
    if (g_crash_logger && g_crash_rt && g_crash_ctx) {
        g_crash_logger->log_crash(static_cast<spyro3::u32>(code), *g_crash_rt, *g_crash_ctx);
        std::fprintf(stderr, "  Saved crash log & screenshot to logs/latest_session.log and logs/crash_screen.bmp\n");
    }
    std::fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void wait_until_high_res(std::chrono::steady_clock::time_point target) {
    using namespace std::chrono;
    static HANDLE hTimer = []() -> HANDLE {
        return CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    }();
    for (;;) {
        const auto now = steady_clock::now();
        if (now >= target) break;
        const auto rem_us = duration_cast<microseconds>(target - now).count();
        if (rem_us > 1500) {
            if (hTimer) {
                LARGE_INTEGER li{};
                li.QuadPart = -static_cast<LONGLONG>((rem_us - 800) * 10);
                if (SetWaitableTimer(hTimer, &li, 0, nullptr, nullptr, FALSE)) {
                    WaitForSingleObject(hTimer, INFINITE);
                    continue;
                }
            }
            std::this_thread::sleep_for(microseconds(rem_us - 1500));
        } else {
            SwitchToThread();
        }
    }
}
#else
static void wait_until_high_res(std::chrono::steady_clock::time_point target) {
    std::this_thread::sleep_until(target);
}
#endif

struct UserConfig {
    std::string rom_path;
    bool hd_mode = true;
    bool widescreen = true;
    bool fullscreen = false;
};

static std::string trim_ws(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

static UserConfig load_user_config(const std::filesystem::path& cfg_path) {
    UserConfig cfg;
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

static void save_user_config(const std::filesystem::path& cfg_path, const UserConfig& cfg) {
    std::ofstream f(cfg_path, std::ios::out | std::ios::trunc);
    if (!f.is_open()) return;
    f << "# Spyro 3 PS1 Static Recomp Configuration\n";
    f << "rom_path=" << cfg.rom_path << "\n";
    f << "hd_mode=" << (cfg.hd_mode ? 1 : 0) << "\n";
    f << "widescreen=" << (cfg.widescreen ? 1 : 0) << "\n";
    f << "fullscreen=" << (cfg.fullscreen ? 1 : 0) << "\n";
}

#ifdef _WIN32
static std::string browse_for_rom_dialog() {
    char buf[MAX_PATH * 2]{};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Spyro 3 PS1 Disc Image (*.bin;*.cue;*.iso)\0*.bin;*.cue;*.iso\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof(buf);
    ofn.lpstrTitle = "Select Spyro: Year of the Dragon (NTSC-U v1.1) Disc Image";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        return std::string(buf);
    }
    return {};
}
#endif

int main(int argc, char** argv) {
    // Support RecompLauncher portable data folder (--data <dir> or RECOMPLAUNCHER_DATA env var).
    std::filesystem::path data_dir;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--data" && i + 1 < argc) {
            data_dir = argv[i + 1];
            break;
        }
    }
#ifdef _WIN32
    if (data_dir.empty()) {
        char env_buf[MAX_PATH * 2]{};
        if (GetEnvironmentVariableA("RECOMPLAUNCHER_DATA", env_buf, static_cast<DWORD>(sizeof(env_buf))) > 0) {
            data_dir = env_buf;
        }
    }
#endif
    if (!data_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(data_dir, ec);
    }

    const std::filesystem::path cfg_path = data_dir.empty() ? std::filesystem::path("config.ini") : (data_dir / "config.ini");
    UserConfig user_cfg = load_user_config(cfg_path);

    std::string input_path;
    bool do_boot = false;
    bool open_window = false;
    bool trace = false;
    bool trace_audio = false;
    bool auto_start = false;
    bool no_skip_cutscene = false;
    bool diag_gpu = false;
    bool max_calls_set = false;
    spyro3::u64 max_calls = 5000;
    std::string dump_vram_path;
    std::string dump_disp_path;
    std::string memcard_path = data_dir.empty() ? "saves/spyro3_slot1.mcr" : (data_dir / "saves" / "spyro3_slot1.mcr").string();
    std::filesystem::path log_dir = data_dir.empty() ? std::filesystem::path("logs") : (data_dir / "logs");
    bool memcard_explicit = false;
    bool disable_memcard = false;
    spyro3::runtime::QaConfig qa_cfg{};

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--boot") do_boot = true;
        else if (arg == "--window") { open_window = true; do_boot = true; }
        else if (arg == "--game" && i + 1 < argc) { input_path = argv[++i]; }
        else if (arg.rfind("--game=", 0) == 0) { input_path = arg.substr(7); }
        else if (arg == "--data" && i + 1 < argc) { ++i; }
        else if (arg == "--trace") trace = true;
        else if (arg == "--trace-audio") trace_audio = true;
        else if (arg == "--auto-start") auto_start = true;
        else if (arg == "--no-skip-cutscene") no_skip_cutscene = true;
        else if (arg == "--diag-gpu") { diag_gpu = true; do_boot = true; }
        else if (arg == "--max-calls" && i + 1 < argc) { max_calls = std::stoull(argv[++i]); max_calls_set = true; }
        else if (arg == "--dump-vram" && i + 1 < argc) dump_vram_path = argv[++i];
        else if (arg == "--dump-disp" && i + 1 < argc) dump_disp_path = argv[++i];
        else if (arg == "--memcard" && i + 1 < argc) { memcard_path = argv[++i]; memcard_explicit = true; }
        else if (arg == "--no-memcard") disable_memcard = true;
        else if (arg == "--qa-levels" && i + 1 < argc) {
            qa_cfg.enabled = true;
            qa_cfg.level_ids = spyro3::runtime::QaRunner::parse_level_spec(argv[++i]);
            do_boot = true;
        } else if (arg == "--qa-script" && i + 1 < argc) {
            qa_cfg.enabled = true;
            qa_cfg.script_path = argv[++i];
            do_boot = true;
        } else if (arg == "--qa-out" && i + 1 < argc) {
            qa_cfg.out_dir = argv[++i];
        } else if (arg == "--qa-play-frames" && i + 1 < argc) {
            qa_cfg.play_frames = std::stoull(argv[++i]);
        } else if (arg == "--qa-load-timeout" && i + 1 < argc) {
            qa_cfg.load_timeout = std::stoull(argv[++i]);
        } else if (arg == "--qa-no-pause") {
            qa_cfg.test_pause = false;
        } else if (arg == "--qa-atlas") {
            qa_cfg.test_atlas = true;
        } else if (arg == "--qa-hd") {
            qa_cfg.capture_hd = true;
        } else if (arg == "--qa-widescreen") {
            qa_cfg.widescreen = true;
        } else if (arg == "--qa-memcard") {
            qa_cfg.test_memcard = true;
        } else if (arg == "--qa-load-save") {
            qa_cfg.test_memcard = true;
            qa_cfg.boot_load_save = true;
        }
        else if (arg == "--help" || arg == "-h") {
            std::cout
                << "Usage: spyro3_game [disc.bin | disc.cue | SCUS_944.67] [options]\n"
                << "Options:\n"
                << "  --game <path>          Path to Spyro 3 PS1 disc image (.bin/.cue/.iso)\n"
                << "  --data <dir>           Portable data directory for saves, config.ini, and logs\n"
                << "  --window               Open a live Windows display window (default when launched without flags)\n"
                << "  --boot                 Boot Spyro 3 headless\n"
                << "  --trace                Print BIOS, DMA, CD-ROM, GPU, and function trace\n"
                << "  --max-calls <N>        Stop after N function calls (default: 5000 headless, 0=unlimited with --window/--qa)\n"
                << "  --dump-vram <path>     Save 1024x512 VRAM image (PPM) on exit\n"
                << "  --dump-disp <path>     Save active display screen (PPM) on exit\n"
                << "  --qa-levels <spec>     Headless QA sweep: all, extended, cutscenes, smoke, homeworlds, bosses, sunrise, midday, evening, midnight, or 10,11,...\n"
                << "  --qa-script <file>     Run a custom headless QA input/warp script\n"
                << "  --qa-out <dir>         Output folder for QA screenshots & qa_events.jsonl (default: qa_out)\n"
                << "  --qa-play-frames <N>   Active playtest VBlanks per level (default: 240)\n"
                << "  --qa-load-timeout <N>  Max VBlanks waiting for level load (default: 2400)\n"
                << "  --qa-hd                Capture headless Direct3D 11 HD frames alongside Classic SW\n"
                << "  --qa-widescreen        Enable 16:9 widescreen GTE & D3D11 projection in QA mode\n"
                << "  --qa-atlas             Test opening/closing the Atlas (Select) in each level\n"
                << "  --qa-memcard           Enable isolated Memory Card in <qa_out>/qa_slot1.mcr\n"
                << "  --qa-load-save         Boot via Load Game on the isolated QA Memory Card\n";
            return 0;
        } else if (!arg.empty() && arg[0] != '-' && input_path.empty()) {
            input_path = arg;
        }
    }

    if (qa_cfg.enabled) {
        open_window = false;
        if (!max_calls_set) max_calls = 0;
        if (qa_cfg.test_memcard) {
            if (!memcard_explicit) {
                memcard_path = (qa_cfg.out_dir / "qa_slot1.mcr").string();
            }
            disable_memcard = false;
        } else if (!memcard_explicit) {
            disable_memcard = true;
        }
    }

    // If launched by double-clicking spyro3_game.exe (or with no headless flags), default to windowed play!
    if (!do_boot) {
        open_window = true;
        do_boot = true;
    }

    // Resolve ROM path from CLI arg -> config.ini -> rom/ folder -> Windows file picker.
    if (input_path.empty() && !user_cfg.rom_path.empty() && std::filesystem::exists(user_cfg.rom_path)) {
        input_path = user_cfg.rom_path;
    }
    if (input_path.empty() && std::filesystem::exists("rom")) {
        for (const auto& entry : std::filesystem::directory_iterator("rom")) {
            if (!entry.is_regular_file()) continue;
            auto ext = entry.path().extension().string();
            for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (ext == ".bin" || ext == ".cue" || ext == ".iso") {
                input_path = entry.path().string();
                break;
            }
        }
    }
#ifdef _WIN32
    if (input_path.empty() && open_window) {
        input_path = browse_for_rom_dialog();
    }
#endif
    if (input_path.empty()) {
        std::cerr << "No Spyro 3 disc image selected. Pass a .bin/.cue path or place it in the rom/ folder.\n";
        return 1;
    }

    if (open_window && input_path != user_cfg.rom_path) {
        user_cfg.rom_path = input_path;
        save_user_config(cfg_path, user_cfg);
    }

    if (open_window && !max_calls_set) {
        max_calls = 0; // Run until user closes the window
    }

    spyro3::PsxDisc disc;
    spyro3::PsxExe exe;
    std::string err;
    bool has_disc = false;

    if (!spyro3::PsxExe::load_from_file(input_path, exe, &err)) {
        if (!disc.open(input_path, &err)) {
            std::cerr << "Error: " << err << "\n";
            return 1;
        }
        has_disc = true;
        auto entry = disc.find_file("SCUS_944.67");
        if (!entry) {
            std::cerr << "Error: SCUS_944.67 not found on disc.\n";
            return 1;
        }
        std::vector<spyro3::u8> raw;
        if (!disc.read_file(*entry, raw) || !spyro3::PsxExe::load_from_bytes(raw, exe, &err)) {
            std::cerr << "Error loading SCUS_944.67: " << err << "\n";
            return 1;
        }
    }

    spyro3::runtime::Runtime rt;
    spyro3::runtime::CpuContext ctx;
#ifdef _WIN32
    g_crash_rt = &rt;
    g_crash_ctx = &ctx;
    SetUnhandledExceptionFilter(&crash_handler);
#endif
    rt.load_exe(exe, ctx);
    if (has_disc) {
        rt.memory().cdrom().attach_disc(&disc);
    }
    if (!disable_memcard) {
        if (rt.bios().attach_memcard_slot1(memcard_path)) {
            std::printf("Memory Card Slot 1: %s (ready)\n", memcard_path.c_str());
        } else {
            std::cerr << "[WARN] Failed to open/create Memory Card: " << memcard_path << "\n";
        }
    }
    spyro3::gen::register_scus_94467_functions(rt);

    rt.set_trace_calls(trace);
    rt.set_max_dispatch_calls(max_calls);
    rt.bios().set_trace(trace);
    rt.memory().dma().set_log(trace);
    rt.memory().cdrom().set_log(trace || trace_audio);
    rt.memory().spu().set_log(trace || trace_audio);
    rt.memory().gpu().set_log(trace);

    spyro3::runtime::Win32Window window;
    spyro3::runtime::AudioOut audio;
    spyro3::runtime::PlaytestLogger logger;
    std::array<spyro3::s16, 735 * 2> audio_buf{};
    auto last_frame_time = std::chrono::steady_clock::now();
    bool rendering_started = false;
    if (open_window) {
        if (!window.create("Spyro: Year of the Dragon — PS1 Static Recomp", 1280, 720)) {
            std::cerr << "Failed to create Win32 display window.\n";
            return 1;
        }
        if (!audio.init()) {
            std::cerr << "[WARN] Failed to open WinMM audio output; continuing silent.\n";
        }
        window.set_hd_mode(user_cfg.hd_mode);
        window.set_widescreen_mode(user_cfg.widescreen);
        bool start_bigpicture = false;
#ifdef _WIN32
        {
            char mode_buf[64]{};
            if (GetEnvironmentVariableA("RECOMPLAUNCHER_MODE", mode_buf, static_cast<DWORD>(sizeof(mode_buf))) > 0) {
                start_bigpicture = (std::string(mode_buf) == "bigpicture");
            }
        }
#endif
        if (user_cfg.fullscreen || start_bigpicture) {
            window.toggle_fullscreen();
        }
        rt.memory().gpu().set_hw_render_mode(window.hd_mode());
        ctx.gte.set_widescreen(window.widescreen_mode());
        if (logger.start(log_dir)) {
#ifdef _WIN32
            g_crash_logger = &logger;
#endif
            logger.log_line("Disc: " + input_path + " | MemCard: " + (disable_memcard ? "OFF" : memcard_path) +
                            " | Audio: " + (audio.is_open() ? "WinMM 44.1kHz" : "OFF") +
                            " | Video: " + (window.d3d11_ready() ? ("Direct3D 11 HD (" + window.gpu_adapter_name() + ")") : "Win32 GDI"));
            std::printf("Playtest log active: %s (press F12 anytime to save a bug screenshot!)\n",
                logger.log_path().string().c_str());
        }
        rt.set_vblank_hook([&window, &audio, &logger, &audio_buf, &last_frame_time, &rendering_started](spyro3::runtime::Runtime& r, spyro3::runtime::CpuContext& c) {
            const auto vblank_enter = std::chrono::steady_clock::now();

            // Feed live Keyboard + XInput gamepad state into Spyro 3's DualShock pad buffer every VBlank,
            // and mirror DualShock vibration motors back to the XInput controller.
            r.update_pad1_state(window.read_pad_state());
            {
                spyro3::u8 sm = 0, lg = 0;
                r.read_pad1_rumble(sm, lg);
                window.set_rumble(sm, lg);
            }
            if (!window.poll_events()) {
                c.halted = true;
                return;
            }

            // Sync live F1 (HD/Classic) and F2 (16:9/4:3) toggles into GPU & GTE.
            r.memory().gpu().set_hw_render_mode(window.hd_mode() && !window.show_full_vram());
            c.gte.set_widescreen(window.widescreen_mode() && !window.show_full_vram());

            if (!rendering_started && (r.memory().gpu().draw_calls() + r.memory().gpu().vram_uploads()) > 0) {
                rendering_started = true;
                last_frame_time = std::chrono::steady_clock::now();
            }

            std::filesystem::path hd_snap_path;
            const bool snap_req = window.consume_snapshot_request();
            if (snap_req) {
                if (window.d3d11_ready()) {
                    // Log metadata & get snap path; D3D11 saves the live HD backbuffer right before Present!
                    hd_snap_path = logger.capture_snapshot(r, c, window.hd_mode() ? "USER_F12_HD" : "USER_F12_SW");
                } else {
                    hd_snap_path = logger.capture_snapshot(r, c, "USER_F12");
                }
            }

            // Generate & submit 735 stereo audio frames BEFORE presenting video so audio timing
            // stays rock-steady even when Classic SW mode does heavier rendering on draw frames.
            if (rendering_started) {
                r.memory().spu().generate_samples(audio_buf.data(), 735u);
                audio.submit(audio_buf.data(), 735u);
            }

            window.present(r.memory().gpu(), (snap_req && window.d3d11_ready() && !hd_snap_path.empty()) ? &hd_snap_path : nullptr);

            if (snap_req && !hd_snap_path.empty()) {
                const std::string msg = "SNAPSHOT SAVED -> " + hd_snap_path.string();
                window.set_status_banner(msg, 120);
                std::printf("[%s]\n", msg.c_str());
                std::fflush(stdout);
            }

            if (rendering_started) {
                const auto after_work = std::chrono::steady_clock::now();
                const double work_ms = std::chrono::duration<double, std::milli>(after_work - last_frame_time).count();
                logger.on_vblank(r, c, work_ms);

                const auto target = last_frame_time + std::chrono::microseconds(16667);
                if (after_work < target) {
                    wait_until_high_res(target);
                    last_frame_time = target;
                } else {
                    last_frame_time = after_work;
                }
            } else {
                const double work_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - vblank_enter).count();
                logger.on_vblank(r, c, work_ms);
            }
        });
    }

    spyro3::u64 auto_vb = 0;
    spyro3::runtime::QaRunner qa_runner;
    if (qa_cfg.enabled && !open_window) {
        if (!qa_runner.init(qa_cfg)) {
            std::cerr << "Failed to initialize QA runner.\n";
            return 1;
        }
#ifdef _WIN32
        g_crash_qa = &qa_runner;
#endif
        rt.set_vblank_hook([&qa_runner](spyro3::runtime::Runtime& r, spyro3::runtime::CpuContext& c) {
            qa_runner.on_vblank(r, c);
        });
    } else if (diag_gpu && !open_window) {
        rt.memory().gpu().set_hw_render_mode(true);
        rt.set_vblank_hook([&auto_vb](spyro3::runtime::Runtime& r, spyro3::runtime::CpuContext& c) {
            ++auto_vb;
            const auto& g = r.memory().gpu();
            const spyro3::u32 gs = r.memory().read32(0x8006E424u);
            if ((auto_vb <= 800 && (auto_vb % 100 == 0)) || (auto_vb >= 750 && auto_vb <= 790)) {
                std::printf("[DIAG vb=%llu gs=%u] disp=(%u,%u %ux%u) flips=%llu hd_ver=%llu hd_prims=%zu hd_disp_y=%u draws=%llu uploads=%llu\n",
                    static_cast<unsigned long long>(auto_vb), gs,
                    g.display_x(), g.display_y(), g.display_width(), g.display_height(),
                    static_cast<unsigned long long>(g.display_flips()),
                    static_cast<unsigned long long>(g.hd_version()),
                    g.hd_prims().size(), g.hd_disp_y(),
                    static_cast<unsigned long long>(g.draw_calls()),
                    static_cast<unsigned long long>(g.vram_uploads()));
            }
            if (auto_vb >= 820) {
                c.halted = true;
            }
        });
    } else if (auto_start && !open_window) {
        rt.set_vblank_hook([&auto_vb, &audio_buf, no_skip_cutscene](spyro3::runtime::Runtime& r, spyro3::runtime::CpuContext&) {
            ++auto_vb;
            r.memory().spu().generate_samples(audio_buf.data(), 735u);
            spyro3::runtime::PadState p{};
            // Wait until Title Screen is in PRESS START state (gs=11, tms low byte=1), then Start -> New Game!
            const spyro3::u32 gs = r.memory().read32(0x8006E424u);
            const spyro3::u32 tms = r.memory().read32(0x8007F2DCu);
            if (gs == 11) {
                const spyro3::u8 menu = static_cast<spyro3::u8>(tms & 0xFFu);
                if (menu == 1 && (auto_vb % 30) < 6) {
                    p.buttons &= static_cast<spyro3::u16>(~(1u << 3)); // Start
                } else if (menu == 4) {
                    if ((auto_vb % 60) >= 10 && (auto_vb % 60) < 16) {
                        p.buttons &= static_cast<spyro3::u16>(~(1u << 7)); // Left (New Game)
                    } else if ((auto_vb % 60) >= 30 && (auto_vb % 60) < 36) {
                        p.buttons &= static_cast<spyro3::u16>(~(1u << 14)); // Cross
                    }
                } else if (menu >= 2 && (auto_vb % 40) < 6) {
                    p.buttons &= static_cast<spyro3::u16>(~(1u << 14)); // Cross (Yes / Select Save Slot)
                }
            } else if (gs == 6 && !no_skip_cutscene && (auto_vb % 60) < 6) {
                // Skip opening story cutscenes with Start/Cross to test live Sunrise Spring gameplay!
                p.buttons &= static_cast<spyro3::u16>(~((1u << 3) | (1u << 14)));
            } else if (gs == 0 && (auto_vb % 40) < 20) {
                // In live gameplay! Move forward + jump to verify controls!
                p.buttons &= static_cast<spyro3::u16>(~(1u << 4)); // Up
                p.ly = 0x00;
            }
            r.update_pad1_state(p);
            if (auto_vb >= 3800 && (auto_vb % 200) == 0) {
                const spyro3::u32 ld_st  = r.memory().read32(0x8006FCA8u);
                const spyro3::s32 lvl_st = static_cast<spyro3::s32>(r.memory().read32(0x8006C5F8u));
                std::printf("[AUTO vb=%llu] gs=%u ld_st=%u lvl_st=%d draws=%llu flips=%llu sec=%llu\n",
                    static_cast<unsigned long long>(auto_vb), gs, ld_st, lvl_st,
                    static_cast<unsigned long long>(r.memory().gpu().draw_calls()),
                    static_cast<unsigned long long>(r.memory().gpu().display_flips()),
                    static_cast<unsigned long long>(r.memory().cdrom().sectors_read()));
                std::fflush(stdout);
            }
        });
    }

    std::printf("Loaded SCUS_944.67 (PC0=0x%08X, SP=0x%08X, disc=%s)\n",
        exe.header.pc0, ctx.r[29], has_disc ? "attached" : "none");
    std::printf("Registered %zu statically recompiled functions.\n", rt.registered_function_count());

    if (do_boot) {
        std::printf("\n--- Booting Spyro 3 (window=%s, max_calls=%llu) ---\n",
            open_window ? "ON" : "OFF", static_cast<unsigned long long>(max_calls));
        rt.dispatch(ctx, exe.header.pc0);
        if (qa_runner.is_active()) {
            qa_runner.finish(rt, ctx);
        }
        logger.stop(rt, ctx);
        if (open_window) {
            user_cfg.hd_mode = window.hd_mode();
            user_cfg.widescreen = window.widescreen_mode();
            user_cfg.fullscreen = window.is_fullscreen();
            save_user_config(cfg_path, user_cfg);
        }

        // Count non-black pixels in VRAM to verify real rendering happened.
        const spyro3::u16* vram = rt.memory().gpu().vram();
        spyro3::u32 non_black = 0;
        for (spyro3::u32 i = 0; i < spyro3::runtime::Gpu::kVramWidth * spyro3::runtime::Gpu::kVramHeight; ++i) {
            if ((vram[i] & 0x7FFFu) != 0) ++non_black;
        }

        std::printf("\n--- Boot run summary ---\n");
        std::printf("  Dispatched calls   : %llu\n", static_cast<unsigned long long>(rt.dispatch_calls()));
        std::printf("  Interp fallbacks   : %llu\n", static_cast<unsigned long long>(rt.fallback_calls()));
        std::printf("  IRQs delivered     : %llu\n", static_cast<unsigned long long>(rt.irqs_delivered()));
        std::printf("  BIOS calls         : %llu\n", static_cast<unsigned long long>(rt.bios().call_count()));
        std::printf("  DMA transfers      : %llu\n", static_cast<unsigned long long>(rt.memory().dma().transfers_completed()));
        std::printf("  GPU GP0/GP1 cmds   : %llu / %llu (draws=%llu, uploads=%llu)\n",
            static_cast<unsigned long long>(rt.memory().gpu().gp0_command_count()),
            static_cast<unsigned long long>(rt.memory().gpu().gp1_command_count()),
            static_cast<unsigned long long>(rt.memory().gpu().draw_calls()),
            static_cast<unsigned long long>(rt.memory().gpu().vram_uploads()));
        std::printf("  VRAM non-black px  : %u / 524288\n", non_black);
        std::printf("  CD-ROM cmds/sectors: %llu / %llu (XA decoded=%llu)\n",
            static_cast<unsigned long long>(rt.memory().cdrom().commands_processed()),
            static_cast<unsigned long long>(rt.memory().cdrom().sectors_read()),
            static_cast<unsigned long long>(rt.memory().cdrom().xa_sectors_decoded()));
        std::printf("  SPU Audio          : DMA=%llu B, KON=%llu, CD_frames=%llu, cd_underruns=%llu, non_zero=%llu\n",
            static_cast<unsigned long long>(rt.memory().spu().dma_bytes_written()),
            static_cast<unsigned long long>(rt.memory().spu().key_on_count()),
            static_cast<unsigned long long>(rt.memory().spu().cd_frames_pushed()),
            static_cast<unsigned long long>(rt.memory().spu().cd_underruns()),
            static_cast<unsigned long long>(rt.memory().spu().non_zero_samples()));
        if (rt.bios().memcard_slot1_inserted()) {
            const auto files = rt.bios().memcard_slot1().list_files("*");
            std::printf("  Memory Card Slot 1 : %zu save file(s), sectors R/W=%llu/%llu\n",
                files.size(),
                static_cast<unsigned long long>(rt.bios().memcard_slot1().sectors_read()),
                static_cast<unsigned long long>(rt.bios().memcard_slot1().sectors_written()));
        }
        std::printf("  Controller updates : %llu (SIO0=%llu)\n",
            static_cast<unsigned long long>(rt.pad_hle_updates()),
            static_cast<unsigned long long>(rt.memory().sio0().pad_polls()));
        std::printf("  Final SP/GP/RA     : 0x%08X / 0x%08X / 0x%08X (halted=%d)\n",
            ctx.r[29], ctx.r[28], ctx.r[31], ctx.halted ? 1 : 0);
    }

    if (!dump_vram_path.empty()) {
        if (rt.memory().gpu().dump_vram_ppm(dump_vram_path)) {
            std::printf("Dumped VRAM -> %s\n", dump_vram_path.c_str());
        }
    }
    if (!dump_disp_path.empty()) {
        if (rt.memory().gpu().dump_display_ppm(dump_disp_path)) {
            std::printf("Dumped Display -> %s\n", dump_disp_path.c_str());
        }
    }

    return 0;
}

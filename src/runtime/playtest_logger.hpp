#pragma once

#include "common/types.hpp"
#include "runtime/gpu.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace spyro3::runtime {

class Runtime;
struct CpuContext;

// Automatic playtest session logger + instant F12 BMP screenshot & state snapshot writer.
// Outputs to `logs/latest_session.log` and `logs/snap_NNN.bmp` with zero external dependencies.
class PlaytestLogger {
public:
    PlaytestLogger() = default;
    ~PlaytestLogger();

    bool start(const std::filesystem::path& log_dir = "logs");
    void stop(const Runtime& rt, const CpuContext& ctx);

    void log_line(const std::string& msg);

    // Call once per VBlank; tracks FPS/render time, logs level/state transitions and 5s heartbeats.
    void on_vblank(Runtime& rt, const CpuContext& ctx, double frame_work_ms);

    // Saves a 24-bit BMP screenshot + detailed runtime state block to latest_session.log.
    // Returns the saved screenshot path (empty on error).
    std::filesystem::path capture_snapshot(Runtime& rt, const CpuContext& ctx, const char* tag = "USER_F12");

    // Writes a crash report and last rendered frame to logs/crash_screen.bmp.
    void log_crash(u32 exception_code, Runtime& rt, const CpuContext& ctx);

    // Standalone helper to save the GPU's active display area as a standard 24-bit Windows BMP.
    static bool save_display_bmp(const Gpu& gpu, const std::filesystem::path& path);

    bool is_active() const { return file_.is_open(); }
    const std::filesystem::path& log_path() const { return log_path_; }
    u32 snapshot_count() const { return snap_index_; }

private:
    static std::string now_timestamp();
    std::string format_state_line(Runtime& rt, const CpuContext& ctx) const;

    std::filesystem::path log_dir_;
    std::filesystem::path log_path_;
    std::ofstream file_;

    u32 snap_index_ = 0;
    u64 vblanks_ = 0;
    u32 last_gs_ = 0xFFFFFFFFu;
    s32 last_lvl_st_ = -999;

    // 5-second rolling telemetry window
    std::chrono::steady_clock::time_point window_start_{};
    u64 window_vblanks_ = 0;
    u64 window_flips_start_ = 0;
    u64 window_underruns_start_ = 0;
    u64 window_fallbacks_start_ = 0;
    double window_work_ms_sum_ = 0.0;
    double window_work_ms_max_ = 0.0;
};

} // namespace spyro3::runtime

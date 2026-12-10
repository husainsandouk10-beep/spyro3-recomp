#include "runtime/playtest_logger.hpp"
#include "runtime/runtime.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

namespace spyro3::runtime {

PlaytestLogger::~PlaytestLogger() {
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
}

std::string PlaytestLogger::now_timestamp() {
    const std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
        tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
        tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return buf;
}

bool PlaytestLogger::start(const std::filesystem::path& log_dir) {
    log_dir_ = log_dir;
    std::error_code ec;
    std::filesystem::create_directories(log_dir_, ec);

    log_path_ = log_dir_ / "latest_session.log";
    // Keep the previous session's log (e.g. across a save / quit / reload) instead of wiping it.
    if (std::filesystem::exists(log_path_, ec)) {
        const auto prev = log_dir_ / "previous_session.log";
        std::filesystem::remove(prev, ec);
        std::filesystem::rename(log_path_, prev, ec);
    }
    file_.open(log_path_, std::ios::out | std::ios::trunc);
    if (!file_.is_open()) return false;

    // F12 numbering continues after the highest existing snap_NNN.bmp so older snapshots are kept.
    snap_index_ = 0;
    snap_count_ = 0;
    for (std::filesystem::directory_iterator it(log_dir_, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.size() > 9 && name.compare(0, 5, "snap_") == 0 && name.compare(name.size() - 4, 4, ".bmp") == 0) {
            const unsigned long n = std::strtoul(name.c_str() + 5, nullptr, 10);
            if (n > snap_index_ && n < 1000000ul) snap_index_ = static_cast<u32>(n);
        }
    }
    vblanks_ = 0;
    last_gs_ = 0xFFFFFFFFu;
    last_lvl_st_ = -999;
    window_start_ = std::chrono::steady_clock::now();
    window_vblanks_ = 0;
    window_flips_start_ = 0;
    window_underruns_start_ = 0;
    window_fallbacks_start_ = 0;
    window_work_ms_sum_ = 0.0;
    window_work_ms_max_ = 0.0;

    log_line("=== Spyro 3 PS1 Static Recomp Playtest Session Started ===");
    return true;
}

void PlaytestLogger::log_line(const std::string& msg) {
    if (!file_.is_open()) return;
    file_ << "[" << now_timestamp() << "] " << msg << "\n";
    file_.flush();
}

std::string PlaytestLogger::format_state_line(Runtime& rt, const CpuContext& ctx) const {
    const u32 gs = rt.memory().read32(0x8006E424u);
    const u32 ld_st = rt.memory().read32(0x8006FCA8u);
    const s32 lvl_st = static_cast<s32>(rt.memory().read32(0x8006C5F8u));
    const auto& gpu = rt.memory().gpu();
    const auto& cd = rt.memory().cdrom();
    const auto& spu = rt.memory().spu();

    char buf[384];
    std::snprintf(buf, sizeof(buf),
        "vb=%llu gs=%u ld_st=%u lvl_st=%d disp=%ux%u draws=%llu flips=%llu cd_sec=%llu xa=%llu spu_kon=%llu underruns=%llu fallbacks=%llu last_fn=0x%08X PC=0x%08X",
        static_cast<unsigned long long>(vblanks_),
        gs, ld_st, lvl_st,
        gpu.display_width(), gpu.display_height(),
        static_cast<unsigned long long>(gpu.draw_calls()),
        static_cast<unsigned long long>(gpu.display_flips()),
        static_cast<unsigned long long>(cd.sectors_read()),
        static_cast<unsigned long long>(cd.xa_sectors_decoded()),
        static_cast<unsigned long long>(spu.key_on_count()),
        static_cast<unsigned long long>(spu.cd_underruns()),
        static_cast<unsigned long long>(rt.fallback_calls()),
        rt.last_func_addr(), ctx.pc);
    return buf;
}

void PlaytestLogger::on_vblank(Runtime& rt, const CpuContext& ctx, double frame_work_ms) {
    if (!file_.is_open()) return;
    ++vblanks_;
    ++window_vblanks_;
    window_work_ms_sum_ += frame_work_ms;
    if (frame_work_ms > window_work_ms_max_) window_work_ms_max_ = frame_work_ms;

    if (vblanks_ == 1) {
        window_start_ = std::chrono::steady_clock::now();
        window_flips_start_ = rt.memory().gpu().display_flips();
        window_underruns_start_ = rt.memory().spu().cd_underruns();
        window_fallbacks_start_ = rt.fallback_calls();
    }

    const u32 gs = rt.memory().read32(0x8006E424u);
    const s32 lvl_st = static_cast<s32>(rt.memory().read32(0x8006C5F8u));
    if (gs != last_gs_ || (gs == 5 && lvl_st != last_lvl_st_)) {
        last_gs_ = gs;
        last_lvl_st_ = lvl_st;
        log_line("[STATE] " + format_state_line(rt, ctx));
    }

    const auto now = std::chrono::steady_clock::now();
    const double elapsed_s = std::chrono::duration<double>(now - window_start_).count();
    if (elapsed_s >= 5.0 && window_vblanks_ > 0) {
        const u64 cur_flips = rt.memory().gpu().display_flips();
        const u64 cur_underruns = rt.memory().spu().cd_underruns();
        const u64 cur_fallbacks = rt.fallback_calls();
        const double vb_hz = static_cast<double>(window_vblanks_) / elapsed_s;
        const double fps = static_cast<double>(cur_flips - window_flips_start_) / elapsed_s;
        const double avg_ms = window_work_ms_sum_ / static_cast<double>(window_vblanks_);

        char buf[320];
        std::snprintf(buf, sizeof(buf),
            "[PERF] %.1f FPS (%.1f Hz) | work avg=%.2f ms max=%.2f ms | +underruns=%llu | +fallbacks=%llu | gs=%u",
            fps, vb_hz, avg_ms, window_work_ms_max_,
            static_cast<unsigned long long>(cur_underruns - window_underruns_start_),
            static_cast<unsigned long long>(cur_fallbacks - window_fallbacks_start_),
            gs);
        log_line(buf);

        window_start_ = now;
        window_vblanks_ = 0;
        window_flips_start_ = cur_flips;
        window_underruns_start_ = cur_underruns;
        window_fallbacks_start_ = cur_fallbacks;
        window_work_ms_sum_ = 0.0;
        window_work_ms_max_ = 0.0;
    }
}

bool PlaytestLogger::save_display_bmp(const Gpu& gpu, const std::filesystem::path& path, float edge_mask_frac) {
    const u32 w = gpu.display_width();
    const u32 h = gpu.display_height();
    if (w == 0 || h == 0) return false;

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;

    const u32 row_bytes = (w * 3u + 3u) & ~3u;
    const u32 pixel_bytes = row_bytes * h;
    const u32 file_size = 54u + pixel_bytes;

    u8 hdr[54]{};
    hdr[0] = 'B';
    hdr[1] = 'M';
    write_le32(&hdr[2], file_size);
    write_le32(&hdr[10], 54u);
    write_le32(&hdr[14], 40u); // BITMAPINFOHEADER
    write_le32(&hdr[18], w);
    write_le32(&hdr[22], h);   // bottom-up
    write_le16(&hdr[26], 1u);  // planes
    write_le16(&hdr[28], 24u); // 24-bit BGR
    write_le32(&hdr[34], pixel_bytes);
    f.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));

    std::vector<u8> row(row_bytes, 0);
    const u16* vram = gpu.vram();
    const u32 off_x = gpu.display_x();
    const u32 off_y = gpu.display_y();
    const Gpu::ShownArea shown = gpu.shown_area(edge_mask_frac);

    for (s32 y = static_cast<s32>(h) - 1; y >= 0; --y) {
        const u32 py = (off_y + static_cast<u32>(y)) & 511u;
        for (u32 x = 0; x < w; ++x) {
            if (x < shown.x_begin || x >= shown.x_end || static_cast<u32>(y) >= shown.y_end) {
                row[x * 3 + 0] = row[x * 3 + 1] = row[x * 3 + 2] = 0;
                continue;
            }
            const u32 px = (off_x + x) & 1023u;
            const u16 c = vram[py * Gpu::kVramWidth + px];
            const u32 r5 = c & 0x1Fu;
            const u32 g5 = (c >> 5) & 0x1Fu;
            const u32 b5 = (c >> 10) & 0x1Fu;
            row[x * 3 + 0] = static_cast<u8>((b5 << 3) | (b5 >> 2)); // B
            row[x * 3 + 1] = static_cast<u8>((g5 << 3) | (g5 >> 2)); // G
            row[x * 3 + 2] = static_cast<u8>((r5 << 3) | (r5 >> 2)); // R
        }
        f.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return f.good();
}

std::filesystem::path PlaytestLogger::capture_snapshot(Runtime& rt, const CpuContext& ctx, const char* tag) {
    ++snap_index_;
    ++snap_count_;
    char fname[64];
    std::snprintf(fname, sizeof(fname), "snap_%03u.bmp", snap_index_);
    const std::filesystem::path out_path = log_dir_.empty() ? std::filesystem::path(fname) : (log_dir_ / fname);

    const bool img_ok = save_display_bmp(rt.memory().gpu(), out_path);
    std::string line = std::string("[SNAPSHOT #") + std::to_string(snap_index_) + " " + (tag ? tag : "SNAP") + "] "
                     + (img_ok ? out_path.string() : std::string("(bmp_failed)")) + " | "
                     + format_state_line(rt, ctx);
    log_line(line);
    return img_ok ? out_path : std::filesystem::path{};
}

void PlaytestLogger::log_crash(u32 exception_code, Runtime& rt, const CpuContext& ctx) {
    if (!file_.is_open()) return;
    const std::filesystem::path crash_bmp = log_dir_.empty()
        ? std::filesystem::path("crash_screen.bmp")
        : (log_dir_ / "crash_screen.bmp");
    save_display_bmp(rt.memory().gpu(), crash_bmp);

    char hdr[320];
    std::snprintf(hdr, sizeof(hdr),
        "[FATAL] crash: Win32 exception 0x%08X | PC=0x%08X RA=0x%08X SP=0x%08X last_fn=0x%08X last_dispatch=0x%08X | screen=%s",
        exception_code, ctx.pc, ctx.r[31], ctx.r[29], rt.last_func_addr(), rt.last_dispatch_addr(), crash_bmp.string().c_str());
    log_line(hdr);
    log_line("[FATAL] state: " + format_state_line(rt, ctx));
    char reason[64];
    std::snprintf(reason, sizeof(reason), "FATAL ERROR (crash, Win32 exception 0x%08X)", exception_code);
    stop(rt, ctx, reason);
}

std::filesystem::path PlaytestLogger::log_fatal(Runtime& rt, const CpuContext& ctx) {
    if (!file_.is_open()) return {};
    const std::filesystem::path crash_bmp = log_dir_.empty()
        ? std::filesystem::path("crash_screen.bmp")
        : (log_dir_ / "crash_screen.bmp");
    const bool img_ok = save_display_bmp(rt.memory().gpu(), crash_bmp);
    log_line(rt.fatal_summary_line());
    log_line(rt.fatal_stack_line());
    log_line("[FATAL] state: " + format_state_line(rt, ctx) + " | screen=" + (img_ok ? crash_bmp.string() : std::string("(bmp_failed)")));
    return img_ok ? crash_bmp : std::filesystem::path{};
}

void PlaytestLogger::stop(const Runtime& rt, const CpuContext& ctx, const std::string& reason) {
    if (!file_.is_open()) return;
    char buf[320];
    std::snprintf(buf, sizeof(buf),
        "=== Session Ended: %s | calls=%llu fallbacks=%llu draws=%llu flips=%llu cd_sec=%llu xa=%llu kon=%llu underruns=%llu snaps=%u max_depth=%u PC=0x%08X ===",
        reason.c_str(),
        static_cast<unsigned long long>(rt.dispatch_calls()),
        static_cast<unsigned long long>(rt.fallback_calls()),
        static_cast<unsigned long long>(rt.memory().gpu().draw_calls()),
        static_cast<unsigned long long>(rt.memory().gpu().display_flips()),
        static_cast<unsigned long long>(rt.memory().cdrom().sectors_read()),
        static_cast<unsigned long long>(rt.memory().cdrom().xa_sectors_decoded()),
        static_cast<unsigned long long>(rt.memory().spu().key_on_count()),
        static_cast<unsigned long long>(rt.memory().spu().cd_underruns()),
        snap_count_, rt.max_call_depth(), ctx.pc);
    log_line(buf);
    file_.close();
}

} // namespace spyro3::runtime

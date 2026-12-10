#pragma once

#include "common/types.hpp"
#include "runtime/progress_watch.hpp"
#include "runtime/renderer_d3d11.hpp"
#include "runtime/sio0.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace spyro3::runtime {

class Runtime;
struct CpuContext;

struct QaLevelMeta {
    u32 id = 0;
    const char* name = "";
    const char* category = ""; // homeworld, level, speedway, companion, boss, sparx, bonus, cutscene
};

struct QaConfig {
    bool enabled = false;
    std::vector<u32> level_ids;
    std::filesystem::path out_dir = "qa_out";
    std::filesystem::path script_path;
    u64 play_frames = 240;     // Active gameplay frames per level (60Hz VBlanks; 240 = 4s)
    u64 load_timeout = 2400;   // Max VBlanks waiting for a level/cutscene load
    u64 boot_timeout = 6000;   // Max VBlanks waiting for initial boot -> Sunrise Spring
    bool test_pause = true;
    bool test_atlas = false;   // Also test opening & closing the Atlas (Select)
    bool capture_hd = false;   // Initialize headless Direct3D 11 and capture HD screenshots alongside SW
    bool widescreen = false;   // Enable 16:9 widescreen GTE + D3D11 projection during QA
    bool test_memcard = false; // Attach isolated QA Memory Card and verify save/reload round-trip
    bool dump_ram = false;     // Hidden: save 2 MB main RAM next to each gameplay screenshot (lvl_XX_ram.bin)
    bool boot_load_save = false; // Boot by choosing Load Game on Title Screen (for MemCard reload verification)
};

// Scripted QA command (used when --qa-script <file> is provided).
struct QaScriptCmd {
    enum class Kind {
        Warp,
        WarpCutscene,
        WaitGameplay,
        Input,
        Snap,
        PauseTest,
        AtlasTest,
        CheckMoved,
    };
    Kind kind = Kind::Input;
    u32 arg_u32 = 0;
    u64 frames = 0;
    PadState pad{};
    std::string label;
};

// Headless automated playtest & bug-telemetry runner for Spyro 3 (SCUS_944.67 NTSC-U v1.1).
class QaRunner {
public:
    static const std::vector<QaLevelMeta>& all_levels();
    static const QaLevelMeta* find_level(u32 level_id);
    static std::vector<u32> parse_level_spec(const std::string& spec);

    bool init(const QaConfig& cfg);
    void on_vblank(Runtime& rt, CpuContext& ctx);
    void finish(Runtime& rt, CpuContext& ctx);
    void log_crash(u32 exception_code, Runtime& rt, CpuContext& ctx);

    bool is_active() const { return active_; }
    const std::filesystem::path& out_dir() const { return cfg_.out_dir; }
    bool hd_ready() const { return hd_renderer_.is_ready(); }

private:
    enum class Phase {
        BootToGameplay,
        TriggerWarp,
        WaitLevelLoad,
        PlaytestLevel,
        PlaytestCutscene,
        ScriptExec,
        Done,
    };

    struct CounterSnap {
        u64 vblanks = 0;
        u64 dispatch_calls = 0;
        u64 fallback_calls = 0;
        u64 draw_calls = 0;
        u64 display_flips = 0;
        u64 vram_uploads = 0;
        u64 cd_sectors = 0;
        u64 xa_decoded = 0;
        u64 spu_kon = 0;
        u64 spu_underruns = 0;
        u64 spu_non_zero = 0;
        u64 spu_cd_frames = 0;
        u64 bios_calls = 0;
        std::chrono::steady_clock::time_point wall{};
    };

    struct LevelResult {
        u32 level_id = 0;
        std::string level_name;
        std::string category;
        bool load_ok = false;
        std::string status = "pending"; // ok, load_timeout, stuck_gs, crash
        u64 load_vblanks = 0;
        double load_wall_ms = 0.0;
        u64 play_vblanks = 0;
        double play_wall_ms = 0.0;
        u32 final_gs = 0;
        u32 final_level_id = 0;
        u32 disp_w = 0;
        u32 disp_h = 0;

        // Deltas during active gameplay/cutscene test
        u64 play_draws = 0;
        u64 play_flips = 0;
        u64 play_vram_uploads = 0;
        u64 play_cd_sectors = 0;
        u64 play_xa_decoded = 0;
        u64 play_spu_kon = 0;
        u64 play_spu_underruns = 0;
        u64 play_spu_non_zero = 0;
        u64 play_fallbacks = 0;
        u64 play_dispatch_calls = 0;
        u64 load_fallbacks = 0;
        u64 load_spu_underruns = 0;
        u64 max_freeze_vblanks = 0;

        // Direct3D 11 HD telemetry
        bool hd_captured = false;
        u32 hd_prims = 0;
        u32 hd_batches = 0;

        // Spyro movement telemetry
        s32 start_x = 0, start_y = 0, start_z = 0;
        s32 end_x = 0, end_y = 0, end_z = 0;
        double max_displacement = 0.0;

        // "Wait for control" checkpoints before movement, the pause test and the Atlas test: NPC dialogue
        // and cutscenes are advanced until the game state stays at 0 (gameplay).
        u64 control_wait_vblanks = 0; // VBlanks spent getting control before movement started
        u32 dialogue_advances = 0;    // Cross / Triangle / Start presses used to get control back
        bool control_ok = true;       // false if a checkpoint timed out without control
        u32 move_retries = 0;         // movement redone because Spyro did not move (in-engine scene)
        u32 pause_retries = 0;        // pause test redone because Start did not open the pause menu
        u32 atlas_retries = 0;        // Atlas test redone because Select did not open the Atlas
        bool game_over = false;       // the Game Over screen appeared during the test

        // Pause menu test
        bool pause_tested = false;
        bool pause_entered = false;
        bool pause_resumed = false;

        // Atlas test
        bool atlas_tested = false;
        bool atlas_entered = false;
        bool atlas_closed = false;
        u32 atlas_gs = 0;

        // Captured screenshots (relative to out_dir)
        std::string spawn_bmp;
        std::string spawn_hd_bmp;
        std::string action_bmp;
        std::string action_hd_bmp;
        std::string pause_bmp;
        std::string atlas_bmp;
        std::string error_bmp;
        std::string notes;
    };

    static CounterSnap take_counters(const Runtime& rt, u64 vb);
    static std::string json_escape(const std::string& s);
    static void read_spyro_pos(Runtime& rt, s32& x, s32& y, s32& z);
    static bool load_script_file(const std::filesystem::path& path, std::vector<QaScriptCmd>& out);
    static u16 parse_buttons_csv(const std::string& csv);

    void trigger_native_level_warp(Runtime& rt, CpuContext& ctx, u32 level_id, bool is_cutscene);
    bool capture_hd_frame(Runtime& rt, const std::string& fname, u32* out_prims = nullptr, u32* out_batches = nullptr);
    void emit_event_line(const std::string& json_line);
    void emit_level_result(const LevelResult& r);
    void emit_memcard_result(const Runtime& rt);
    void write_summary_json(const Runtime& rt);
    void advance_to_next_level(Runtime& rt, CpuContext& ctx);
    void step_script_mode(Runtime& rt, CpuContext& ctx);

    QaConfig cfg_{};
    bool active_ = false;
    Phase phase_ = Phase::BootToGameplay;
    RendererD3D11 hd_renderer_;

    std::ofstream events_file_;
    std::array<s16, 735 * 2> audio_buf_{};

    u64 total_vb_ = 0;
    u64 phase_vb_ = 0;
    u64 stable_gs0_vb_ = 0;
    bool captured_title_bmp_ = false;
    u64 boot_vblanks_ = 0;
    double boot_wall_ms_ = 0.0;
    std::chrono::steady_clock::time_point run_start_{};

    std::size_t cur_level_idx_ = 0;
    u32 cur_target_level_ = 10;
    bool cur_is_cutscene_ = false;
    bool cur_warp_dispatched_ = false;
    CounterSnap load_start_{};
    CounterSnap play_start_{};
    LevelResult cur_result_{};
    u64 last_flips_seen_ = 0;
    u64 cur_freeze_streak_ = 0;
    u64 play_f_ = 0;          // playtest frame counter (does not run while waiting for control)
    u32 settled_upto_ = 0;    // last "wait for control" checkpoint passed (1 movement, 2 pause, 3 Atlas)
    u64 settle_vb_ = 0;
    u64 settle_stable_ = 0;

    std::vector<LevelResult> results_;
    ProgressWatch progress_watch_;
    u32 progress_changes_ = 0;
    u32 progress_warnings_ = 0;

    // Script mode state
    std::vector<QaScriptCmd> script_cmds_;
    std::size_t script_idx_ = 0;
    u64 script_cmd_vb_ = 0;
    s32 script_ref_x_ = 0, script_ref_y_ = 0, script_ref_z_ = 0;
    bool script_has_ref_pos_ = false;
};

} // namespace spyro3::runtime

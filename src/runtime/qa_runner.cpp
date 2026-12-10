#include "runtime/qa_runner.hpp"
#include "runtime/playtest_logger.hpp"
#include "runtime/runtime.hpp"
#include "runtime/screen_mode.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace spyro3::runtime {

namespace {

// Verified Spyro: Year of the Dragon (NTSC-U v1.1 / SCUS_944.67) RAM addresses.
constexpr u32 kAddrGameState      = 0x8006E424u; // 0=gameplay, 1=dialogue, 4=paused, 5=loading, 6=cutscene, 11=title
constexpr u32 kAddrTitleMenuState = 0x8007F2DCu; // low byte: 1=Press Start, 4=New/Load menu, >=2 confirm
constexpr u32 kAddrLoadState      = 0x8006FCA8u; // ld_st
constexpr u32 kAddrLevelLoadStage = 0x8006C5F8u; // lvl_st (-1 when complete)
constexpr u32 kAddrCurrentLevelId = 0x8006C69Cu; // 10..50 levels, 61..80 cutscenes
constexpr u32 kAddrLives          = 0x8006C864u; // lives counter shown on the HUD (max 99)
constexpr u32 kGameStateGameOver  = 9u;          // "GAME OVER / Press Start" screen
constexpr u32 kQaMinLives         = 4u;
constexpr u32 kAddrSpyroPosX      = 0x80070408u; // s32 fixed-point X
constexpr u32 kAddrSpyroPosY      = 0x8007040Cu; // s32 fixed-point Y
constexpr u32 kAddrSpyroPosZ      = 0x80070410u; // s32 fixed-point Z
constexpr u32 kAddrLoadLevelFn    = 0x8005854Cu; // Native Insomniac LoadLevel(mode, level_id)
constexpr u32 kAddrVsyncFn        = 0x8005FCCCu; // Psy-Q VSync

// Active-low DualShock button masks
constexpr u16 kBtnSelect   = static_cast<u16>(1u << 0);
constexpr u16 kBtnStart    = static_cast<u16>(1u << 3);
constexpr u16 kBtnUp       = static_cast<u16>(1u << 4);
constexpr u16 kBtnRight    = static_cast<u16>(1u << 5);
constexpr u16 kBtnDown     = static_cast<u16>(1u << 6);
constexpr u16 kBtnLeft     = static_cast<u16>(1u << 7);
constexpr u16 kBtnL2       = static_cast<u16>(1u << 8);
constexpr u16 kBtnR2       = static_cast<u16>(1u << 9);
constexpr u16 kBtnL1       = static_cast<u16>(1u << 10);
constexpr u16 kBtnR1       = static_cast<u16>(1u << 11);
constexpr u16 kBtnTriangle = static_cast<u16>(1u << 12);
constexpr u16 kBtnCircle   = static_cast<u16>(1u << 13);
constexpr u16 kBtnCross    = static_cast<u16>(1u << 14);
constexpr u16 kBtnSquare   = static_cast<u16>(1u << 15);

std::string trim_str(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

std::string upper_str(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

} // namespace

const std::vector<QaLevelMeta>& QaRunner::all_levels() {
    static const std::vector<QaLevelMeta> kLevels = {
        // Sunrise Spring
        {10, "Sunrise Spring Home",    "homeworld"},
        {11, "Sunny Villa",            "level"},
        {12, "Cloud Spires",           "level"},
        {13, "Molten Crater",          "level"},
        {14, "Seashell Shore",         "level"},
        {15, "Mushroom Speedway",      "speedway"},
        {16, "Sheila's Alp",           "companion"},
        {17, "Buzz's Dungeon",         "boss"},
        {18, "Crawdad Farm",           "sparx"},
        // Midday Garden
        {20, "Midday Garden Home",     "homeworld"},
        {21, "Icy Peak",               "level"},
        {22, "Enchanted Towers",       "level"},
        {23, "Spooky Swamp",           "level"},
        {24, "Bamboo Terrace",         "level"},
        {25, "Country Speedway",       "speedway"},
        {26, "Sgt. Byrd's Base",       "companion"},
        {27, "Spike's Arena",          "boss"},
        {28, "Spider Town",            "sparx"},
        // Evening Lake
        {30, "Evening Lake Home",      "homeworld"},
        {31, "Frozen Altars",          "level"},
        {32, "Lost Fleet",             "level"},
        {33, "Fireworks Factory",      "level"},
        {34, "Charmed Ridge",          "level"},
        {35, "Honey Speedway",         "speedway"},
        {36, "Bentley's Outpost",      "companion"},
        {37, "Scorch's Pit",           "boss"},
        {38, "Starfish Reef",          "sparx"},
        // Midnight Mountain
        {40, "Midnight Mountain Home", "homeworld"},
        {41, "Crystal Islands",        "level"},
        {42, "Desert Ruins",           "level"},
        {43, "Haunted Tomb",           "level"},
        {44, "Dino Mines",             "level"},
        {45, "Harbor Speedway",        "speedway"},
        {46, "Agent 9's Lab",          "companion"},
        {47, "Sorceress's Lair",       "boss"},
        {48, "Bugbot Factory",         "sparx"},
        // Bonus
        {50, "Super Bonus Round",      "bonus"},
        // Story Cutscenes (19 active cutscene slots from SCUS_944.67 jump table at 0x8001159C)
        {61, "Cutscene 61 (Intro / Bianca)",      "cutscene"},
        {62, "Cutscene 62 (Sunrise -> Midday)",   "cutscene"},
        {63, "Cutscene 63 (Sorceress / Bianca)",  "cutscene"},
        {64, "Cutscene 64 (Midday -> Evening)",   "cutscene"},
        {65, "Cutscene 65 (Spike Trap)",          "cutscene"},
        {66, "Cutscene 66 (Evening -> Midnight)", "cutscene"},
        {67, "Cutscene 67 (Hunter Captured)",     "cutscene"},
        {68, "Cutscene 68 (Sorceress Finale)",    "cutscene"},
        {69, "Cutscene 69 (Ending Part 1)",       "cutscene"},
        {70, "Cutscene 70 (Ending Part 2)",       "cutscene"},
        {71, "Cutscene 71 (Secret / Epilogue)",   "cutscene"},
        {73, "Cutscene 73 (Story Scene)",         "cutscene"},
        {74, "Cutscene 74 (Story Scene)",         "cutscene"},
        {75, "Cutscene 75 (Story Scene)",         "cutscene"},
        {76, "Cutscene 76 (Story Scene)",         "cutscene"},
        {77, "Cutscene 77 (Story Scene)",         "cutscene"},
        {78, "Cutscene 78 (Story Scene)",         "cutscene"},
        {79, "Cutscene 79 (Story Scene)",         "cutscene"},
        {80, "Cutscene 80 (Story Scene)",         "cutscene"},
    };
    return kLevels;
}

const QaLevelMeta* QaRunner::find_level(u32 level_id) {
    for (const auto& m : all_levels()) {
        if (m.id == level_id) return &m;
    }
    return nullptr;
}

std::vector<u32> QaRunner::parse_level_spec(const std::string& spec) {
    std::vector<u32> out;
    const std::string low = [&]() {
        std::string s = trim_str(spec);
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    }();
    if (low == "all" || low == "full") {
        for (const auto& m : all_levels()) {
            if (std::string(m.category) != "cutscene") out.push_back(m.id);
        }
        return out;
    }
    if (low == "extended" || low == "everything") {
        for (const auto& m : all_levels()) out.push_back(m.id);
        return out;
    }
    if (low == "cutscenes") {
        for (const auto& m : all_levels()) {
            if (std::string(m.category) == "cutscene") out.push_back(m.id);
        }
        return out;
    }
    if (low == "homeworlds") return {10, 20, 30, 40, 50};
    if (low == "smoke")      return {10, 11, 20, 30, 40};
    if (low == "bosses")     return {17, 27, 37, 47};
    if (low == "sunrise")    return {10, 11, 12, 13, 14, 15, 16, 17, 18};
    if (low == "midday")     return {20, 21, 22, 23, 24, 25, 26, 27, 28};
    if (low == "evening")    return {30, 31, 32, 33, 34, 35, 36, 37, 38};
    if (low == "midnight")   return {40, 41, 42, 43, 44, 45, 46, 47, 48, 50};

    std::stringstream ss(spec);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        tok = trim_str(tok);
        if (tok.empty()) continue;
        try {
            out.push_back(static_cast<u32>(std::stoul(tok)));
        } catch (...) {}
    }
    return out;
}

u16 QaRunner::parse_buttons_csv(const std::string& csv) {
    u16 mask = 0xFFFFu;
    const std::string u = upper_str(trim_str(csv));
    if (u.empty() || u == "NONE" || u == "-") return mask;

    std::stringstream ss(u);
    std::string tok;
    while (std::getline(ss, tok, '+')) {
        std::stringstream ss2(tok);
        std::string sub;
        while (std::getline(ss2, sub, ',')) {
            sub = trim_str(sub);
            if (sub == "SELECT")        mask &= static_cast<u16>(~kBtnSelect);
            else if (sub == "START")    mask &= static_cast<u16>(~kBtnStart);
            else if (sub == "UP")       mask &= static_cast<u16>(~kBtnUp);
            else if (sub == "RIGHT")    mask &= static_cast<u16>(~kBtnRight);
            else if (sub == "DOWN")     mask &= static_cast<u16>(~kBtnDown);
            else if (sub == "LEFT")     mask &= static_cast<u16>(~kBtnLeft);
            else if (sub == "L2")       mask &= static_cast<u16>(~kBtnL2);
            else if (sub == "R2")       mask &= static_cast<u16>(~kBtnR2);
            else if (sub == "L1")       mask &= static_cast<u16>(~kBtnL1);
            else if (sub == "R1")       mask &= static_cast<u16>(~kBtnR1);
            else if (sub == "TRIANGLE") mask &= static_cast<u16>(~kBtnTriangle);
            else if (sub == "CIRCLE")   mask &= static_cast<u16>(~kBtnCircle);
            else if (sub == "CROSS")    mask &= static_cast<u16>(~kBtnCross);
            else if (sub == "SQUARE")   mask &= static_cast<u16>(~kBtnSquare);
        }
    }
    return mask;
}

bool QaRunner::load_script_file(const std::filesystem::path& path, std::vector<QaScriptCmd>& out) {
    out.clear();
    std::ifstream f(path);
    if (!f.is_open()) return false;
    std::string line;
    while (std::getline(f, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        line = trim_str(line);
        if (line.empty()) continue;

        std::istringstream iss(line);
        std::string op;
        iss >> op;
        op = upper_str(op);

        QaScriptCmd cmd{};
        if (op == "WARP") {
            cmd.kind = QaScriptCmd::Kind::Warp;
            iss >> cmd.arg_u32;
            out.push_back(cmd);
        } else if (op == "WARP_CUTSCENE") {
            cmd.kind = QaScriptCmd::Kind::WarpCutscene;
            iss >> cmd.arg_u32;
            out.push_back(cmd);
        } else if (op == "WAIT_GAMEPLAY") {
            cmd.kind = QaScriptCmd::Kind::WaitGameplay;
            cmd.frames = 2400;
            iss >> cmd.frames;
            out.push_back(cmd);
        } else if (op == "INPUT") {
            cmd.kind = QaScriptCmd::Kind::Input;
            std::string btns = "NONE";
            int lx = 128, ly = 128, rx = 128, ry = 128;
            iss >> cmd.frames >> btns;
            if (iss >> lx >> ly) {
                iss >> rx >> ry;
            }
            cmd.pad.buttons = parse_buttons_csv(btns);
            cmd.pad.lx = static_cast<u8>(std::clamp(lx, 0, 255));
            cmd.pad.ly = static_cast<u8>(std::clamp(ly, 0, 255));
            cmd.pad.rx = static_cast<u8>(std::clamp(rx, 0, 255));
            cmd.pad.ry = static_cast<u8>(std::clamp(ry, 0, 255));
            out.push_back(cmd);
        } else if (op == "SNAP") {
            cmd.kind = QaScriptCmd::Kind::Snap;
            iss >> cmd.label;
            if (cmd.label.empty()) cmd.label = "snap";
            out.push_back(cmd);
        } else if (op == "PAUSE_TEST") {
            cmd.kind = QaScriptCmd::Kind::PauseTest;
            cmd.frames = 60;
            out.push_back(cmd);
        } else if (op == "ATLAS_TEST") {
            cmd.kind = QaScriptCmd::Kind::AtlasTest;
            cmd.frames = 70;
            out.push_back(cmd);
        } else if (op == "CHECK_MOVED") {
            cmd.kind = QaScriptCmd::Kind::CheckMoved;
            iss >> cmd.label;
            out.push_back(cmd);
        }
    }
    return !out.empty();
}

std::string QaRunner::json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    return out;
}

QaRunner::CounterSnap QaRunner::take_counters(const Runtime& rt, u64 vb) {
    CounterSnap s{};
    s.vblanks = vb;
    s.dispatch_calls = rt.dispatch_calls();
    s.fallback_calls = rt.fallback_calls();
    s.draw_calls = rt.memory().gpu().draw_calls();
    s.display_flips = rt.memory().gpu().display_flips();
    s.vram_uploads = rt.memory().gpu().vram_uploads();
    s.cd_sectors = rt.memory().cdrom().sectors_read();
    s.xa_decoded = rt.memory().cdrom().xa_sectors_decoded();
    s.spu_kon = rt.memory().spu().key_on_count();
    s.spu_underruns = rt.memory().spu().cd_underruns();
    s.spu_non_zero = rt.memory().spu().non_zero_samples();
    s.spu_cd_frames = rt.memory().spu().cd_frames_pushed();
    s.bios_calls = rt.bios().call_count();
    s.wall = std::chrono::steady_clock::now();
    return s;
}

void QaRunner::read_spyro_pos(Runtime& rt, s32& x, s32& y, s32& z) {
    x = static_cast<s32>(rt.memory().read32(kAddrSpyroPosX));
    y = static_cast<s32>(rt.memory().read32(kAddrSpyroPosY));
    z = static_cast<s32>(rt.memory().read32(kAddrSpyroPosZ));
}

bool QaRunner::init(const QaConfig& cfg) {
    cfg_ = cfg;
    if (!cfg_.enabled) return false;

    std::error_code ec;
    std::filesystem::create_directories(cfg_.out_dir, ec);

    if (!cfg_.script_path.empty()) {
        if (!load_script_file(cfg_.script_path, script_cmds_)) {
            std::fprintf(stderr, "[QA ERROR] Failed to load QA script: %s\n", cfg_.script_path.string().c_str());
            return false;
        }
    } else if (cfg_.level_ids.empty()) {
        cfg_.level_ids = {10};
    }

    if (cfg_.capture_hd) {
        const int hd_w = cfg_.widescreen ? 960 : 720;
        const int hd_h = 540;
        if (hd_renderer_.init_headless(hd_w, hd_h)) {
            std::printf("[QA] Headless Direct3D 11 HD ready (%dx%d, %s, aspect=%s)\n",
                hd_w, hd_h, hd_renderer_.adapter_name().c_str(), cfg_.widescreen ? "16:9" : "4:3");
        } else {
            std::fprintf(stderr, "[QA WARN] Failed to initialize headless Direct3D 11; continuing SW-only.\n");
        }
    }

    events_file_.open(cfg_.out_dir / "qa_events.jsonl", std::ios::out | std::ios::trunc);
    if (!events_file_.is_open()) {
        std::fprintf(stderr, "[QA ERROR] Failed to open %s\n", (cfg_.out_dir / "qa_events.jsonl").string().c_str());
        return false;
    }

    active_ = true;
    phase_ = Phase::BootToGameplay;
    total_vb_ = 0;
    phase_vb_ = 0;
    stable_gs0_vb_ = 0;
    captured_title_bmp_ = false;
    cur_level_idx_ = 0;
    cur_warp_dispatched_ = false;
    results_.clear();
    run_start_ = std::chrono::steady_clock::now();

    std::ostringstream oss;
    oss << "{\"event\":\"start\",\"mode\":\"" << (cfg_.script_path.empty() ? "levels" : "script")
        << "\",\"level_count\":" << cfg_.level_ids.size()
        << ",\"play_frames\":" << cfg_.play_frames
        << ",\"load_timeout\":" << cfg_.load_timeout
        << ",\"hd_enabled\":" << (hd_renderer_.is_ready() ? "true" : "false")
        << ",\"hd_adapter\":\"" << json_escape(hd_renderer_.adapter_name()) << "\""
        << ",\"widescreen\":" << (cfg_.widescreen ? "true" : "false")
        << ",\"test_atlas\":" << (cfg_.test_atlas ? "true" : "false")
        << ",\"test_memcard\":" << (cfg_.test_memcard ? "true" : "false")
        << ",\"boot_load_save\":" << (cfg_.boot_load_save ? "true" : "false")
        << "}";
    emit_event_line(oss.str());
    return true;
}

bool QaRunner::capture_hd_frame(Runtime& rt, const std::string& fname, u32* out_prims, u32* out_batches) {
    if (!hd_renderer_.is_ready()) return false;
    const std::filesystem::path full = cfg_.out_dir / fname;
    hd_renderer_.set_edge_mask(edge_mask_for(rt));
    hd_renderer_.render(rt.memory().gpu(), true, cfg_.widescreen && !is_full_screen_2d(rt), false, &full);
    if (out_prims) *out_prims = hd_renderer_.last_prim_count();
    if (out_batches) *out_batches = hd_renderer_.last_batch_count();
    return std::filesystem::exists(full);
}

void QaRunner::emit_event_line(const std::string& json_line) {
    if (events_file_.is_open()) {
        events_file_ << json_line << "\n";
        events_file_.flush();
    }
}

void QaRunner::emit_memcard_result(const Runtime& rt) {
    if (!rt.bios().memcard_slot1_inserted()) return;
    const auto files = rt.bios().memcard_slot1().list_files("*");
    std::ostringstream oss;
    oss << "{\"event\":\"memcard_result\""
        << ",\"boot_load_save\":" << (cfg_.boot_load_save ? "true" : "false")
        << ",\"file_count\":" << files.size()
        << ",\"sectors_read\":" << rt.bios().memcard_slot1().sectors_read()
        << ",\"sectors_written\":" << rt.bios().memcard_slot1().sectors_written()
        << ",\"files\":[";
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"name\":\"" << json_escape(files[i].name)
            << "\",\"head_block\":" << files[i].head_block
            << ",\"size\":" << files[i].size << "}";
    }
    oss << "]}";
    emit_event_line(oss.str());
}

void QaRunner::emit_level_result(const LevelResult& r) {
    std::ostringstream oss;
    oss << "{"
        << "\"event\":\"level_result\","
        << "\"level_id\":" << r.level_id << ","
        << "\"level_name\":\"" << json_escape(r.level_name) << "\","
        << "\"category\":\"" << json_escape(r.category) << "\","
        << "\"load_ok\":" << (r.load_ok ? "true" : "false") << ","
        << "\"status\":\"" << json_escape(r.status) << "\","
        << "\"load_vblanks\":" << r.load_vblanks << ","
        << "\"load_wall_ms\":" << r.load_wall_ms << ","
        << "\"play_vblanks\":" << r.play_vblanks << ","
        << "\"play_wall_ms\":" << r.play_wall_ms << ","
        << "\"final_gs\":" << r.final_gs << ","
        << "\"final_level_id\":" << r.final_level_id << ","
        << "\"disp_w\":" << r.disp_w << ","
        << "\"disp_h\":" << r.disp_h << ","
        << "\"play_draws\":" << r.play_draws << ","
        << "\"play_flips\":" << r.play_flips << ","
        << "\"play_vram_uploads\":" << r.play_vram_uploads << ","
        << "\"play_cd_sectors\":" << r.play_cd_sectors << ","
        << "\"play_xa_decoded\":" << r.play_xa_decoded << ","
        << "\"play_spu_kon\":" << r.play_spu_kon << ","
        << "\"play_spu_underruns\":" << r.play_spu_underruns << ","
        << "\"play_spu_non_zero\":" << r.play_spu_non_zero << ","
        << "\"play_fallbacks\":" << r.play_fallbacks << ","
        << "\"play_dispatch_calls\":" << r.play_dispatch_calls << ","
        << "\"load_fallbacks\":" << r.load_fallbacks << ","
        << "\"load_spu_underruns\":" << r.load_spu_underruns << ","
        << "\"max_freeze_vblanks\":" << r.max_freeze_vblanks << ","
        << "\"hd_captured\":" << (r.hd_captured ? "true" : "false") << ","
        << "\"hd_prims\":" << r.hd_prims << ","
        << "\"hd_batches\":" << r.hd_batches << ","
        << "\"start_pos\":[" << r.start_x << "," << r.start_y << "," << r.start_z << "],"
        << "\"end_pos\":[" << r.end_x << "," << r.end_y << "," << r.end_z << "],"
        << "\"max_displacement\":" << r.max_displacement << ","
        << "\"control_ok\":" << (r.control_ok ? "true" : "false") << ","
        << "\"control_wait_vblanks\":" << r.control_wait_vblanks << ","
        << "\"dialogue_advances\":" << r.dialogue_advances << ","
        << "\"move_retries\":" << r.move_retries << ","
        << "\"pause_retries\":" << r.pause_retries << ","
        << "\"atlas_retries\":" << r.atlas_retries << ","
        << "\"game_over\":" << (r.game_over ? "true" : "false") << ","
        << "\"pause_tested\":" << (r.pause_tested ? "true" : "false") << ","
        << "\"pause_entered\":" << (r.pause_entered ? "true" : "false") << ","
        << "\"pause_resumed\":" << (r.pause_resumed ? "true" : "false") << ","
        << "\"atlas_tested\":" << (r.atlas_tested ? "true" : "false") << ","
        << "\"atlas_entered\":" << (r.atlas_entered ? "true" : "false") << ","
        << "\"atlas_closed\":" << (r.atlas_closed ? "true" : "false") << ","
        << "\"atlas_gs\":" << r.atlas_gs << ","
        << "\"spawn_bmp\":\"" << json_escape(r.spawn_bmp) << "\","
        << "\"spawn_hd_bmp\":\"" << json_escape(r.spawn_hd_bmp) << "\","
        << "\"action_bmp\":\"" << json_escape(r.action_bmp) << "\","
        << "\"action_hd_bmp\":\"" << json_escape(r.action_hd_bmp) << "\","
        << "\"pause_bmp\":\"" << json_escape(r.pause_bmp) << "\","
        << "\"atlas_bmp\":\"" << json_escape(r.atlas_bmp) << "\","
        << "\"error_bmp\":\"" << json_escape(r.error_bmp) << "\","
        << "\"notes\":\"" << json_escape(r.notes) << "\""
        << "}";
    emit_event_line(oss.str());
}

void QaRunner::trigger_native_level_warp(Runtime& rt, CpuContext& ctx, u32 level_id, bool is_cutscene) {
    std::printf("[QA vb=%llu] Warping via native LoadLevel(%u, %u)...\n",
        static_cast<unsigned long long>(total_vb_), is_cutscene ? 6u : 0u, level_id);
    std::fflush(stdout);

    // Deaths in earlier levels use up lives. Top them up so a Game Over in one level never
    // blocks the tests of the next one (the sweep never collects extra lives).
    const u32 lives = rt.memory().read32(kAddrLives);
    if (!is_cutscene && lives < kQaMinLives) {
        rt.memory().write32(kAddrLives, kQaMinLives);
        std::printf("[QA vb=%llu] Lives were %u; set to %u before the warp\n",
            static_cast<unsigned long long>(total_vb_), lives, kQaMinLives);
    }

    // Clear any in-flight cutscene screen-flash/fade overlays so warping mid-cutscene
    // never leaks white/black fade into the next level.
    rt.memory().write32(0x8006C678u, 0u); // Black fade (subtractive overlay)
    rt.memory().write32(0x8006C8A0u, 0u); // White flash (additive overlay)
    rt.memory().write32(0x8006C7B4u, 0u); // Red damage flash
    rt.memory().write32(0x8006E118u, 0u); // Underwater/tint screen flash flag

    const CpuContext saved = ctx;
    ctx.r[29] = (ctx.r[29] - 256u) & ~7u;
    ctx.r[4] = is_cutscene ? 6u : 0u; // mode 0 = normal level, mode 6 = story cutscene
    ctx.r[5] = level_id;
    ctx.r[31] = 0xDEADBEEFu;
    rt.dispatch(ctx, kAddrLoadLevelFn);

    const bool now_halted = ctx.halted;
    const u64 now_insns = ctx.insn_count;
    ctx = saved;
    ctx.halted = now_halted;
    ctx.insn_count = now_insns;
}

void QaRunner::advance_to_next_level(Runtime& rt, CpuContext& ctx) {
    if (cur_level_idx_ >= cfg_.level_ids.size()) {
        phase_ = Phase::Done;
        rt.request_stop(ctx, StopReason::HostRequest);
        return;
    }

    cur_target_level_ = cfg_.level_ids[cur_level_idx_];
    const QaLevelMeta* meta = find_level(cur_target_level_);
    cur_is_cutscene_ = (cur_target_level_ >= 60u) || (meta && std::string(meta->category) == "cutscene");

    cur_result_ = LevelResult{};
    play_f_ = 0;
    settled_upto_ = 0;
    settle_vb_ = 0;
    settle_stable_ = 0;
    cur_result_.level_id = cur_target_level_;
    cur_result_.level_name = meta ? meta->name : ("Level " + std::to_string(cur_target_level_));
    cur_result_.category = meta ? meta->category : (cur_is_cutscene_ ? "cutscene" : "unknown");

    const u32 cur_gs = rt.memory().read32(kAddrGameState);
    const u32 cur_lid = rt.memory().read32(kAddrCurrentLevelId);
    if (!cur_is_cutscene_ && cur_gs == 0 && cur_lid == cur_target_level_ && cur_level_idx_ == 0) {
        cur_result_.load_ok = true;
        cur_result_.load_vblanks = boot_vblanks_;
        cur_result_.load_wall_ms = boot_wall_ms_;
        phase_ = Phase::PlaytestLevel;
        phase_vb_ = 0;
        play_start_ = take_counters(rt, total_vb_);
        last_flips_seen_ = rt.memory().gpu().display_flips();
        cur_freeze_streak_ = 0;
        read_spyro_pos(rt, cur_result_.start_x, cur_result_.start_y, cur_result_.start_z);
        std::printf("[QA vb=%llu] Starting playtest of Level %u (%s) [already loaded at boot]\n",
            static_cast<unsigned long long>(total_vb_), cur_target_level_, cur_result_.level_name.c_str());
        std::fflush(stdout);
    } else {
        phase_ = Phase::TriggerWarp;
        phase_vb_ = 0;
        cur_warp_dispatched_ = false;
    }
}

void QaRunner::on_vblank(Runtime& rt, CpuContext& ctx) {
    if (!active_ || ctx.halted) return;
    ++total_vb_;
    ++phase_vb_;

    // Keep widescreen GTE setting synchronized every VBlank.
    ctx.gte.set_widescreen(cfg_.widescreen && !is_full_screen_2d(rt));

    // Exercise the full SPU/CD-XA mixer every VBlank just like windowed gameplay!
    rt.memory().spu().generate_samples(audio_buf_.data(), 735u);

    const u32 gs = rt.memory().read32(kAddrGameState);
    const u32 cur_lid = rt.memory().read32(kAddrCurrentLevelId);
    const s32 lvl_st = static_cast<s32>(rt.memory().read32(kAddrLevelLoadStage));

    {
        // Total gems / eggs at every level change; [WARN] if either goes down.
        ProgressWatch::Change pc;
        if (progress_watch_.on_vblank(rt, pc)) {
            ++progress_changes_;
            const bool warn = pc.gems_dropped || pc.eggs_dropped || pc.implausible;
            if (warn) ++progress_warnings_;
            for (const auto& line : ProgressWatch::describe(pc)) {
                std::printf("[QA vb=%llu] %s\n", static_cast<unsigned long long>(total_vb_), line.c_str());
            }
            std::fflush(stdout);
            std::ostringstream oss;
            oss << "{\"event\":\"progress\",\"vb\":" << total_vb_ << ",\"from_level\":" << pc.from_level
                << ",\"to_level\":" << pc.to_level << ",\"gems\":" << pc.gems << ",\"eggs\":" << pc.eggs
                << ",\"gems_dropped\":" << (pc.gems_dropped ? "true" : "false")
                << ",\"eggs_dropped\":" << (pc.eggs_dropped ? "true" : "false")
                << ",\"implausible\":" << (pc.implausible ? "true" : "false") << "}";
            emit_event_line(oss.str());
        }
    }

    PadState pad{};

    if (phase_ == Phase::BootToGameplay) {
        if (gs == 11) {
            if (!captured_title_bmp_ && rt.memory().gpu().display_flips() > 40) {
                captured_title_bmp_ = true;
                PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / "boot_title.bmp", edge_mask_for(rt));
                {
                    const auto& g = rt.memory().gpu();
                    std::printf("[QA vb=%llu] Title display: %ux%u at (%u,%u) | GP1(06h) x1=0x%X x2=0x%X | GP1(07h) y1=0x%X y2=0x%X\n",
                        static_cast<unsigned long long>(total_vb_), g.display_width(), g.display_height(), g.display_x(), g.display_y(),
                        g.display_range_x1(), g.display_range_x2(), g.display_range_y1(), g.display_range_y2());
                }
                if (hd_renderer_.is_ready()) {
                    capture_hd_frame(rt, "boot_title_hd.bmp");
                }
            }
            const u32 tms = rt.memory().read32(kAddrTitleMenuState);
            const u8 menu = static_cast<u8>(tms & 0xFFu);
            if (menu == 1 && (total_vb_ % 30) < 6) {
                pad.buttons &= static_cast<u16>(~kBtnStart);
            } else if (menu == 4) {
                if (cfg_.boot_load_save) {
                    // On Title Menu when a save exists, Cross immediately selects Load Game (slot 1)!
                    if ((total_vb_ % 45) >= 15 && (total_vb_ % 45) < 21) {
                        pad.buttons &= static_cast<u16>(~kBtnCross);
                    }
                } else {
                    if ((total_vb_ % 60) >= 10 && (total_vb_ % 60) < 16) {
                        pad.buttons &= static_cast<u16>(~kBtnLeft); // New Game
                    } else if ((total_vb_ % 60) >= 30 && (total_vb_ % 60) < 36) {
                        pad.buttons &= static_cast<u16>(~kBtnCross);
                    }
                }
            } else if (menu >= 2 && (total_vb_ % 40) < 6) {
                pad.buttons &= static_cast<u16>(~kBtnCross);
            }
            stable_gs0_vb_ = 0;
        } else if (gs == 6 || gs == 4) {
            if ((total_vb_ % 45) < 6) {
                pad.buttons &= static_cast<u16>(~(kBtnStart | kBtnCross));
            }
            stable_gs0_vb_ = 0;
        } else if (gs == 0 && cur_lid >= 10) {
            ++stable_gs0_vb_;
            if (stable_gs0_vb_ >= 45) {
                boot_vblanks_ = total_vb_;
                boot_wall_ms_ = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - run_start_).count();
                std::ostringstream oss;
                oss << "{\"event\":\"boot_ok\",\"vblanks\":" << boot_vblanks_
                    << ",\"wall_ms\":" << boot_wall_ms_
                    << ",\"level_id\":" << cur_lid
                    << ",\"boot_load_save\":" << (cfg_.boot_load_save ? "true" : "false")
                    << ",\"title_bmp\":\"" << (captured_title_bmp_ ? "boot_title.bmp" : "") << "\"}";
                emit_event_line(oss.str());
                std::printf("[QA vb=%llu] Boot complete -> Level %u in %.1f ms\n",
                    static_cast<unsigned long long>(total_vb_), cur_lid, boot_wall_ms_);
                std::fflush(stdout);

                if (!cfg_.script_path.empty()) {
                    phase_ = Phase::ScriptExec;
                    script_idx_ = 0;
                    script_cmd_vb_ = 0;
                } else {
                    advance_to_next_level(rt, ctx);
                }
            }
        } else {
            stable_gs0_vb_ = 0;
        }

        if (phase_ == Phase::BootToGameplay && phase_vb_ >= cfg_.boot_timeout) {
            PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / "boot_timeout.bmp", edge_mask_for(rt));
            std::ostringstream oss;
            oss << "{\"event\":\"boot_timeout\",\"vblanks\":" << total_vb_
                << ",\"gs\":" << gs << ",\"level_id\":" << cur_lid
                << ",\"lvl_st\":" << lvl_st << ",\"bmp\":\"boot_timeout.bmp\"}";
            emit_event_line(oss.str());
            std::fprintf(stderr, "[QA FAIL] Boot timeout at vb=%llu (gs=%u lid=%u lvl_st=%d)\n",
                static_cast<unsigned long long>(total_vb_), gs, cur_lid, lvl_st);
            phase_ = Phase::Done;
            rt.request_stop(ctx, StopReason::HostRequest);
        }

        rt.update_pad1_state(pad);
        return;
    }

    if (phase_ == Phase::ScriptExec) {
        step_script_mode(rt, ctx);
        return;
    }

    if (phase_ == Phase::TriggerWarp) {
        // Never invoke LoadLevel(6, next_cutscene) directly from inside a streaming cutscene (gs == 6);
        // skipping the cutscene first lets Spyro 3 cleanly tear down its cutscene overlay & CD callbacks.
        if (gs == 6 && phase_vb_ < 1800) {
            if ((phase_vb_ % 20) < 6) {
                pad.buttons &= static_cast<u16>(~(kBtnStart | kBtnCross));
            }
            rt.update_pad1_state(pad);
            return;
        }
        if (gs == 5 && cur_is_cutscene_ && phase_vb_ < 1800) {
            // Wait for the post-cutscene level load to finish tearing down the cutscene before next warp.
            rt.update_pad1_state(pad);
            return;
        }
        if (!cur_warp_dispatched_ && (rt.last_func_addr() == kAddrVsyncFn || phase_vb_ >= 15)) {
            load_start_ = take_counters(rt, total_vb_);
            cur_warp_dispatched_ = true;
            trigger_native_level_warp(rt, ctx, cur_target_level_, cur_is_cutscene_);
            phase_ = Phase::WaitLevelLoad;
            phase_vb_ = 0;
            stable_gs0_vb_ = 0;
        }
        rt.update_pad1_state(pad);
        return;
    }

    if (phase_ == Phase::WaitLevelLoad) {
        if (cur_is_cutscene_) {
            // For story cutscenes (61..80), wait until load completes (lvl_st == -1) and cutscene plays (gs == 6 or gs == 0).
            if (cur_lid == cur_target_level_ && lvl_st == -1 && (gs == 6 || gs == 0)) {
                ++stable_gs0_vb_;
                if (stable_gs0_vb_ >= 35) {
                    const auto now_snap = take_counters(rt, total_vb_);
                    cur_result_.load_ok = true;
                    cur_result_.load_vblanks = now_snap.vblanks - load_start_.vblanks;
                    cur_result_.load_wall_ms = std::chrono::duration<double, std::milli>(
                        now_snap.wall - load_start_.wall).count();
                    cur_result_.load_fallbacks = now_snap.fallback_calls - load_start_.fallback_calls;
                    cur_result_.load_spu_underruns = now_snap.spu_underruns - load_start_.spu_underruns;

                    phase_ = Phase::PlaytestCutscene;
                    phase_vb_ = 0;
                    play_start_ = now_snap;
                    last_flips_seen_ = rt.memory().gpu().display_flips();
                    cur_freeze_streak_ = 0;
                    std::printf("[QA vb=%llu] Cutscene %u (%s) playing (gs=%u) after %llu vb (%.1f ms)\n",
                        static_cast<unsigned long long>(total_vb_), cur_target_level_,
                        cur_result_.level_name.c_str(), gs,
                        static_cast<unsigned long long>(cur_result_.load_vblanks),
                        cur_result_.load_wall_ms);
                    std::fflush(stdout);
                }
            } else {
                stable_gs0_vb_ = 0;
            }
        } else {
            // Normal levels: skip intro cutscenes (gs=6) and advance NPC dialogue boxes (gs=1).
            if (gs == 6 && (phase_vb_ % 35) < 6) {
                pad.buttons &= static_cast<u16>(~(kBtnStart | kBtnCross));
            } else if (gs == 1) {
                const u64 m = phase_vb_ % 24;
                if (m < 4) pad.buttons &= static_cast<u16>(~kBtnCross);
                else if (m >= 12 && m < 16) pad.buttons &= static_cast<u16>(~kBtnTriangle);
            }

            if (gs == 0 && cur_lid == cur_target_level_) {
                ++stable_gs0_vb_;
                if (stable_gs0_vb_ >= 45) {
                    const auto now_snap = take_counters(rt, total_vb_);
                    cur_result_.load_ok = true;
                    cur_result_.load_vblanks = now_snap.vblanks - load_start_.vblanks;
                    cur_result_.load_wall_ms = std::chrono::duration<double, std::milli>(
                        now_snap.wall - load_start_.wall).count();
                    cur_result_.load_fallbacks = now_snap.fallback_calls - load_start_.fallback_calls;
                    cur_result_.load_spu_underruns = now_snap.spu_underruns - load_start_.spu_underruns;

                    phase_ = Phase::PlaytestLevel;
                    phase_vb_ = 0;
                    play_start_ = now_snap;
                    last_flips_seen_ = rt.memory().gpu().display_flips();
                    cur_freeze_streak_ = 0;
                    read_spyro_pos(rt, cur_result_.start_x, cur_result_.start_y, cur_result_.start_z);
                    std::printf("[QA vb=%llu] Level %u (%s) loaded in %llu vb (%.1f ms) — running playtest...\n",
                        static_cast<unsigned long long>(total_vb_), cur_target_level_,
                        cur_result_.level_name.c_str(),
                        static_cast<unsigned long long>(cur_result_.load_vblanks),
                        cur_result_.load_wall_ms);
                    std::fflush(stdout);
                }
            } else {
                stable_gs0_vb_ = 0;
            }
        }

        if (phase_ == Phase::WaitLevelLoad && phase_vb_ >= cfg_.load_timeout) {
            const auto now_snap = take_counters(rt, total_vb_);
            cur_result_.load_ok = false;
            cur_result_.status = "load_timeout";
            cur_result_.load_vblanks = now_snap.vblanks - load_start_.vblanks;
            cur_result_.load_wall_ms = std::chrono::duration<double, std::milli>(
                now_snap.wall - load_start_.wall).count();
            cur_result_.final_gs = gs;
            cur_result_.final_level_id = cur_lid;
            cur_result_.disp_w = rt.memory().gpu().display_width();
            cur_result_.disp_h = rt.memory().gpu().display_height();
            cur_result_.load_fallbacks = now_snap.fallback_calls - load_start_.fallback_calls;
            cur_result_.load_spu_underruns = now_snap.spu_underruns - load_start_.spu_underruns;

            char fname[64];
            std::snprintf(fname, sizeof(fname), "lvl_%02u_timeout.bmp", cur_target_level_);
            if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                cur_result_.error_bmp = fname;
            }
            cur_result_.notes = "Timed out waiting for level/cutscene ready (final gs=" + std::to_string(gs)
                              + ", cur_lid=" + std::to_string(cur_lid)
                              + ", lvl_st=" + std::to_string(lvl_st) + ")";
            results_.push_back(cur_result_);
            emit_level_result(cur_result_);
            std::fprintf(stderr, "[QA FAIL] Level %u (%s): %s\n",
                cur_target_level_, cur_result_.level_name.c_str(), cur_result_.notes.c_str());

            ++cur_level_idx_;
            advance_to_next_level(rt, ctx);
        }

        rt.update_pad1_state(pad);
        return;
    }

    if (phase_ == Phase::PlaytestCutscene) {
        const u64 f = phase_vb_ - 1;
        const u64 cur_flips = rt.memory().gpu().display_flips();
        if (cur_flips == last_flips_seen_) {
            ++cur_freeze_streak_;
            if (cur_freeze_streak_ > cur_result_.max_freeze_vblanks) {
                cur_result_.max_freeze_vblanks = cur_freeze_streak_;
            }
        } else {
            last_flips_seen_ = cur_flips;
            cur_freeze_streak_ = 0;
        }

        if (f == 20) {
            char fname[64];
            std::snprintf(fname, sizeof(fname), "lvl_%02u_spawn.bmp", cur_target_level_);
            if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                cur_result_.spawn_bmp = fname;
            }
            if (hd_renderer_.is_ready()) {
                char hname[64];
                std::snprintf(hname, sizeof(hname), "lvl_%02u_spawn_hd.bmp", cur_target_level_);
                if (capture_hd_frame(rt, hname, &cur_result_.hd_prims, &cur_result_.hd_batches)) {
                    cur_result_.spawn_hd_bmp = hname;
                    cur_result_.hd_captured = true;
                }
            }
        }

        const u64 cutscene_frames = std::min<u64>(cfg_.play_frames, 180u);
        if (f == cutscene_frames - 10) {
            char fname[64];
            std::snprintf(fname, sizeof(fname), "lvl_%02u_action.bmp", cur_target_level_);
            if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                cur_result_.action_bmp = fname;
            }
            if (hd_renderer_.is_ready()) {
                char hname[64];
                std::snprintf(hname, sizeof(hname), "lvl_%02u_action_hd.bmp", cur_target_level_);
                if (capture_hd_frame(rt, hname)) {
                    cur_result_.action_hd_bmp = hname;
                }
            }
        }

        rt.update_pad1_state(pad);

        if (phase_vb_ >= cutscene_frames) {
            const auto end_snap = take_counters(rt, total_vb_);
            cur_result_.status = "ok";
            cur_result_.play_vblanks = end_snap.vblanks - play_start_.vblanks;
            cur_result_.play_wall_ms = std::chrono::duration<double, std::milli>(
                end_snap.wall - play_start_.wall).count();
            cur_result_.final_gs = gs;
            cur_result_.final_level_id = cur_lid;
            cur_result_.disp_w = rt.memory().gpu().display_width();
            cur_result_.disp_h = rt.memory().gpu().display_height();
            cur_result_.play_draws = end_snap.draw_calls - play_start_.draw_calls;
            cur_result_.play_flips = end_snap.display_flips - play_start_.display_flips;
            cur_result_.play_vram_uploads = end_snap.vram_uploads - play_start_.vram_uploads;
            cur_result_.play_cd_sectors = end_snap.cd_sectors - play_start_.cd_sectors;
            cur_result_.play_xa_decoded = end_snap.xa_decoded - play_start_.xa_decoded;
            cur_result_.play_spu_kon = end_snap.spu_kon - play_start_.spu_kon;
            cur_result_.play_spu_underruns = end_snap.spu_underruns - play_start_.spu_underruns;
            cur_result_.play_spu_non_zero = end_snap.spu_non_zero - play_start_.spu_non_zero;
            cur_result_.play_fallbacks = end_snap.fallback_calls - play_start_.fallback_calls;
            cur_result_.play_dispatch_calls = end_snap.dispatch_calls - play_start_.dispatch_calls;

            results_.push_back(cur_result_);
            emit_level_result(cur_result_);
            std::printf("[QA vb=%llu] Cutscene %u DONE | flips=%llu draws=%llu hd_prims=%u underruns=%llu\n",
                static_cast<unsigned long long>(total_vb_), cur_result_.level_id,
                static_cast<unsigned long long>(cur_result_.play_flips),
                static_cast<unsigned long long>(cur_result_.play_draws),
                cur_result_.hd_prims,
                static_cast<unsigned long long>(cur_result_.play_spu_underruns));
            std::fflush(stdout);

            ++cur_level_idx_;
            advance_to_next_level(rt, ctx);
        }
        return;
    }

    if (phase_ == Phase::PlaytestLevel) {
        const u64 pause_budget = cfg_.test_pause ? 60u : 0u;
        const u64 atlas_budget = cfg_.test_atlas ? 340u : 0u;
        const u64 total_frames = cfg_.play_frames + atlas_budget;
        u64 move_end = (cfg_.play_frames > pause_budget + 10u) ? (cfg_.play_frames - pause_budget) : cfg_.play_frames;
        if (move_end >= total_frames) move_end = total_frames - 1; // keep the action capture inside the test
        const u64 pause_end = move_end + pause_budget;

        const u64 cur_flips = rt.memory().gpu().display_flips();
        if (cur_flips == last_flips_seen_) {
            ++cur_freeze_streak_;
            if (cur_freeze_streak_ > cur_result_.max_freeze_vblanks) {
                cur_result_.max_freeze_vblanks = cur_freeze_streak_;
            }
        } else {
            last_flips_seen_ = cur_flips;
            cur_freeze_streak_ = 0;
        }

        // "Wait for control" before movement (1), the pause test (2) and the Atlas test (3). Several levels
        // open an NPC dialogue (gs=1) or a short cutscene (gs=6) right after loading; pressing Start then
        // does nothing, so the old fixed script reported pause/Atlas 0/0 there. Advance the dialogue until
        // gs stays 0, then run the scripted test. The playtest frame counter does not run meanwhile.
        {
            u32 checkpoint = 0;
            if (play_f_ == 0) checkpoint = 1;
            else if (cfg_.test_pause && play_f_ == move_end + 1) checkpoint = 2;
            else if (cfg_.test_atlas && play_f_ == pause_end) checkpoint = 3;
            if (checkpoint > settled_upto_) {
                // 3 s at level start; 0.5 s before pause/Atlas, growing by 1.5 s per retry so a dialogue
                // that is about to open (it blocks Start while gs is still 0) has time to appear.
                const u32 tries = (checkpoint == 2) ? cur_result_.pause_retries
                                : (checkpoint == 3) ? cur_result_.atlas_retries : 0u;
                const u64 need_stable = (checkpoint == 1) ? 180u : (30u + 90u * tries);
                constexpr u64 kSettleTimeout = 2400u;                     // 40 s per checkpoint
                ++settle_vb_;
                if (checkpoint == 1) ++cur_result_.control_wait_vblanks;
                if (gs == 0 && cur_lid == cur_target_level_) {
                    ++settle_stable_;
                } else {
                    settle_stable_ = 0;
                    bool pressed = false;
                    if (gs == 1) { // NPC dialogue: Cross advances the text, Triangle closes it
                        const u64 m = settle_vb_ % 24;
                        if (m < 4) { pad.buttons &= static_cast<u16>(~kBtnCross); pressed = (m == 0); }
                        else if (m >= 12 && m < 16) { pad.buttons &= static_cast<u16>(~kBtnTriangle); pressed = (m == 12); }
                    } else if (gs == 6) { // cutscene: Start / Cross skip
                        if ((settle_vb_ % 35) < 6) { pad.buttons &= static_cast<u16>(~(kBtnStart | kBtnCross)); pressed = (settle_vb_ % 35) == 0; }
                    } else if (gs == 4) { // still paused (menu or Atlas left open): Start resumes
                        if ((settle_vb_ % 40) < 5) { pad.buttons &= static_cast<u16>(~kBtnStart); pressed = (settle_vb_ % 40) == 0; }
                    } else if (gs == kGameStateGameOver) { // lives ran out: the game returns to the homeworld
                        if (!cur_result_.game_over) {
                            cur_result_.game_over = true;
                            if (!cur_result_.notes.empty()) cur_result_.notes += "; ";
                            cur_result_.notes += "Game Over (lives ran out)";
                            std::printf("[QA vb=%llu] Level %u: Game Over screen (lives ran out); pressing Start\n",
                                static_cast<unsigned long long>(total_vb_), cur_target_level_);
                        }
                        if ((settle_vb_ % 40) < 5) { pad.buttons &= static_cast<u16>(~kBtnStart); pressed = (settle_vb_ % 40) == 0; }
                    }
                    if (pressed) ++cur_result_.dialogue_advances;
                }
                if (settle_stable_ >= need_stable || settle_vb_ >= kSettleTimeout) {
                    const bool got = settle_stable_ >= need_stable;
                    static const char* kNames[] = {"", "movement", "pause test", "Atlas test"};
                    if (!got) {
                        cur_result_.control_ok = false;
                        if (!cur_result_.notes.empty()) cur_result_.notes += "; ";
                        cur_result_.notes += std::string("no player control before ") + kNames[checkpoint] +
                                             " (gs=" + std::to_string(gs) + " level=" + std::to_string(cur_lid) + ")";
                        // Keep a picture of whatever is blocking control for diagnosis.
                        char fname[64];
                        std::snprintf(fname, sizeof(fname), "lvl_%02u_nocontrol_%u.bmp", cur_target_level_, checkpoint);
                        PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt));
                    }
                    if (checkpoint == 1) {
                        read_spyro_pos(rt, cur_result_.start_x, cur_result_.start_y, cur_result_.start_z);
                        cur_result_.max_displacement = 0.0;
                    }
                    if (checkpoint == 1 || !got) {
                        std::printf("[QA vb=%llu] Level %u: %s before %s after %llu vb (%u dialogue/cutscene presses)\n",
                            static_cast<unsigned long long>(total_vb_), cur_target_level_,
                            got ? "player has control" : "NO player control", kNames[checkpoint],
                            static_cast<unsigned long long>(settle_vb_), cur_result_.dialogue_advances);
                        std::fflush(stdout);
                    }
                    settled_upto_ = checkpoint;
                    settle_vb_ = 0;
                    settle_stable_ = 0;
                }
                rt.update_pad1_state(pad);
                return;
            }
        }
        const u64 f = play_f_++;
        // Redo a test whose effect did not happen (dialogue or an in-engine scene started at the wrong
        // moment): go back to its "wait for control" checkpoint and run it again.
        auto retry_from = [&](u64 frame, u32 settled, const char* what, u32 attempt) {
            play_f_ = frame;
            settled_upto_ = settled;
            settle_vb_ = 0;
            settle_stable_ = 0;
            std::printf("[QA vb=%llu] Level %u: %s (gs=%u); waiting for control and retrying (%u)\n",
                static_cast<unsigned long long>(total_vb_), cur_target_level_, what, gs, attempt);
            std::fflush(stdout);
            rt.update_pad1_state(pad);
        };

        if (gs == 0) {
            s32 px = 0, py = 0, pz = 0;
            read_spyro_pos(rt, px, py, pz);
            const double dx = static_cast<double>(px - cur_result_.start_x);
            const double dy = static_cast<double>(py - cur_result_.start_y);
            const double dz = static_cast<double>(pz - cur_result_.start_z);
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > cur_result_.max_displacement) {
                cur_result_.max_displacement = dist;
            }
            cur_result_.end_x = px;
            cur_result_.end_y = py;
            cur_result_.end_z = pz;
        }

        // Capture SW + HD spawn frames at f == 0
        if (f == 0) {
            char fname[64];
            std::snprintf(fname, sizeof(fname), "lvl_%02u_spawn.bmp", cur_target_level_);
            if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                cur_result_.spawn_bmp = fname;
            }
            if (hd_renderer_.is_ready()) {
                char hname[64];
                std::snprintf(hname, sizeof(hname), "lvl_%02u_spawn_hd.bmp", cur_target_level_);
                if (capture_hd_frame(rt, hname, &cur_result_.hd_prims, &cur_result_.hd_batches)) {
                    cur_result_.spawn_hd_bmp = hname;
                    cur_result_.hd_captured = true;
                }
            }
        }

        if (f < move_end) {
            const u64 phase_slot = (f * 4) / std::max<u64>(1, move_end);
            if (cur_result_.category == "speedway") {
                // In Spyro speedways, Up pitches down into water; pitch slightly up + bank left/right + flame.
                if (phase_slot == 0) {
                    pad.buttons &= static_cast<u16>(~kBtnDown);
                    pad.ly = 0xE0;
                } else if (phase_slot == 1) {
                    pad.buttons &= static_cast<u16>(~(kBtnRight | kBtnCircle));
                    pad.lx = 0xE8;
                    pad.ly = 0xA8;
                } else if (phase_slot == 2) {
                    pad.buttons &= static_cast<u16>(~kBtnLeft);
                    pad.lx = 0x18;
                    pad.ly = 0xA8;
                } else {
                    pad.buttons &= static_cast<u16>(~kBtnDown);
                    pad.ly = 0xC0;
                }
            } else if (phase_slot == 0) {
                pad.buttons &= static_cast<u16>(~kBtnUp);
                pad.ly = 0x00;
                if ((f % 45) >= 12 && (f % 45) < 24) {
                    pad.buttons &= static_cast<u16>(~kBtnCross);
                } else if ((f % 45) >= 28 && (f % 45) < 40) {
                    pad.buttons &= static_cast<u16>(~kBtnCross);
                }
            } else if (phase_slot == 1) {
                pad.buttons &= static_cast<u16>(~(kBtnRight | kBtnSquare));
                pad.lx = 0xFF;
                pad.ly = 0x20;
            } else if (phase_slot == 2) {
                pad.buttons &= static_cast<u16>(~kBtnLeft);
                pad.lx = 0x10;
                pad.ly = 0x20;
                if ((f % 20) < 10) {
                    pad.buttons &= static_cast<u16>(~kBtnCircle);
                }
            } else {
                pad.buttons &= static_cast<u16>(~kBtnUp);
                pad.ly = 0x00;
                if ((f % 30) < 15) pad.buttons &= static_cast<u16>(~kBtnL2);
                else               pad.buttons &= static_cast<u16>(~kBtnR2);
            }

            if (gs == 1 && (f % 16) < 4) {
                pad.buttons &= static_cast<u16>(~kBtnCross);
            }
        } else if (f == move_end) {
            if (cur_result_.max_displacement < 1.0 && cur_result_.move_retries < 2) {
                retry_from(0, 0, "Spyro did not move", ++cur_result_.move_retries);
                return;
            }
            char fname[64];
            std::snprintf(fname, sizeof(fname), "lvl_%02u_action.bmp", cur_target_level_);
            if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                cur_result_.action_bmp = fname;
            }
            {
                const auto& g = rt.memory().gpu();
                std::printf("[QA vb=%llu] Level %u display: %ux%u | GP1(06h) x1=0x%X x2=0x%X | GP1(07h) y1=0x%X y2=0x%X\n",
                    static_cast<unsigned long long>(total_vb_), cur_target_level_, g.display_width(), g.display_height(),
                    g.display_range_x1(), g.display_range_x2(), g.display_range_y1(), g.display_range_y2());
            }
            if (cfg_.dump_ram) {
                char rname[64];
                std::snprintf(rname, sizeof(rname), "lvl_%02u_ram.bin", cur_target_level_);
                std::ofstream rf(cfg_.out_dir / rname, std::ios::binary | std::ios::trunc);
                rf.write(reinterpret_cast<const char*>(rt.memory().ram_ptr()), Memory::kRamSize);
            }
            if (hd_renderer_.is_ready()) {
                char hname[64];
                std::snprintf(hname, sizeof(hname), "lvl_%02u_action_hd.bmp", cur_target_level_);
                if (capture_hd_frame(rt, hname)) {
                    cur_result_.action_hd_bmp = hname;
                }
            }
        } else if (cfg_.test_pause && f < pause_end) {
            cur_result_.pause_tested = true;
            const u64 pf = f - move_end; // 1..59
            if (pf == 29 && !cur_result_.pause_entered && cur_result_.pause_retries < 3) {
                retry_from(move_end + 1, 1, "Start did not open the pause menu", ++cur_result_.pause_retries);
                return;
            }
            if (pf >= 2 && pf <= 6) {
                pad.buttons &= static_cast<u16>(~kBtnStart);
            } else if (pf >= 10 && pf <= 28) {
                if (gs == 4) cur_result_.pause_entered = true;
                if (pf == 22) {
                    char fname[64];
                    std::snprintf(fname, sizeof(fname), "lvl_%02u_pause.bmp", cur_target_level_);
                    if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                        cur_result_.pause_bmp = fname;
                        std::printf("[QA vb=%llu] Pause open: 2D coverage=%.2f full_screen_2d=%d\n",
                            static_cast<unsigned long long>(total_vb_), rt.memory().gpu().screen_2d_coverage(),
                            is_full_screen_2d(rt) ? 1 : 0);
                    }
                }
            } else if (pf >= 30 && pf <= 35) {
                if (cur_result_.pause_entered && gs == 4) pad.buttons &= static_cast<u16>(~kBtnStart);
            } else if (pf >= 42 && pf <= 46) {
                if (cur_result_.pause_entered && gs == 4) pad.buttons &= static_cast<u16>(~kBtnCross);
            }
            if (pf >= 36 && cur_result_.pause_entered && gs == 0) {
                cur_result_.pause_resumed = true;
            }
        } else if (cfg_.test_atlas && f >= pause_end) {
            cur_result_.atlas_tested = true;
            const u64 af = f - pause_end; // 0..339
            if (af == 166 && !cur_result_.atlas_entered && cur_result_.atlas_retries < 3) {
                retry_from(pause_end, 2, "Select did not open the Atlas", ++cur_result_.atlas_retries);
                return;
            }
            if (af >= 2 && af <= 6) {
                pad.buttons &= static_cast<u16>(~kBtnSelect); // Open Guidebook / Atlas
            } else if (af >= 12 && af <= 165) {
                if (gs == 4) {
                    cur_result_.atlas_entered = true;
                    cur_result_.atlas_gs = gs;
                }
                if (af == 160 && cur_result_.atlas_entered) {
                    char fname[64];
                    std::snprintf(fname, sizeof(fname), "lvl_%02u_atlas.bmp", cur_target_level_);
                    if (PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt))) {
                        cur_result_.atlas_bmp = fname;
                    }
                    if (hd_renderer_.is_ready()) {
                        char hd_name[64];
                        std::snprintf(hd_name, sizeof(hd_name), "lvl_%02u_atlas_hd.bmp", cur_target_level_);
                        capture_hd_frame(rt, hd_name);
                    }
                    std::printf("[QA vb=%llu] Atlas open: 2D coverage=%.2f full_screen_2d=%d\n",
                        static_cast<unsigned long long>(total_vb_), rt.memory().gpu().screen_2d_coverage(),
                        is_full_screen_2d(rt) ? 1 : 0);
                }
            } else if (af >= 166 && af <= 172) {
                if (cur_result_.atlas_entered && gs == 4) {
                    pad.buttons &= static_cast<u16>(~kBtnSelect); // Close Atlas -> Pause
                }
            } else if (af >= 246 && af <= 252) {
                if (cur_result_.atlas_entered && gs == 4) {
                    pad.buttons &= static_cast<u16>(~kBtnStart); // Resume Pause -> Gameplay
                }
            }
            if (af >= 180 && cur_result_.atlas_entered && gs == 0) {
                cur_result_.atlas_closed = true;
            }
        }

        rt.update_pad1_state(pad);

        if (play_f_ >= total_frames) {
            const auto end_snap = take_counters(rt, total_vb_);
            cur_result_.status = "ok";
            cur_result_.play_vblanks = end_snap.vblanks - play_start_.vblanks;
            cur_result_.play_wall_ms = std::chrono::duration<double, std::milli>(
                end_snap.wall - play_start_.wall).count();
            cur_result_.final_gs = gs;
            cur_result_.final_level_id = cur_lid;
            cur_result_.disp_w = rt.memory().gpu().display_width();
            cur_result_.disp_h = rt.memory().gpu().display_height();
            cur_result_.play_draws = end_snap.draw_calls - play_start_.draw_calls;
            cur_result_.play_flips = end_snap.display_flips - play_start_.display_flips;
            cur_result_.play_vram_uploads = end_snap.vram_uploads - play_start_.vram_uploads;
            cur_result_.play_cd_sectors = end_snap.cd_sectors - play_start_.cd_sectors;
            cur_result_.play_xa_decoded = end_snap.xa_decoded - play_start_.xa_decoded;
            cur_result_.play_spu_kon = end_snap.spu_kon - play_start_.spu_kon;
            cur_result_.play_spu_underruns = end_snap.spu_underruns - play_start_.spu_underruns;
            cur_result_.play_spu_non_zero = end_snap.spu_non_zero - play_start_.spu_non_zero;
            cur_result_.play_fallbacks = end_snap.fallback_calls - play_start_.fallback_calls;
            cur_result_.play_dispatch_calls = end_snap.dispatch_calls - play_start_.dispatch_calls;

            results_.push_back(cur_result_);
            emit_level_result(cur_result_);

            std::printf("[QA vb=%llu] Level %u (%s) DONE | flips=%llu draws=%llu hd_prims=%u disp=%.0f underruns=%llu pause=%d/%d atlas=%d/%d control=%s\n",
                static_cast<unsigned long long>(total_vb_),
                cur_result_.level_id, cur_result_.level_name.c_str(),
                static_cast<unsigned long long>(cur_result_.play_flips),
                static_cast<unsigned long long>(cur_result_.play_draws),
                cur_result_.hd_prims,
                cur_result_.max_displacement,
                static_cast<unsigned long long>(cur_result_.play_spu_underruns),
                cur_result_.pause_entered ? 1 : 0, cur_result_.pause_resumed ? 1 : 0,
                cur_result_.atlas_entered ? 1 : 0, cur_result_.atlas_closed ? 1 : 0,
                cur_result_.control_ok ? "ok" : "LOST");
            std::fflush(stdout);

            ++cur_level_idx_;
            advance_to_next_level(rt, ctx);
        }
        return;
    }
}

void QaRunner::step_script_mode(Runtime& rt, CpuContext& ctx) {
    if (script_idx_ >= script_cmds_.size()) {
        phase_ = Phase::Done;
        rt.request_stop(ctx, StopReason::HostRequest);
        return;
    }

    const auto& cmd = script_cmds_[script_idx_];
    ++script_cmd_vb_;
    PadState pad{};

    const u32 gs = rt.memory().read32(kAddrGameState);
    const u32 cur_lid = rt.memory().read32(kAddrCurrentLevelId);

    switch (cmd.kind) {
        case QaScriptCmd::Kind::Warp:
        case QaScriptCmd::Kind::WarpCutscene:
            if (rt.last_func_addr() == kAddrVsyncFn || script_cmd_vb_ >= 10) {
                const bool is_cs = (cmd.kind == QaScriptCmd::Kind::WarpCutscene) || (cmd.arg_u32 >= 60u);
                trigger_native_level_warp(rt, ctx, cmd.arg_u32, is_cs);
                std::ostringstream oss;
                oss << "{\"event\":\"script_warp\",\"vb\":" << total_vb_
                    << ",\"target_level\":" << cmd.arg_u32
                    << ",\"cutscene\":" << (is_cs ? "true" : "false") << "}";
                emit_event_line(oss.str());
                ++script_idx_;
                script_cmd_vb_ = 0;
                stable_gs0_vb_ = 0;
            }
            break;

        case QaScriptCmd::Kind::WaitGameplay:
            if (gs == 6 && (script_cmd_vb_ % 35) < 6) {
                pad.buttons &= static_cast<u16>(~(kBtnStart | kBtnCross));
            } else if (gs == 1 && (script_cmd_vb_ % 24) < 4) {
                pad.buttons &= static_cast<u16>(~kBtnCross);
            }
            if (gs == 0) {
                ++stable_gs0_vb_;
                if (stable_gs0_vb_ >= 30) {
                    read_spyro_pos(rt, script_ref_x_, script_ref_y_, script_ref_z_);
                    script_has_ref_pos_ = true;
                    std::ostringstream oss;
                    oss << "{\"event\":\"script_gameplay_ready\",\"vb\":" << total_vb_
                        << ",\"waited_vb\":" << script_cmd_vb_ << ",\"level_id\":" << cur_lid << "}";
                    emit_event_line(oss.str());
                    ++script_idx_;
                    script_cmd_vb_ = 0;
                }
            } else {
                stable_gs0_vb_ = 0;
                if (script_cmd_vb_ >= cmd.frames) {
                    std::ostringstream oss;
                    oss << "{\"event\":\"script_timeout\",\"vb\":" << total_vb_
                        << ",\"gs\":" << gs << ",\"level_id\":" << cur_lid << "}";
                    emit_event_line(oss.str());
                    ++script_idx_;
                    script_cmd_vb_ = 0;
                }
            }
            break;

        case QaScriptCmd::Kind::Input:
            pad = cmd.pad;
            if (script_cmd_vb_ >= cmd.frames) {
                ++script_idx_;
                script_cmd_vb_ = 0;
            }
            break;

        case QaScriptCmd::Kind::Snap: {
            const std::string fname = cmd.label + ".bmp";
            const bool ok = PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt));
            std::string hd_name;
            if (hd_renderer_.is_ready()) {
                const std::string h = cmd.label + "_hd.bmp";
                if (capture_hd_frame(rt, h)) hd_name = h;
            }
            std::ostringstream oss;
            oss << "{\"event\":\"script_snap\",\"vb\":" << total_vb_
                << ",\"level_id\":" << cur_lid << ",\"gs\":" << gs
                << ",\"bmp\":\"" << json_escape(ok ? fname : "")
                << "\",\"hd_bmp\":\"" << json_escape(hd_name) << "\"}";
            emit_event_line(oss.str());
            ++script_idx_;
            script_cmd_vb_ = 0;
            break;
        }

        case QaScriptCmd::Kind::PauseTest:
            if (script_cmd_vb_ >= 2 && script_cmd_vb_ <= 6) pad.buttons &= static_cast<u16>(~kBtnStart);
            else if (script_cmd_vb_ >= 28 && script_cmd_vb_ <= 32) pad.buttons &= static_cast<u16>(~kBtnStart);
            if (script_cmd_vb_ >= cmd.frames) {
                std::ostringstream oss;
                oss << "{\"event\":\"script_pause_done\",\"vb\":" << total_vb_ << ",\"gs\":" << gs << "}";
                emit_event_line(oss.str());
                ++script_idx_;
                script_cmd_vb_ = 0;
            }
            break;

        case QaScriptCmd::Kind::AtlasTest:
            if (script_cmd_vb_ >= 2 && script_cmd_vb_ <= 6) pad.buttons &= static_cast<u16>(~kBtnSelect);
            else if (script_cmd_vb_ >= 36 && script_cmd_vb_ <= 40) pad.buttons &= static_cast<u16>(~kBtnTriangle);
            if (script_cmd_vb_ >= cmd.frames) {
                std::ostringstream oss;
                oss << "{\"event\":\"script_atlas_done\",\"vb\":" << total_vb_ << ",\"gs\":" << gs << "}";
                emit_event_line(oss.str());
                ++script_idx_;
                script_cmd_vb_ = 0;
            }
            break;

        case QaScriptCmd::Kind::CheckMoved: {
            s32 px = 0, py = 0, pz = 0;
            read_spyro_pos(rt, px, py, pz);
            double dist = 0.0;
            if (script_has_ref_pos_) {
                const double dx = static_cast<double>(px - script_ref_x_);
                const double dy = static_cast<double>(py - script_ref_y_);
                const double dz = static_cast<double>(pz - script_ref_z_);
                dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            }
            std::ostringstream oss;
            oss << "{\"event\":\"script_check_moved\",\"vb\":" << total_vb_
                << ",\"label\":\"" << json_escape(cmd.label) << "\""
                << ",\"level_id\":" << cur_lid
                << ",\"displacement\":" << dist
                << ",\"pos\":[" << px << "," << py << "," << pz << "]}";
            emit_event_line(oss.str());
            script_ref_x_ = px; script_ref_y_ = py; script_ref_z_ = pz;
            script_has_ref_pos_ = true;
            ++script_idx_;
            script_cmd_vb_ = 0;
            break;
        }
    }

    rt.update_pad1_state(pad);
}

void QaRunner::log_crash(u32 exception_code, Runtime& rt, CpuContext& ctx) {
    if (!active_) return;
    char fname[64];
    std::snprintf(fname, sizeof(fname), "lvl_%02u_crash.bmp", cur_target_level_);
    const bool ok = PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt));
    const u32 gs = rt.memory().read32(kAddrGameState);
    const u32 lid = rt.memory().read32(kAddrCurrentLevelId);

    std::ostringstream oss;
    oss << "{\"event\":\"crash\",\"exception_code\":" << exception_code
        << ",\"vb\":" << total_vb_
        << ",\"target_level\":" << cur_target_level_
        << ",\"current_level\":" << lid
        << ",\"gs\":" << gs
        << ",\"pc\":" << ctx.pc
        << ",\"sp\":" << ctx.r[29]
        << ",\"ra\":" << ctx.r[31]
        << ",\"last_func\":" << rt.last_func_addr()
        << ",\"last_dispatch\":" << rt.last_dispatch_addr()
        << ",\"bmp\":\"" << json_escape(ok ? fname : "") << "\"}";
    emit_event_line(oss.str());
}

void QaRunner::write_summary_json(const Runtime& rt) {
    std::ofstream f(cfg_.out_dir / "qa_summary.json", std::ios::out | std::ios::trunc);
    if (!f.is_open()) return;

    const double total_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - run_start_).count();

    f << "{\n";
    f << "  \"total_vblanks\": " << total_vb_ << ",\n";
    f << "  \"total_wall_ms\": " << total_ms << ",\n";
    f << "  \"boot_vblanks\": " << boot_vblanks_ << ",\n";
    f << "  \"boot_wall_ms\": " << boot_wall_ms_ << ",\n";
    f << "  \"hd_enabled\": " << (hd_renderer_.is_ready() ? "true" : "false") << ",\n";
    f << "  \"widescreen\": " << (cfg_.widescreen ? "true" : "false") << ",\n";
    f << "  \"total_dispatch_calls\": " << rt.dispatch_calls() << ",\n";
    f << "  \"total_fallbacks\": " << rt.fallback_calls() << ",\n";
    f << "  \"total_draws\": " << rt.memory().gpu().draw_calls() << ",\n";
    f << "  \"total_flips\": " << rt.memory().gpu().display_flips() << ",\n";
    f << "  \"total_spu_underruns\": " << rt.memory().spu().cd_underruns() << ",\n";
    f << "  \"max_call_depth\": " << rt.max_call_depth() << ",\n";
    f << "  \"progress_level_changes\": " << progress_changes_ << ",\n";
    f << "  \"progress_warnings\": " << progress_warnings_ << ",\n";
    f << "  \"stop_reason\": \"" << Runtime::stop_reason_name(rt.stop_reason()) << "\",\n";
    f << "  \"fatal\": \"" << json_escape(rt.has_fatal() ? rt.fatal_summary_line() : std::string()) << "\",\n";
    f << "  \"levels_tested\": " << results_.size() << "\n";
    f << "}\n";
    f.flush();
}

void QaRunner::finish(Runtime& rt, CpuContext& ctx) {
    if (!active_) return;
    if (rt.has_fatal()) {
        const auto& f = rt.fatal_info();
        char fname[64];
        std::snprintf(fname, sizeof(fname), "lvl_%02u_fatal.bmp", cur_target_level_);
        const bool ok = PlaytestLogger::save_display_bmp(rt.memory().gpu(), cfg_.out_dir / fname, edge_mask_for(rt));
        std::ostringstream oss;
        oss << "{\"event\":\"fatal\",\"kind\":\"" << json_escape(Runtime::fatal_kind_name(f.kind)) << "\""
            << ",\"detail\":\"" << json_escape(f.detail) << "\""
            << ",\"vb\":" << total_vb_
            << ",\"target_level\":" << cur_target_level_
            << ",\"pc\":" << f.pc << ",\"ra\":" << f.ra << ",\"last_fn\":" << f.last_fn
            << ",\"stack\":\"" << json_escape(rt.fatal_stack_line()) << "\""
            << ",\"bmp\":\"" << json_escape(ok ? fname : "") << "\"}";
        emit_event_line(oss.str());
        std::fprintf(stderr, "[QA FAIL] %s\n", rt.fatal_summary_line().c_str());
    } else if (rt.stop_reason() != StopReason::HostRequest && !ctx.halted) {
        emit_event_line("{\"event\":\"fatal\",\"kind\":\"game entry point returned\"}");
    }
    emit_memcard_result(rt);
    write_summary_json(rt);
    std::ostringstream oss;
    oss << "{\"event\":\"finish\",\"total_vblanks\":" << total_vb_
        << ",\"levels_tested\":" << results_.size() << "}";
    emit_event_line(oss.str());
    if (events_file_.is_open()) {
        events_file_.flush();
        events_file_.close();
    }
    hd_renderer_.shutdown();
    active_ = false;
}

} // namespace spyro3::runtime

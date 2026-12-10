#pragma once

#include "runtime/runtime.hpp"
#include "runtime/screen_mode.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace spyro3::runtime {

// Logs Spyro 3's collection totals at every level change and warns if either goes down, so a
// playthrough log shows lost progress (bad save/load, memory corruption) right where it happened.
//
// Addresses come from the game's own HUD setup (SCUS_944.67 v1.1, code at 0x80027CB8..0x80027D5C):
// it registers three HUD counters with a pointer to their value and a maximum:
// gems 0x8006C7FC (max 20000), lives 0x8006C864 (max 99), eggs 0x8006C740 (max 150).
class ProgressWatch {
public:
    static constexpr u32 kTotalGemsAddr = 0x8006C7FCu;
    static constexpr u32 kTotalEggsAddr = 0x8006C740u;
    static constexpr u32 kLevelIdAddr   = 0x8006C69Cu;
    static constexpr u32 kTitleState    = 11u;

    struct Change {
        u32 from_level = 0, to_level = 0;
        u32 gems = 0, eggs = 0;
        bool gems_dropped = false, eggs_dropped = false, implausible = false;
        u32 prev_gems = 0, prev_eggs = 0;
    };

    // Call once per VBlank. Returns true (and fills `out`) when the level id changed.
    bool on_vblank(Runtime& rt, Change& out) {
        const u32 gs = rt.memory().read32(kSpyro3GameStateAddr);
        const u32 lvl = rt.memory().read32(kLevelIdAddr);
        if (gs == kTitleState) { // title screen: a new game or another save may follow
            have_ = false;
            last_level_ = 0;
            return false;
        }
        if (lvl < 10u || lvl > 80u || lvl == last_level_) return false;
        out = Change{};
        out.from_level = last_level_;
        out.to_level = lvl;
        out.gems = rt.memory().read32(kTotalGemsAddr);
        out.eggs = rt.memory().read32(kTotalEggsAddr);
        out.prev_gems = gems_;
        out.prev_eggs = eggs_;
        out.gems_dropped = have_ && out.gems < gems_;
        out.eggs_dropped = have_ && out.eggs < eggs_;
        out.implausible = out.gems > 20000u || out.eggs > 150u;
        gems_ = out.gems;
        eggs_ = out.eggs;
        have_ = true;
        last_level_ = lvl;
        return true;
    }

    // Log lines for a change: one [PROGRESS] line, plus [WARN] lines when a total went down.
    static std::vector<std::string> describe(const Change& c) {
        std::vector<std::string> lines;
        char buf[200];
        std::snprintf(buf, sizeof(buf), "[PROGRESS] level %u -> %u | total gems=%u eggs=%u",
                      c.from_level, c.to_level, c.gems, c.eggs);
        lines.emplace_back(buf);
        if (c.gems_dropped) {
            std::snprintf(buf, sizeof(buf), "[WARN] total gems went down at level change %u -> %u: %u -> %u",
                          c.from_level, c.to_level, c.prev_gems, c.gems);
            lines.emplace_back(buf);
        }
        if (c.eggs_dropped) {
            std::snprintf(buf, sizeof(buf), "[WARN] total eggs went down at level change %u -> %u: %u -> %u",
                          c.from_level, c.to_level, c.prev_eggs, c.eggs);
            lines.emplace_back(buf);
        }
        if (c.implausible) {
            std::snprintf(buf, sizeof(buf), "[WARN] implausible totals at level %u: gems=%u (max 20000) eggs=%u (max 150)",
                          c.to_level, c.gems, c.eggs);
            lines.emplace_back(buf);
        }
        return lines;
    }

private:
    bool have_ = false;
    u32 last_level_ = 0;
    u32 gems_ = 0;
    u32 eggs_ = 0;
};

} // namespace spyro3::runtime

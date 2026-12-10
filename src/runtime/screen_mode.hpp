#pragma once

#include "runtime/runtime.hpp"

namespace spyro3::runtime {

// Spyro 3 game state at 0x8006E424: 0 gameplay, 1 dialogue, 4 paused / Atlas, 5 loading,
// 6 cutscene, 11 title (company logos, title menus).
constexpr u32 kSpyro3GameStateAddr = 0x8006E424u;

// True when the current screen is a full-screen 2D screen (logos, title, loading, Atlas) that should
// be shown 4:3 with black side bars in widescreen mode instead of widened 3D. The pause menu (also
// game state 4) is a small panel over live 3D, so state 4 only counts when screen-aligned 2D quads
// cover at least half of the picture (the Atlas book).
inline bool is_full_screen_2d(Runtime& rt) {
    const u32 gs = rt.memory().read32(kSpyro3GameStateAddr);
    if (gs == 5u || gs == 11u) return true;
    if (gs == 4u) return rt.memory().gpu().screen_2d_coverage() >= 0.5f;
    return false;
}

// Some full-screen 2D images are narrower than the 512-pixel display (the title logos cover x=3..503
// and the 3D demo world shows in the gap). A TV hides these edges in its overscan; we black out
// 8 of 512 pixels per side on full-screen 2D screens only, so gameplay is never cut.
constexpr float kTvEdgeMaskFrac = 8.0f / 512.0f;

inline float edge_mask_for(Runtime& rt) {
    return is_full_screen_2d(rt) ? kTvEdgeMaskFrac : 0.0f;
}

} // namespace spyro3::runtime

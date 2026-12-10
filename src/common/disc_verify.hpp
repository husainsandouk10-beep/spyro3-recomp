#pragma once

#include "common/types.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace spyro3 {

// SHA-256 of SCUS_944.67 from Spyro: Year of the Dragon NTSC-U v1.1 (Rev 1), 380928 bytes.
constexpr const char* kSpyro3NtscV11ExeSha256 =
    "006363e485559dcd9a203fe71fe4267cb254d476ca59f04ee841048831ad969e";

std::string sha256_hex(const u8* data, std::size_t len);

// Result of checking a disc image: code 0 = OK; 1 cannot open; 2 wrong game/region; 3 incomplete dump;
// 4 unreadable executable; 5 wrong revision. `lines` holds the human-readable report
// ("[VERIFY OK] ..." or "[VERIFY FAILED] ..." first).
struct DiscVerifyResult {
    int code = 0;
    std::vector<std::string> lines;
    bool ok() const { return code == 0; }
};

// Checks that `disc_path` (.bin/.cue/.iso) is Spyro: Year of the Dragon USA v1.1: SCUS_944.67 with the
// expected SHA-256, plus WAD.WAD and SPEECH.STR. Used by Spyro3Launcher.exe and `spyro3_recomp verify`.
DiscVerifyResult verify_spyro3_disc(const std::filesystem::path& disc_path);

} // namespace spyro3

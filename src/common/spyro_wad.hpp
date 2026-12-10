#pragma once

#include "common/psx_disc.hpp"
#include "common/types.hpp"
#include <string>
#include <vector>

namespace spyro3 {

struct WadEntry {
    u32 index = 0;
    u32 offset = 0; // Byte offset relative to WAD start
    u32 size = 0;   // Byte size
};

class SpyroWad {
public:
    static constexpr u32 kMaxEntries = 256;

    bool parse_from_disc(const PsxDisc& disc, const IsoFileEntry& wad_iso_entry, std::string* error_out = nullptr);
    bool parse_header(const u8* header_2048);

    const std::vector<WadEntry>& entries() const { return entries_; }

    // Checks whether an arbitrary WAD block begins with a nested sub-WAD table (offset/size pairs).
    static bool try_parse_subwad_table(const std::vector<u8>& block, std::vector<WadEntry>& out_subentries);

    // Heuristic check to estimate if a binary chunk contains MIPS R3000A executable overlay code.
    static bool looks_like_mips_overlay(const u8* data, std::size_t size);

private:
    std::vector<WadEntry> entries_;
};

} // namespace spyro3

#include "common/spyro_wad.hpp"

namespace spyro3 {

bool SpyroWad::parse_from_disc(const PsxDisc& disc, const IsoFileEntry& wad_iso_entry, std::string* error_out) {
    std::vector<u8> hdr;
    if (!disc.read_file_range(wad_iso_entry, 0, 2048, hdr) || hdr.size() < 2048) {
        if (error_out) *error_out = "Failed to read 2048-byte WAD.WAD header.";
        return false;
    }
    return parse_header(hdr.data());
}

bool SpyroWad::parse_header(const u8* header_2048) {
    entries_.clear();
    for (u32 i = 0; i < kMaxEntries; ++i) {
        const u32 off = read_le32(header_2048 + i * 8);
        const u32 sz  = read_le32(header_2048 + i * 8 + 4);
        if (off == 0 && sz == 0) {
            break;
        }
        entries_.push_back(WadEntry{i, off, sz});
    }
    return !entries_.empty();
}

bool SpyroWad::try_parse_subwad_table(const std::vector<u8>& block, std::vector<WadEntry>& out_subentries) {
    out_subentries.clear();
    if (block.size() < 16) return false;

    const u32 first_off = read_le32(block.data());
    const u32 first_sz  = read_le32(block.data() + 4);
    if (first_off < 8 || first_off > 2048 || (first_off & 3u) != 0) return false;
    if (static_cast<u64>(first_off) + first_sz > block.size()) return false;

    const u32 max_slots = first_off / 8;
    u32 valid_count = 0;
    for (u32 i = 0; i < max_slots; ++i) {
        const u32 off = read_le32(block.data() + i * 8);
        const u32 sz  = read_le32(block.data() + i * 8 + 4);
        if (off == 0 && sz == 0) break;
        if (off < first_off || static_cast<u64>(off) + sz > block.size()) {
            out_subentries.clear();
            return false;
        }
        out_subentries.push_back(WadEntry{i, off, sz});
        if (sz > 0) ++valid_count;
    }
    return valid_count >= 2;
}

bool SpyroWad::looks_like_mips_overlay(const u8* data, std::size_t size) {
    if (size < 64) return false;
    const std::size_t words = std::min<std::size_t>(size / 4, 2048);
    u32 jr_ra_count = 0;
    u32 sp_prologue_count = 0;
    u32 jal_count = 0;

    for (std::size_t i = 0; i < words; ++i) {
        const u32 insn = read_le32(data + i * 4);
        if (insn == 0x03E00008u) { // jr $ra
            ++jr_ra_count;
        } else if ((insn & 0xFFFF0000u) == 0x27BD0000u) { // addiu $sp, $sp, imm
            const s16 imm = static_cast<s16>(insn & 0xFFFFu);
            if (imm < 0 && (imm & 3) == 0) ++sp_prologue_count;
        } else if ((insn >> 26) == 0x03u) { // jal
            ++jal_count;
        }
    }
    return (jr_ra_count >= 2 && sp_prologue_count >= 1) || (jr_ra_count >= 3 && jal_count >= 3);
}

} // namespace spyro3

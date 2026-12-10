#pragma once

#include "common/types.hpp"
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace spyro3::runtime {

// Standard 128 KB PlayStation 1 Memory Card (.mcr) compatible with real PS1 & DuckStation.
// Layout: 1024 sectors x 128 bytes = 16 blocks x 8 KB (Block 0 = header/directory, Blocks 1..15 = saves).
class MemoryCard {
public:
    static constexpr u32 kCardSize = 128u * 1024u;
    static constexpr u32 kSectorSize = 128u;
    static constexpr u32 kNumSectors = kCardSize / kSectorSize; // 1024
    static constexpr u32 kBlockSize = 8192u;
    static constexpr u32 kDataBlocks = 15u;

    struct DirEntry {
        std::string name;
        u32 attr = 0;
        u32 size = 0;
        u32 head_block = 0; // 1..15
    };

    MemoryCard();

    // Attaches a backing .mcr file on disk. Loads existing data if valid, otherwise formats & creates it.
    bool attach_file(const std::filesystem::path& path);
    bool save_to_disk() const;

    // Formats the 128 KB card to a clean PlayStation 1 filesystem.
    void format();

    // Low-level 128-byte sector I/O (used by BIOS _card_read / _card_write).
    bool read_sector(u32 sector, u8 out[kSectorSize]) const;
    bool write_sector(u32 sector, const u8 in[kSectorSize]);

    // High-level PS1 Memory Card filesystem operations (used by BIOS bu00: syscalls).
    std::vector<DirEntry> list_files(const std::string& pattern) const;
    int find_file_head(const std::string& name) const; // Returns data block 0..14, or -1 if not found
    int create_file(const std::string& name, u32 num_blocks); // Returns data block 0..14, or -1 on failure
    bool erase_file(const std::string& name);

    // Reads/writes bytes inside a file starting at 0-based data block `head_idx` (0..14).
    u32 read_file_bytes(int head_idx, u32 offset, u8* dst, u32 len) const;
    u32 write_file_bytes(int head_idx, u32 offset, const u8* src, u32 len);
    u32 get_file_size(int head_idx) const;

    bool is_formatted() const;
    bool is_attached() const { return !file_path_.empty(); }
    const std::filesystem::path& file_path() const { return file_path_; }
    const u8* data() const { return data_.data(); }

    u64 sectors_read() const { return sectors_read_; }
    u64 sectors_written() const { return sectors_written_; }

private:
    static u8 xor_checksum(const u8* sector128);
    void update_sector_checksum(u32 sector);
    std::vector<int> get_block_chain(int head_idx) const;
    static bool wildcard_match(const std::string& pattern, const std::string& text);

    std::vector<u8> data_;
    std::filesystem::path file_path_;
    u64 sectors_read_ = 0;
    u64 sectors_written_ = 0;
};

} // namespace spyro3::runtime

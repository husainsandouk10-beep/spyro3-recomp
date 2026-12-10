#pragma once

#include "common/types.hpp"
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace spyro3 {

struct IsoFileEntry {
    std::string path;
    u32 lba = 0;
    u32 size = 0;
    bool is_dir = false;
};

class PsxDisc {
public:
    static constexpr u32 kRawSectorSize = 2352;
    static constexpr u32 kMode2UserOffset = 24;
    static constexpr u32 kUserDataSize = 2048;

    bool open(const std::filesystem::path& bin_path, std::string* error_out = nullptr);
    bool is_open() const { return file_.is_open(); }

    bool read_sector_user_data(u32 lba, u8* out_2048) const;
    bool read_sector_raw(u32 lba, u8* out_2352) const;
    bool read_file_range(const IsoFileEntry& entry, u64 offset, u64 size, std::vector<u8>& out) const;
    bool read_file(const IsoFileEntry& entry, std::vector<u8>& out) const;

    const std::vector<IsoFileEntry>& files() const { return files_; }
    std::optional<IsoFileEntry> find_file(const std::string& name_or_path) const;

    const std::string& system_id() const { return system_id_; }
    const std::string& volume_id() const { return volume_id_; }
    u32 volume_sectors() const { return volume_sectors_; }
    bool is_raw_2352() const { return raw_2352_; }

private:
    bool parse_iso9660(std::string* error_out);
    bool scan_directory(u32 lba, u32 size, const std::string& prefix);

    mutable std::ifstream file_;
    u64 file_size_ = 0;
    bool raw_2352_ = true;
    std::string system_id_;
    std::string volume_id_;
    u32 volume_sectors_ = 0;
    std::vector<IsoFileEntry> files_;
};

} // namespace spyro3

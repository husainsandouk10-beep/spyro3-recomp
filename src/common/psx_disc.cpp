#include "common/psx_disc.hpp"

#include <algorithm>
#include <cctype>

namespace spyro3 {

namespace {

std::string trim_ascii(const u8* data, std::size_t len) {
    std::string s(reinterpret_cast<const char*>(data), len);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    return s;
}

std::string to_upper(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string strip_version_suffix(const std::string& s) {
    auto pos = s.find(';');
    return pos == std::string::npos ? s : s.substr(0, pos);
}

} // namespace

bool PsxDisc::open(const std::filesystem::path& input_path, std::string* error_out) {
    file_.close();
    files_.clear();

    // If the user selected a .cue sheet, resolve its primary BINARY .bin file automatically!
    std::filesystem::path bin_path = input_path;
    {
        std::string ext = to_upper(input_path.extension().string());
        if (ext == ".CUE") {
            std::ifstream cue(input_path);
            if (!cue.is_open()) {
                if (error_out) *error_out = "Failed to open CUE sheet: " + input_path.string();
                return false;
            }
            std::string line;
            std::string resolved;
            while (std::getline(cue, line)) {
                auto pos = to_upper(line).find("FILE ");
                if (pos == std::string::npos) continue;
                auto q1 = line.find('"', pos);
                if (q1 != std::string::npos) {
                    auto q2 = line.find('"', q1 + 1);
                    if (q2 != std::string::npos && q2 > q1 + 1) {
                        resolved = line.substr(q1 + 1, q2 - q1 - 1);
                        break;
                    }
                } else {
                    std::size_t s = pos + 5;
                    while (s < line.size() && (line[s] == ' ' || line[s] == '\t')) ++s;
                    std::size_t e = s;
                    while (e < line.size() && line[e] != ' ' && line[e] != '\t' && line[e] != '\r') ++e;
                    if (e > s) {
                        resolved = line.substr(s, e - s);
                        break;
                    }
                }
            }
            if (resolved.empty()) {
                if (error_out) *error_out = "Could not find a FILE entry inside CUE sheet: " + input_path.string();
                return false;
            }
            std::filesystem::path cand(resolved);
            bin_path = cand.is_absolute() ? cand : (input_path.parent_path() / cand);
        }
    }

    file_.open(bin_path, std::ios::binary | std::ios::ate);
    if (!file_.is_open()) {
        if (error_out) *error_out = "Failed to open disc image: " + bin_path.string();
        return false;
    }

    file_size_ = static_cast<u64>(file_.tellg());
    if (file_size_ < 17 * kUserDataSize) {
        if (error_out) *error_out = "Disc image too small to contain ISO9660 volume descriptor.";
        return false;
    }

    // Detect raw 2352-byte MODE2 sectors vs 2048-byte ISO sectors.
    u8 pvd_test[6] = {};
    file_.seekg(16ull * kRawSectorSize + kMode2UserOffset, std::ios::beg);
    file_.read(reinterpret_cast<char*>(pvd_test), 6);
    if (pvd_test[0] == 1 && std::memcmp(pvd_test + 1, "CD001", 5) == 0) {
        raw_2352_ = true;
    } else {
        file_.seekg(16ull * kUserDataSize, std::ios::beg);
        file_.read(reinterpret_cast<char*>(pvd_test), 6);
        if (pvd_test[0] == 1 && std::memcmp(pvd_test + 1, "CD001", 5) == 0) {
            raw_2352_ = false;
        } else {
            if (error_out) *error_out = "Not a valid PS1 ISO9660 image (CD001 signature not found at LBA 16).";
            return false;
        }
    }

    return parse_iso9660(error_out);
}

bool PsxDisc::read_sector_user_data(u32 lba, u8* out_2048) const {
    if (!file_.is_open()) return false;
    const u64 offset = raw_2352_
        ? (static_cast<u64>(lba) * kRawSectorSize + kMode2UserOffset)
        : (static_cast<u64>(lba) * kUserDataSize);
    if (offset + kUserDataSize > file_size_) return false;

    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    file_.read(reinterpret_cast<char*>(out_2048), kUserDataSize);
    return file_.good() || file_.gcount() == kUserDataSize;
}

bool PsxDisc::read_sector_raw(u32 lba, u8* out_2352) const {
    if (!file_.is_open() || !raw_2352_) return false;
    const u64 offset = static_cast<u64>(lba) * kRawSectorSize;
    if (offset + kRawSectorSize > file_size_) return false;

    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    file_.read(reinterpret_cast<char*>(out_2352), kRawSectorSize);
    return file_.good() || file_.gcount() == kRawSectorSize;
}

bool PsxDisc::read_file_range(const IsoFileEntry& entry, u64 offset, u64 size, std::vector<u8>& out) const {
    if (offset > entry.size) return false;
    if (offset + size > entry.size) {
        size = entry.size - offset;
    }

    out.resize(static_cast<std::size_t>(size));
    if (size == 0) return true;

    u8 sector_buf[kUserDataSize];
    u64 copied = 0;
    while (copied < size) {
        const u64 cur_pos = offset + copied;
        const u32 sector_idx = static_cast<u32>(cur_pos / kUserDataSize);
        const u32 in_sector = static_cast<u32>(cur_pos % kUserDataSize);
        const u64 to_copy = std::min<u64>(size - copied, kUserDataSize - in_sector);

        if (!read_sector_user_data(entry.lba + sector_idx, sector_buf)) {
            return false;
        }
        std::memcpy(out.data() + copied, sector_buf + in_sector, static_cast<std::size_t>(to_copy));
        copied += to_copy;
    }
    return true;
}

bool PsxDisc::read_file(const IsoFileEntry& entry, std::vector<u8>& out) const {
    return read_file_range(entry, 0, entry.size, out);
}

bool PsxDisc::parse_iso9660(std::string* error_out) {
    u8 pvd[kUserDataSize];
    if (!read_sector_user_data(16, pvd)) {
        if (error_out) *error_out = "Failed to read ISO9660 Primary Volume Descriptor.";
        return false;
    }

    if (pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) {
        if (error_out) *error_out = "Invalid Primary Volume Descriptor header.";
        return false;
    }

    system_id_ = trim_ascii(pvd + 8, 32);
    volume_id_ = trim_ascii(pvd + 40, 32);
    volume_sectors_ = read_le32(pvd + 80);

    const u8* root = pvd + 156;
    const u32 root_lba = read_le32(root + 2);
    const u32 root_size = read_le32(root + 10);

    return scan_directory(root_lba, root_size, "");
}

bool PsxDisc::scan_directory(u32 lba, u32 size, const std::string& prefix) {
    IsoFileEntry dir_stub{"", lba, size, true};
    std::vector<u8> data;
    if (!read_file(dir_stub, data)) return false;

    std::size_t pos = 0;
    while (pos < data.size()) {
        const u8 rec_len = data[pos];
        if (rec_len == 0) {
            const std::size_t next_sec = ((pos / kUserDataSize) + 1) * kUserDataSize;
            if (next_sec >= data.size()) break;
            pos = next_sec;
            continue;
        }
        if (pos + rec_len > data.size() || rec_len < 34) break;

        const u8* rec = data.data() + pos;
        const u32 extent_lba = read_le32(rec + 2);
        const u32 data_len = read_le32(rec + 10);
        const u8 flags = rec[25];
        const u8 name_len = rec[32];

        if (33u + name_len <= rec_len) {
            const bool is_special = (name_len == 1 && (rec[33] == 0x00 || rec[33] == 0x01));
            if (!is_special) {
                std::string name(reinterpret_cast<const char*>(rec + 33), name_len);
                const bool is_dir = (flags & 0x02) != 0;
                const std::string full_path = prefix.empty() ? name : (prefix + "/" + name);
                files_.push_back(IsoFileEntry{full_path, extent_lba, data_len, is_dir});
                if (is_dir) {
                    if (!scan_directory(extent_lba, data_len, full_path)) {
                        return false;
                    }
                }
            }
        }
        pos += rec_len;
    }
    return true;
}

std::optional<IsoFileEntry> PsxDisc::find_file(const std::string& name_or_path) const {
    const std::string target_upper = to_upper(strip_version_suffix(name_or_path));
    for (const auto& entry : files_) {
        const std::string cur_upper = to_upper(strip_version_suffix(entry.path));
        if (cur_upper == target_upper) {
            return entry;
        }
    }
    return std::nullopt;
}

} // namespace spyro3

#include "runtime/memcard.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

namespace spyro3::runtime {

MemoryCard::MemoryCard()
    : data_(kCardSize, 0) {
    format();
}

u8 MemoryCard::xor_checksum(const u8* sector128) {
    u8 x = 0;
    for (u32 i = 0; i < kSectorSize - 1u; ++i) {
        x ^= sector128[i];
    }
    return x;
}

void MemoryCard::update_sector_checksum(u32 sector) {
    if (sector >= kNumSectors) return;
    u8* s = &data_[sector * kSectorSize];
    s[kSectorSize - 1u] = xor_checksum(s);
}

void MemoryCard::format() {
    std::fill(data_.begin(), data_.end(), u8{0});

    // Sector 0: Header frame ("MC" + zero padding + XOR checksum 0x0E)
    data_[0] = 'M';
    data_[1] = 'C';
    update_sector_checksum(0);

    // Sectors 1..15: 15 free directory frames (state = 0x000000A0, next = 0xFFFF)
    for (u32 b = 1; b <= kDataBlocks; ++b) {
        u8* s = &data_[b * kSectorSize];
        write_le32(&s[0], 0x000000A0u);
        write_le16(&s[8], 0xFFFFu);
        update_sector_checksum(b);
    }

    // Sectors 16..35: Broken sector list (all 0xFFFFFFFF = none broken)
    for (u32 b = 16; b < 36; ++b) {
        u8* s = &data_[b * kSectorSize];
        write_le32(&s[0], 0xFFFFFFFFu);
        update_sector_checksum(b);
    }

    // Sector 63: Header backup / test sector
    std::memcpy(&data_[63u * kSectorSize], &data_[0], kSectorSize);
}

bool MemoryCard::is_formatted() const {
    return data_.size() == kCardSize && data_[0] == 'M' && data_[1] == 'C';
}

bool MemoryCard::attach_file(const std::filesystem::path& path) {
    file_path_ = path;
    if (std::filesystem::exists(path)) {
        std::ifstream f(path, std::ios::binary);
        if (f.is_open()) {
            std::vector<u8> tmp(kCardSize, 0);
            f.read(reinterpret_cast<char*>(tmp.data()), static_cast<std::streamsize>(kCardSize));
            if (f.gcount() == static_cast<std::streamsize>(kCardSize) && tmp[0] == 'M' && tmp[1] == 'C') {
                data_ = std::move(tmp);
                return true;
            }
        }
    }
    format();
    return save_to_disk();
}

bool MemoryCard::save_to_disk() const {
    if (file_path_.empty()) return false;
    std::error_code ec;
    if (file_path_.has_parent_path()) {
        std::filesystem::create_directories(file_path_.parent_path(), ec);
    }
    std::ofstream f(file_path_, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;
    f.write(reinterpret_cast<const char*>(data_.data()), static_cast<std::streamsize>(kCardSize));
    return f.good();
}

bool MemoryCard::read_sector(u32 sector, u8 out[kSectorSize]) const {
    if (sector >= kNumSectors || !out) return false;
    std::memcpy(out, &data_[sector * kSectorSize], kSectorSize);
    const_cast<MemoryCard*>(this)->sectors_read_++;
    return true;
}

bool MemoryCard::write_sector(u32 sector, const u8 in[kSectorSize]) {
    if (sector >= kNumSectors || !in) return false;
    std::memcpy(&data_[sector * kSectorSize], in, kSectorSize);
    ++sectors_written_;
    save_to_disk();
    return true;
}

bool MemoryCard::wildcard_match(const std::string& pattern, const std::string& text) {
    std::size_t pi = 0, ti = 0;
    std::size_t star_p = std::string::npos, star_t = 0;
    while (ti < text.size()) {
        if (pi < pattern.size() && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

std::vector<MemoryCard::DirEntry> MemoryCard::list_files(const std::string& pattern) const {
    std::vector<DirEntry> result;
    if (!is_formatted()) return result;

    for (u32 b = 0; b < kDataBlocks; ++b) {
        const u8* s = &data_[(b + 1u) * kSectorSize];
        const u32 state = read_le32(&s[0]);
        if (state != 0x00000051u) continue; // Only first-block entries

        char name_buf[22]{};
        std::memcpy(name_buf, &s[0x0A], 20);
        std::string name(name_buf);
        if (name.empty()) continue;

        if (pattern.empty() || wildcard_match(pattern, name)) {
            DirEntry de;
            de.name = std::move(name);
            de.attr = state;
            de.size = read_le32(&s[4]);
            de.head_block = b + 1u;
            result.push_back(std::move(de));
        }
    }
    return result;
}

int MemoryCard::find_file_head(const std::string& name) const {
    if (!is_formatted() || name.empty()) return -1;
    for (u32 b = 0; b < kDataBlocks; ++b) {
        const u8* s = &data_[(b + 1u) * kSectorSize];
        if (read_le32(&s[0]) != 0x00000051u) continue;
        char name_buf[22]{};
        std::memcpy(name_buf, &s[0x0A], 20);
        if (name == name_buf) {
            return static_cast<int>(b);
        }
    }
    return -1;
}

std::vector<int> MemoryCard::get_block_chain(int head_idx) const {
    std::vector<int> chain;
    if (head_idx < 0 || head_idx >= static_cast<int>(kDataBlocks)) return chain;
    std::array<bool, kDataBlocks> visited{};
    int cur = head_idx;
    while (cur >= 0 && cur < static_cast<int>(kDataBlocks) && !visited[static_cast<std::size_t>(cur)]) {
        visited[static_cast<std::size_t>(cur)] = true;
        chain.push_back(cur);
        const u8* s = &data_[static_cast<u32>(cur + 1) * kSectorSize];
        const u16 next = read_le16(&s[8]);
        if (next == 0xFFFFu || next >= kDataBlocks) break;
        cur = static_cast<int>(next);
    }
    return chain;
}

int MemoryCard::create_file(const std::string& name, u32 num_blocks) {
    if (!is_formatted() || name.empty()) return -1;
    if (num_blocks == 0) num_blocks = 1;
    if (num_blocks > kDataBlocks) return -1;
    if (find_file_head(name) >= 0) return -1; // Already exists

    // Find `num_blocks` free directory slots (state bits 0xF0 == 0xA0).
    std::vector<int> free_slots;
    for (u32 b = 0; b < kDataBlocks && free_slots.size() < num_blocks; ++b) {
        const u8* s = &data_[(b + 1u) * kSectorSize];
        const u32 state = read_le32(&s[0]);
        if ((state & 0xF0u) == 0xA0u) {
            free_slots.push_back(static_cast<int>(b));
        }
    }
    if (free_slots.size() < num_blocks) return -1; // Card full

    const u32 total_size = num_blocks * kBlockSize;
    for (std::size_t i = 0; i < free_slots.size(); ++i) {
        const int b = free_slots[i];
        const u32 dir_sector = static_cast<u32>(b + 1);
        u8* s = &data_[dir_sector * kSectorSize];
        std::memset(s, 0, kSectorSize);

        u32 state = 0x00000051u; // First block
        if (i > 0) {
            state = (i + 1 == free_slots.size()) ? 0x00000053u : 0x00000052u;
        }
        write_le32(&s[0], state);
        if (i == 0) {
            write_le32(&s[4], total_size);
            const std::size_t copy_len = std::min<std::size_t>(20, name.size());
            std::memcpy(&s[0x0A], name.data(), copy_len);
        }
        const u16 next = (i + 1 < free_slots.size()) ? static_cast<u16>(free_slots[i + 1]) : 0xFFFFu;
        write_le16(&s[8], next);
        update_sector_checksum(dir_sector);

        // Zero data block contents.
        std::memset(&data_[static_cast<u32>(b + 1) * kBlockSize], 0, kBlockSize);
    }

    save_to_disk();
    return free_slots[0];
}

bool MemoryCard::erase_file(const std::string& name) {
    const int head = find_file_head(name);
    if (head < 0) return false;

    const auto chain = get_block_chain(head);
    for (std::size_t i = 0; i < chain.size(); ++i) {
        const u32 dir_sector = static_cast<u32>(chain[i] + 1);
        u8* s = &data_[dir_sector * kSectorSize];
        u32 del_state = 0x000000A1u;
        if (i > 0) del_state = (i + 1 == chain.size()) ? 0x000000A3u : 0x000000A2u;
        write_le32(&s[0], del_state);
        update_sector_checksum(dir_sector);
    }
    save_to_disk();
    return true;
}

u32 MemoryCard::get_file_size(int head_idx) const {
    if (head_idx < 0 || head_idx >= static_cast<int>(kDataBlocks)) return 0;
    const u8* s = &data_[static_cast<u32>(head_idx + 1) * kSectorSize];
    return read_le32(&s[4]);
}

u32 MemoryCard::read_file_bytes(int head_idx, u32 offset, u8* dst, u32 len) const {
    if (!dst || len == 0) return 0;
    const auto chain = get_block_chain(head_idx);
    const u32 total = static_cast<u32>(chain.size()) * kBlockSize;
    if (offset >= total) return 0;
    const u32 to_read = std::min(len, total - offset);

    u32 done = 0;
    while (done < to_read) {
        const u32 cur_off = offset + done;
        const std::size_t blk_i = cur_off / kBlockSize;
        const u32 in_blk = cur_off % kBlockSize;
        const u32 chunk = std::min(to_read - done, kBlockSize - in_blk);
        const u32 card_off = static_cast<u32>(chain[blk_i] + 1) * kBlockSize + in_blk;
        std::memcpy(dst + done, &data_[card_off], chunk);
        done += chunk;
    }
    if (done > 0) {
        const_cast<MemoryCard*>(this)->sectors_read_ += (done + kSectorSize - 1u) / kSectorSize;
    }
    return done;
}

u32 MemoryCard::write_file_bytes(int head_idx, u32 offset, const u8* src, u32 len) {
    if (!src || len == 0) return 0;
    const auto chain = get_block_chain(head_idx);
    const u32 total = static_cast<u32>(chain.size()) * kBlockSize;
    if (offset >= total) return 0;
    const u32 to_write = std::min(len, total - offset);

    u32 done = 0;
    while (done < to_write) {
        const u32 cur_off = offset + done;
        const std::size_t blk_i = cur_off / kBlockSize;
        const u32 in_blk = cur_off % kBlockSize;
        const u32 chunk = std::min(to_write - done, kBlockSize - in_blk);
        const u32 card_off = static_cast<u32>(chain[blk_i] + 1) * kBlockSize + in_blk;
        std::memcpy(&data_[card_off], src + done, chunk);
        done += chunk;
    }
    if (done > 0) {
        sectors_written_ += (done + kSectorSize - 1u) / kSectorSize;
    }
    save_to_disk();
    return done;
}

} // namespace spyro3::runtime

#pragma once

#include "common/types.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace spyro3 {

struct PsxExeHeader {
    u32 pc0 = 0;        // Initial PC
    u32 gp0 = 0;        // Initial GP
    u32 t_addr = 0;     // Destination address in RAM
    u32 t_size = 0;     // Payload size in bytes (multiple of 2048)
    u32 d_addr = 0;
    u32 d_size = 0;
    u32 b_addr = 0;     // BSS start address
    u32 b_size = 0;     // BSS size
    u32 s_addr = 0;     // Initial SP base
    u32 s_size = 0;     // Initial SP offset
    std::string marker; // ASCII region marker
};

struct PsxExe {
    PsxExeHeader header;
    std::vector<u8> payload;

    u32 load_start() const { return header.t_addr; }
    u32 load_end() const { return header.t_addr + static_cast<u32>(payload.size()); }

    bool contains_addr(u32 vaddr) const {
        return vaddr >= load_start() && vaddr + 4 <= load_end();
    }

    u32 read_word(u32 vaddr) const {
        return read_le32(payload.data() + (vaddr - load_start()));
    }

    static bool load_from_bytes(const std::vector<u8>& raw, PsxExe& out, std::string* error_out = nullptr);
    static bool load_from_file(const std::filesystem::path& path, PsxExe& out, std::string* error_out = nullptr);
};

} // namespace spyro3

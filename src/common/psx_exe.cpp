#include "common/psx_exe.hpp"

#include <cstring>
#include <fstream>

namespace spyro3 {

bool PsxExe::load_from_bytes(const std::vector<u8>& raw, PsxExe& out, std::string* error_out) {
    if (raw.size() < 2048) {
        if (error_out) *error_out = "PS-X EXE buffer smaller than 2048-byte header.";
        return false;
    }
    if (std::memcmp(raw.data(), "PS-X EXE", 8) != 0) {
        if (error_out) *error_out = "Invalid PS-X EXE magic.";
        return false;
    }

    PsxExeHeader h{};
    h.pc0    = read_le32(raw.data() + 0x10);
    h.gp0    = read_le32(raw.data() + 0x14);
    h.t_addr = read_le32(raw.data() + 0x18);
    h.t_size = read_le32(raw.data() + 0x1C);
    h.d_addr = read_le32(raw.data() + 0x20);
    h.d_size = read_le32(raw.data() + 0x24);
    h.b_addr = read_le32(raw.data() + 0x28);
    h.b_size = read_le32(raw.data() + 0x2C);
    h.s_addr = read_le32(raw.data() + 0x30);
    h.s_size = read_le32(raw.data() + 0x34);

    // Marker starts at 0x4C, null-terminated ASCII.
    const char* marker_ptr = reinterpret_cast<const char*>(raw.data() + 0x4C);
    std::size_t marker_len = 0;
    while (0x4C + marker_len < 2048 && marker_ptr[marker_len] != '\0') {
        ++marker_len;
    }
    h.marker.assign(marker_ptr, marker_len);

    const std::size_t avail = raw.size() - 2048;
    const std::size_t payload_size = (h.t_size > 0 && h.t_size <= avail) ? h.t_size : avail;

    out.header = std::move(h);
    out.payload.assign(raw.begin() + 2048, raw.begin() + 2048 + payload_size);
    return true;
}

bool PsxExe::load_from_file(const std::filesystem::path& path, PsxExe& out, std::string* error_out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (error_out) *error_out = "Failed to open PS-X EXE file: " + path.string();
        return false;
    }
    const auto sz = f.tellg();
    std::vector<u8> raw(static_cast<std::size_t>(sz));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(raw.data()), sz);
    return load_from_bytes(raw, out, error_out);
}

} // namespace spyro3

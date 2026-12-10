#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>

namespace spyro3 {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s8  = std::int8_t;
using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

inline u16 read_le16(const u8* p) {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}

inline u32 read_le32(const u8* p) {
    return static_cast<u32>(p[0])
         | (static_cast<u32>(p[1]) << 8)
         | (static_cast<u32>(p[2]) << 16)
         | (static_cast<u32>(p[3]) << 24);
}

inline void write_le16(u8* p, u16 v) {
    p[0] = static_cast<u8>(v & 0xFF);
    p[1] = static_cast<u8>((v >> 8) & 0xFF);
}

inline void write_le32(u8* p, u32 v) {
    p[0] = static_cast<u8>(v & 0xFF);
    p[1] = static_cast<u8>((v >> 8) & 0xFF);
    p[2] = static_cast<u8>((v >> 16) & 0xFF);
    p[3] = static_cast<u8>((v >> 24) & 0xFF);
}

// Masks KUSEG (0x00000000), KSEG0 (0x80000000), and KSEG1 (0xA0000000) to physical address.
inline constexpr u32 psx_phys_addr(u32 vaddr) {
    constexpr u32 kRegionMask[8] = {
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, // KUSEG (0x00000000 - 0x7FFFFFFF)
        0x7FFFFFFFu,                                         // KSEG0 (0x80000000 - 0x9FFFFFFF)
        0x1FFFFFFFu,                                         // KSEG1 (0xA0000000 - 0xBFFFFFFF)
        0xFFFFFFFFu, 0xFFFFFFFFu                             // KSEG2 (0xC0000000 - 0xFFFFFFFF)
    };
    return vaddr & kRegionMask[vaddr >> 29];
}

// Canonical KSEG0 RAM address for 2 MB PS1 main memory.
inline constexpr u32 psx_ram_vaddr(u32 addr) {
    return 0x80000000u | (addr & 0x001FFFFFu);
}

inline constexpr bool psx_is_ram_addr(u32 vaddr) {
    u32 phys = psx_phys_addr(vaddr);
    return phys < 0x00200000u;
}

} // namespace spyro3

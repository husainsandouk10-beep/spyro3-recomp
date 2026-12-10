#include "common/disc_verify.hpp"

#include "common/psx_disc.hpp"
#include "common/psx_exe.hpp"

#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace spyro3 {

// Minimal standalone SHA-256 (no external dependency).
std::string sha256_hex(const u8* data, std::size_t len) {
    static constexpr u32 k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    auto rotr = [](u32 x, u32 n) { return (x >> n) | (x << (32u - n)); };
    u32 h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };

    const u64 bit_len = static_cast<u64>(len) * 8ull;
    const std::size_t padded_len = ((len + 9u + 63u) / 64u) * 64u;
    std::vector<u8> buf(padded_len, 0);
    if (len > 0) std::memcpy(buf.data(), data, len);
    buf[len] = 0x80u;
    for (int i = 0; i < 8; ++i) {
        buf[padded_len - 1u - i] = static_cast<u8>((bit_len >> (i * 8)) & 0xFFu);
    }

    for (std::size_t off = 0; off < padded_len; off += 64u) {
        u32 w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<u32>(buf[off + i * 4 + 0]) << 24) |
                   (static_cast<u32>(buf[off + i * 4 + 1]) << 16) |
                   (static_cast<u32>(buf[off + i * 4 + 2]) << 8)  |
                   (static_cast<u32>(buf[off + i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            const u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const u32 S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const u32 ch = (e & f) ^ ((~e) & g);
            const u32 t1 = hh + S1 + ch + k[i] + w[i];
            const u32 S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const u32 maj = (a & b) ^ (a & c) ^ (b & c);
            const u32 t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    char hex[65]{};
    for (int i = 0; i < 8; ++i) {
        std::snprintf(hex + i * 8, 9, "%08x", h[i]);
    }
    return hex;
}

DiscVerifyResult verify_spyro3_disc(const std::filesystem::path& disc_path) {
    DiscVerifyResult r;
    auto fail = [&](int code, std::initializer_list<std::string> lines) {
        r.code = code;
        r.lines.assign(lines.begin(), lines.end());
        return r;
    };

    PsxDisc disc;
    std::string err;
    if (!disc.open(disc_path, &err)) {
        return fail(1, {"[VERIFY FAILED] " + err});
    }
    if (disc.find_file("SCES_028.35")) {
        return fail(2, {"[VERIFY FAILED] Detected Spyro 3 PAL (SCES_028.35).",
                        "  This recompilation targets Spyro: Year of the Dragon NTSC-U v1.1 (SCUS_944.67 Rev 1)."});
    }
    auto exe_entry = disc.find_file("SCUS_944.67");
    if (!exe_entry) {
        return fail(2, {"[VERIFY FAILED] SCUS_944.67 was not found on this disc.",
                        "  Please select a valid Spyro: Year of the Dragon (USA, v1.1 / Rev 1) .bin or .cue image."});
    }
    if (!disc.find_file("WAD.WAD") || !disc.find_file("SPEECH.STR")) {
        return fail(3, {"[VERIFY FAILED] Disc is missing WAD.WAD or SPEECH.STR (incomplete dump)."});
    }
    std::vector<u8> raw;
    if (!disc.read_file(*exe_entry, raw)) {
        return fail(4, {"[VERIFY FAILED] Could not read SCUS_944.67 from disc image."});
    }
    PsxExe exe;
    if (!PsxExe::load_from_bytes(raw, exe, &err)) {
        return fail(4, {"[VERIFY FAILED] Invalid PS-X executable: " + err});
    }
    const std::string sha = sha256_hex(raw.data(), raw.size());
    if (sha != kSpyro3NtscV11ExeSha256) {
        return fail(5, {"[VERIFY FAILED] Found SCUS_944.67, but its SHA-256 does not match NTSC-U v1.1 (Rev 1).",
                        "  Got     : " + sha + " (" + std::to_string(raw.size()) + " bytes)",
                        std::string("  Expected: ") + kSpyro3NtscV11ExeSha256 + " (380928 bytes)",
                        "  Note: You may have Spyro 3 USA v1.0 (Rev 0); please use USA v1.1 (Rev 1)."});
    }
    r.code = 0;
    r.lines = {"[VERIFY OK] Spyro: Year of the Dragon (NTSC-U v1.1 / SCUS_944.67)",
               std::string("  Format  : ") + (disc.is_raw_2352() ? "MODE2/2352 raw BIN" : "ISO 2048"),
               "  SHA-256 : " + sha,
               "  Assets  : WAD.WAD + SPEECH.STR verified"};
    return r;
}

} // namespace spyro3

#include "common/disc_verify.hpp"
#include "common/psx_disc.hpp"
#include "common/psx_exe.hpp"
#include "common/spyro_wad.hpp"
#include "mips/decoder.hpp"
#include "recomp/analyzer.hpp"
#include "recomp/emitter.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

using namespace spyro3;

void print_usage() {
    std::cout
        << "spyro3_recomp - Ground-up PS1 static recompiler for Spyro: Year of the Dragon\n\n"
        << "Usage:\n"
        << "  spyro3_recomp verify    <disc.bin | disc.cue>\n"
        << "  spyro3_recomp inspect   <disc.bin | disc.cue> [--scan-overlays]\n"
        << "  spyro3_recomp extract   <disc.bin | disc.cue> <out_dir>\n"
        << "  spyro3_recomp disasm    <disc.bin | SCUS_944.67> <hex_addr> [count]\n"
        << "  spyro3_recomp recompile <disc.bin | disc.cue | SCUS_944.67> <out_gen_dir>\n";
}

int cmd_verify(const std::filesystem::path& disc_path) {
    const DiscVerifyResult r = verify_spyro3_disc(disc_path);
    for (const auto& line : r.lines) {
        (r.ok() ? std::cout : std::cerr) << line << "\n";
    }
    return r.code;
}

bool load_exe_from_path_or_disc(const std::filesystem::path& path, PsxExe& out_exe, std::string& err) {
    // Try direct PS-X EXE first.
    if (PsxExe::load_from_file(path, out_exe, &err)) {
        return true;
    }

    // Otherwise open as PS1 disc image and extract SCUS_944.67.
    PsxDisc disc;
    if (!disc.open(path, &err)) {
        return false;
    }
    auto exe_entry = disc.find_file("SCUS_944.67");
    if (!exe_entry) {
        err = "Could not find SCUS_944.67 on disc image.";
        return false;
    }
    std::vector<u8> raw;
    if (!disc.read_file(*exe_entry, raw)) {
        err = "Failed to read SCUS_944.67 from disc image.";
        return false;
    }
    return PsxExe::load_from_bytes(raw, out_exe, &err);
}

int cmd_inspect(const std::filesystem::path& bin_path, bool scan_overlays) {
    PsxDisc disc;
    std::string err;
    if (!disc.open(bin_path, &err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    std::cout << "=== PS1 Disc Image ===\n";
    std::cout << "Format       : " << (disc.is_raw_2352() ? "MODE2/2352 raw BIN" : "ISO 2048") << "\n";
    std::cout << "System ID    : " << disc.system_id() << "\n";
    std::cout << "Volume Space : " << disc.volume_sectors() << " sectors\n";
    std::cout << "Files (" << disc.files().size() << "):\n";
    for (const auto& f : disc.files()) {
        std::printf("  %-4s %-30s LBA=%-7u Size=%10u bytes\n",
            f.is_dir ? "DIR" : "FILE", f.path.c_str(), f.lba, f.size);
    }

    if (auto exe_entry = disc.find_file("SCUS_944.67")) {
        std::vector<u8> raw;
        PsxExe exe;
        if (disc.read_file(*exe_entry, raw) && PsxExe::load_from_bytes(raw, exe, &err)) {
            std::cout << "\n=== SCUS_944.67 (PS-X EXE) ===\n";
            std::printf("  PC0    : 0x%08X\n", exe.header.pc0);
            std::printf("  GP0    : 0x%08X\n", exe.header.gp0);
            std::printf("  Load   : 0x%08X .. 0x%08X (%zu bytes)\n", exe.load_start(), exe.load_end(), exe.payload.size());
            std::printf("  SP     : 0x%08X + 0x%08X\n", exe.header.s_addr, exe.header.s_size);
            std::printf("  Marker : %s\n", exe.header.marker.c_str());
        }
    }

    if (auto wad_entry = disc.find_file("WAD.WAD")) {
        SpyroWad wad;
        if (wad.parse_from_disc(disc, *wad_entry, &err)) {
            std::cout << "\n=== WAD.WAD ===\n";
            std::cout << "Top-level entries: " << wad.entries().size() << "\n";
            if (scan_overlays) {
                u32 overlay_hits = 0;
                u32 subwad_hits = 0;
                for (const auto& e : wad.entries()) {
                    if (e.size == 0) continue;
                    // Read first 16 KB to check sub-WAD table or direct MIPS overlay.
                    std::vector<u8> head;
                    const u64 probe_sz = std::min<u64>(e.size, 32768);
                    if (!disc.read_file_range(*wad_entry, e.offset, probe_sz, head)) continue;

                    std::vector<WadEntry> subs;
                    if (SpyroWad::try_parse_subwad_table(head, subs)) {
                        ++subwad_hits;
                        for (const auto& se : subs) {
                            if (se.size < 256 || se.size > 512 * 1024) continue;
                            std::vector<u8> sub_head;
                            if (disc.read_file_range(*wad_entry, static_cast<u64>(e.offset) + se.offset, std::min<u64>(se.size, 8192), sub_head)) {
                                if (SpyroWad::looks_like_mips_overlay(sub_head.data(), sub_head.size())) {
                                    ++overlay_hits;
                                }
                            }
                        }
                    } else if (SpyroWad::looks_like_mips_overlay(head.data(), head.size())) {
                        ++overlay_hits;
                    }
                }
                std::cout << "Detected sub-WAD containers : " << subwad_hits << "\n";
                std::cout << "Estimated MIPS code overlays: " << overlay_hits << "\n";
            }
        }
    }
    return 0;
}

int cmd_extract(const std::filesystem::path& bin_path, const std::filesystem::path& out_dir) {
    PsxDisc disc;
    std::string err;
    if (!disc.open(bin_path, &err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    std::filesystem::create_directories(out_dir);
    for (const char* name : {"SYSTEM.CNF", "SCUS_944.67"}) {
        auto entry = disc.find_file(name);
        if (!entry) {
            std::cerr << "Warning: missing " << name << "\n";
            continue;
        }
        std::vector<u8> data;
        if (!disc.read_file(*entry, data)) {
            std::cerr << "Error reading " << name << "\n";
            return 1;
        }
        std::ofstream out(out_dir / name, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        std::cout << "Extracted " << name << " (" << data.size() << " bytes) -> " << (out_dir / name).string() << "\n";
    }
    return 0;
}

int cmd_disasm(const std::filesystem::path& input_path, u32 start_addr, u32 count) {
    PsxExe exe;
    std::string err;
    if (!load_exe_from_path_or_disc(input_path, exe, err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }
    for (u32 i = 0; i < count; ++i) {
        const u32 pc = start_addr + i * 4;
        if (!exe.contains_addr(pc)) break;
        const u32 raw = exe.read_word(pc);
        const auto insn = mips::decode(raw, pc);
        std::printf("0x%08X:  %08X  %s\n", pc, raw, mips::disassemble(insn).c_str());
    }
    return 0;
}

int cmd_recompile(const std::filesystem::path& input_path, const std::filesystem::path& out_dir) {
    PsxExe exe;
    std::string err;
    if (!load_exe_from_path_or_disc(input_path, exe, err)) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    std::cout << "Analyzing SCUS_944.67 (0x" << std::hex << exe.load_start()
              << "..0x" << exe.load_end() << ", entry=0x" << exe.header.pc0 << std::dec << ")...\n";

    recomp::Analyzer analyzer;
    auto analysis = analyzer.analyze(exe);

    std::cout << "Discovered functions     : " << analysis.functions.size() << "\n";
    std::cout << "Reachable instructions   : " << analysis.total_instructions << "\n";
    std::cout << "Functions using GTE      : " << analysis.gte_functions << "\n";
    std::cout << "Functions w/ indirect jr : " << analysis.indirect_jump_functions << "\n";

    recomp::Emitter emitter;
    recomp::EmitOptions opts;
    if (!emitter.emit_project(exe, analysis, out_dir, opts, &err)) {
        std::cerr << "Emit error: " << err << "\n";
        return 1;
    }

    std::cout << "Generated C++20 recompilation output in: " << out_dir.string() << "\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }

    const std::string cmd = argv[1];
    if (cmd == "verify") {
        return cmd_verify(argv[2]);
    }
    if (cmd == "inspect") {
        bool scan_overlays = (argc >= 4 && std::string(argv[3]) == "--scan-overlays");
        return cmd_inspect(argv[2], scan_overlays);
    }
    if (cmd == "extract" && argc >= 4) {
        return cmd_extract(argv[2], argv[3]);
    }
    if (cmd == "disasm" && argc >= 4) {
        const u32 addr = static_cast<u32>(std::stoul(argv[3], nullptr, 16));
        const u32 count = (argc >= 5) ? static_cast<u32>(std::stoul(argv[4])) : 24u;
        return cmd_disasm(argv[2], addr, count);
    }
    if (cmd == "recompile" && argc >= 4) {
        return cmd_recompile(argv[2], argv[3]);
    }

    print_usage();
    return 1;
}

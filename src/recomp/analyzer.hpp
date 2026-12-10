#pragma once

#include "common/psx_exe.hpp"
#include "common/types.hpp"
#include "mips/instruction.hpp"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace spyro3::recomp {

struct RecompFunction {
    u32 start_addr = 0;
    u32 end_addr = 0; // Exclusive upper bound of contiguous span
    std::string name;
    std::vector<u32> insn_addrs;        // Sorted reachable instruction addresses in this function
    std::set<u32> internal_labels;      // Branch/jump targets inside this function
    std::set<u32> switch_targets;       // Detected jump-table targets inside this function
    std::set<u32> direct_callees;       // Direct JAL targets
    bool has_indirect_jump = false;
    bool has_gte = false;
    bool has_syscall = false;
};

struct AnalysisResult {
    std::map<u32, RecompFunction> functions;
    u32 total_instructions = 0;
    u32 gte_functions = 0;
    u32 indirect_jump_functions = 0;
};

class Analyzer {
public:
    AnalysisResult analyze(const PsxExe& exe) const;

private:
    std::set<u32> discover_function_starts(const PsxExe& exe) const;
    RecompFunction analyze_function(const PsxExe& exe, u32 start_addr, const std::set<u32>& all_starts) const;
};

} // namespace spyro3::recomp

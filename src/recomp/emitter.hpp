#pragma once

#include "common/psx_exe.hpp"
#include "recomp/analyzer.hpp"
#include <filesystem>
#include <ostream>
#include <string>

namespace spyro3::recomp {

struct EmitOptions {
    std::size_t functions_per_shard = 120;
    bool emit_disasm_comments = true;
};

class Emitter {
public:
    bool emit_project(
        const PsxExe& exe,
        const AnalysisResult& analysis,
        const std::filesystem::path& out_dir,
        const EmitOptions& opts = {},
        std::string* error_out = nullptr) const;

    // Exposed for unit testing single-function codegen.
    std::string emit_function_source(
        const PsxExe& exe,
        const RecompFunction& fn,
        const AnalysisResult& analysis,
        const EmitOptions& opts = {}) const;

private:
    void emit_single_insn(
        std::ostream& os,
        const mips::Instruction& insn,
        const char* indent,
        bool emit_comments) const;
};

} // namespace spyro3::recomp

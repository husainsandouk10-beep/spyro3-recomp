#include "recomp/emitter.hpp"
#include "mips/decoder.hpp"

#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace spyro3::recomp {

namespace {

std::string hex32(u32 v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08Xu", v);
    return std::string(buf);
}

std::string hex8_upper(u32 v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", v);
    return std::string(buf);
}

std::string reg_expr(u8 r) {
    if (r == 0) return "0u";
    return "ctx.r[" + std::to_string(r) + "]";
}

} // namespace

void Emitter::emit_single_insn(
    std::ostream& os,
    const mips::Instruction& insn,
    const char* indent,
    bool emit_comments) const {

    if (emit_comments) {
        os << indent << "// 0x" << hex8_upper(insn.pc) << ": " << mips::disassemble(insn) << "\n";
    }

    auto write_rd = [&](const std::string& expr) {
        if (insn.rd != 0) {
            os << indent << "ctx.r[" << static_cast<int>(insn.rd) << "] = " << expr << ";\n";
        }
    };
    auto write_rt = [&](const std::string& expr) {
        if (insn.rt != 0) {
            os << indent << "ctx.r[" << static_cast<int>(insn.rt) << "] = " << expr << ";\n";
        }
    };

    const std::string rs = reg_expr(insn.rs);
    const std::string rt = reg_expr(insn.rt);

    switch (insn.op) {
        case mips::Opcode::Nop:
            break;

        // Shifts
        case mips::Opcode::SLL:
            write_rd("(" + rt + " << " + std::to_string(insn.shamt) + "u)");
            break;
        case mips::Opcode::SRL:
            write_rd("(" + rt + " >> " + std::to_string(insn.shamt) + "u)");
            break;
        case mips::Opcode::SRA:
            write_rd("static_cast<u32>(static_cast<s32>(" + rt + ") >> " + std::to_string(insn.shamt) + ")");
            break;
        case mips::Opcode::SLLV:
            write_rd("(" + rt + " << (" + rs + " & 31u))");
            break;
        case mips::Opcode::SRLV:
            write_rd("(" + rt + " >> (" + rs + " & 31u))");
            break;
        case mips::Opcode::SRAV:
            write_rd("static_cast<u32>(static_cast<s32>(" + rt + ") >> (" + rs + " & 31u))");
            break;

        // HI/LO
        case mips::Opcode::MFHI:
            write_rd("ctx.hi");
            break;
        case mips::Opcode::MFLO:
            write_rd("ctx.lo");
            break;
        case mips::Opcode::MTHI:
            os << indent << "ctx.hi = " << rs << ";\n";
            break;
        case mips::Opcode::MTLO:
            os << indent << "ctx.lo = " << rs << ";\n";
            break;
        case mips::Opcode::MULT:
            os << indent << "{ s64 prod = static_cast<s64>(static_cast<s32>(" << rs << ")) * static_cast<s64>(static_cast<s32>(" << rt << ")); "
               << "ctx.lo = static_cast<u32>(prod); ctx.hi = static_cast<u32>(static_cast<u64>(prod) >> 32); }\n";
            break;
        case mips::Opcode::MULTU:
            os << indent << "{ u64 prod = static_cast<u64>(" << rs << ") * static_cast<u64>(" << rt << "); "
               << "ctx.lo = static_cast<u32>(prod); ctx.hi = static_cast<u32>(prod >> 32); }\n";
            break;
        case mips::Opcode::DIV:
            os << indent << "rt.mips_div(ctx, static_cast<s32>(" << rs << "), static_cast<s32>(" << rt << "));\n";
            break;
        case mips::Opcode::DIVU:
            os << indent << "rt.mips_divu(ctx, " << rs << ", " << rt << ");\n";
            break;

        // Register ALU
        case mips::Opcode::ADD:
        case mips::Opcode::ADDU:
            write_rd("(" + rs + " + " + rt + ")");
            break;
        case mips::Opcode::SUB:
        case mips::Opcode::SUBU:
            write_rd("(" + rs + " - " + rt + ")");
            break;
        case mips::Opcode::AND:
            write_rd("(" + rs + " & " + rt + ")");
            break;
        case mips::Opcode::OR:
            write_rd("(" + rs + " | " + rt + ")");
            break;
        case mips::Opcode::XOR:
            write_rd("(" + rs + " ^ " + rt + ")");
            break;
        case mips::Opcode::NOR:
            write_rd("~(" + rs + " | " + rt + ")");
            break;
        case mips::Opcode::SLT:
            write_rd("(static_cast<s32>(" + rs + ") < static_cast<s32>(" + rt + ") ? 1u : 0u)");
            break;
        case mips::Opcode::SLTU:
            write_rd("(" + rs + " < " + rt + " ? 1u : 0u)");
            break;

        // Immediate ALU
        case mips::Opcode::ADDI:
        case mips::Opcode::ADDIU:
            write_rt("(" + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + "))");
            break;
        case mips::Opcode::SLTI:
            write_rt("(static_cast<s32>(" + rs + ") < " + std::to_string(static_cast<s32>(insn.simm16)) + " ? 1u : 0u)");
            break;
        case mips::Opcode::SLTIU:
            write_rt("(" + rs + " < static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + ") ? 1u : 0u)");
            break;
        case mips::Opcode::ANDI:
            write_rt("(" + rs + " & " + hex32(insn.imm16) + ")");
            break;
        case mips::Opcode::ORI:
            write_rt("(" + rs + " | " + hex32(insn.imm16) + ")");
            break;
        case mips::Opcode::XORI:
            write_rt("(" + rs + " ^ " + hex32(insn.imm16) + ")");
            break;
        case mips::Opcode::LUI:
            write_rt(hex32(static_cast<u32>(insn.imm16) << 16));
            break;

        // Loads
        case mips::Opcode::LB:
            write_rt("static_cast<u32>(static_cast<s32>(static_cast<s8>(rt.read8(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + ")))))");
            break;
        case mips::Opcode::LBU:
            write_rt("static_cast<u32>(rt.read8(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + ")))");
            break;
        case mips::Opcode::LH:
            write_rt("static_cast<u32>(static_cast<s32>(static_cast<s16>(rt.read16(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + ")))))");
            break;
        case mips::Opcode::LHU:
            write_rt("static_cast<u32>(rt.read16(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + ")))");
            break;
        case mips::Opcode::LW:
            write_rt("rt.read32(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + "))");
            break;
        case mips::Opcode::LWL:
            write_rt("rt.mips_lwl(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + "), " + rt + ")");
            break;
        case mips::Opcode::LWR:
            write_rt("rt.mips_lwr(ctx, " + rs + " + static_cast<u32>(" + std::to_string(static_cast<s32>(insn.simm16)) + "), " + rt + ")");
            break;

        // Stores
        case mips::Opcode::SB:
            os << indent << "rt.write8(ctx, " << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16) << "), static_cast<u8>(" << rt << "));\n";
            break;
        case mips::Opcode::SH:
            os << indent << "rt.write16(ctx, " << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16) << "), static_cast<u16>(" << rt << "));\n";
            break;
        case mips::Opcode::SW:
            os << indent << "rt.write32(ctx, " << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16) << "), " << rt << ");\n";
            break;
        case mips::Opcode::SWL:
            os << indent << "rt.mips_swl(ctx, " << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16) << "), " << rt << ");\n";
            break;
        case mips::Opcode::SWR:
            os << indent << "rt.mips_swr(ctx, " << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16) << "), " << rt << ");\n";
            break;

        // COP0
        case mips::Opcode::MFC0:
            write_rt("ctx.cop0[" + std::to_string(insn.rd) + "]");
            break;
        case mips::Opcode::MTC0:
            os << indent << "ctx.cop0[" << static_cast<int>(insn.rd) << "] = " << rt << ";\n";
            break;
        case mips::Opcode::RFE:
            os << indent << "rt.cop0_rfe(ctx);\n";
            break;

        // COP2 (GTE)
        case mips::Opcode::MFC2:
            write_rt("ctx.gte.read_data(" + std::to_string(insn.rd) + ")");
            break;
        case mips::Opcode::CFC2:
            write_rt("ctx.gte.read_ctrl(" + std::to_string(insn.rd) + ")");
            break;
        case mips::Opcode::MTC2:
            os << indent << "ctx.gte.write_data(" << static_cast<int>(insn.rd) << ", " << rt << ");\n";
            break;
        case mips::Opcode::CTC2:
            os << indent << "ctx.gte.write_ctrl(" << static_cast<int>(insn.rd) << ", " << rt << ");\n";
            break;
        case mips::Opcode::LWC2:
            os << indent << "ctx.gte.write_data(" << static_cast<int>(insn.rt) << ", rt.read32(ctx, "
               << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16) << ")));\n";
            break;
        case mips::Opcode::SWC2:
            os << indent << "rt.write32(ctx, " << rs << " + static_cast<u32>(" << static_cast<s32>(insn.simm16)
               << "), ctx.gte.read_data(" << static_cast<int>(insn.rt) << "));\n";
            break;
        case mips::Opcode::GTE_CMD:
            os << indent << "ctx.gte.execute(" << hex32(insn.gte_cmd) << ");\n";
            break;

        // System
        case mips::Opcode::SYSCALL:
            os << indent << "rt.handle_syscall(ctx, " << hex32(insn.pc) << ");\n";
            break;
        case mips::Opcode::BREAK:
            os << indent << "rt.handle_break(ctx, " << hex32(insn.pc) << ");\n";
            break;

        default:
            os << indent << "// Unhandled opcode in single_insn: " << mips::disassemble(insn) << "\n";
            break;
    }
}

std::string Emitter::emit_function_source(
    const PsxExe& exe,
    const RecompFunction& fn,
    const AnalysisResult& analysis,
    const EmitOptions& opts) const {

    std::ostringstream os;
    os << "void " << fn.name << "(runtime::Runtime& rt, runtime::CpuContext& ctx) {\n";
    os << "    if (!rt.enter_function(ctx, " << hex32(fn.start_addr) << ")) return;\n";
    os << "    const u32 entry_ra = ctx.r[31];\n";
    os << "    (void)entry_ra;\n";

    std::set<u32> addr_set(fn.insn_addrs.begin(), fn.insn_addrs.end());

    for (std::size_t i = 0; i < fn.insn_addrs.size(); ++i) {
        const u32 pc = fn.insn_addrs[i];

        if (fn.internal_labels.count(pc)) {
            os << "L_" << hex8_upper(pc) << ":\n";
        }

        const auto insn = mips::decode(exe.read_word(pc), pc);

        if (!insn.has_delay_slot()) {
            emit_single_insn(os, insn, "    ", opts.emit_disasm_comments);
            continue;
        }

        // Branch / jump with delay slot
        const bool has_ds = exe.contains_addr(pc + 4);
        const auto ds = has_ds ? mips::decode(exe.read_word(pc + 4), pc + 4) : mips::decode(0, pc + 4);

        if (opts.emit_disasm_comments) {
            os << "    // 0x" << hex8_upper(pc) << ": " << mips::disassemble(insn) << "\n";
        }

        const std::string rs = reg_expr(insn.rs);
        const std::string rt_reg = reg_expr(insn.rt);

        if (insn.is_conditional_branch()) {
            std::string cond;
            switch (insn.op) {
                case mips::Opcode::BEQ:    cond = "(" + rs + " == " + rt_reg + ")"; break;
                case mips::Opcode::BNE:    cond = "(" + rs + " != " + rt_reg + ")"; break;
                case mips::Opcode::BLEZ:   cond = "(static_cast<s32>(" + rs + ") <= 0)"; break;
                case mips::Opcode::BGTZ:   cond = "(static_cast<s32>(" + rs + ") > 0)"; break;
                case mips::Opcode::BLTZ:
                case mips::Opcode::BLTZAL: cond = "(static_cast<s32>(" + rs + ") < 0)"; break;
                case mips::Opcode::BGEZ:
                case mips::Opcode::BGEZAL: cond = "(static_cast<s32>(" + rs + ") >= 0)"; break;
                default:                   cond = "false"; break;
            }

            os << "    {\n";
            os << "        const bool take = " << cond << ";\n";
            if (insn.op == mips::Opcode::BLTZAL || insn.op == mips::Opcode::BGEZAL) {
                os << "        ctx.r[31] = " << hex32(pc + 8) << ";\n";
            }
            emit_single_insn(os, ds, "        ", opts.emit_disasm_comments);
            const u32 target = insn.branch_target();
            if (addr_set.count(target)) {
                if (target <= pc) {
                    os << "        if (take) { if (!rt.check_loop_tick(ctx, " << hex32(pc) << ")) return; goto L_" << hex8_upper(target) << "; }\n";
                } else {
                    os << "        if (take) goto L_" << hex8_upper(target) << ";\n";
                }
            } else {
                os << "        if (take) { rt.dispatch(ctx, " << hex32(target) << "); return; }\n";
            }
            os << "    }\n";
        } else if (insn.op == mips::Opcode::J) {
            emit_single_insn(os, ds, "    ", opts.emit_disasm_comments);
            const u32 target = insn.jump_target();
            if (addr_set.count(target)) {
                if (target <= pc) {
                    os << "    if (!rt.check_loop_tick(ctx, " << hex32(pc) << ")) return;\n";
                }
                os << "    goto L_" << hex8_upper(target) << ";\n";
            } else if (analysis.functions.count(target)) {
                os << "    fn_" << hex8_upper(target) << "(rt, ctx); return;\n";
            } else {
                os << "    rt.dispatch(ctx, " << hex32(target) << "); return;\n";
            }
        } else if (insn.op == mips::Opcode::JAL) {
            os << "    ctx.r[31] = " << hex32(pc + 8) << ";\n";
            emit_single_insn(os, ds, "    ", opts.emit_disasm_comments);
            const u32 target = insn.jump_target();
            if (analysis.functions.count(target)) {
                os << "    fn_" << hex8_upper(target) << "(rt, ctx);\n";
            } else {
                os << "    rt.dispatch(ctx, " << hex32(target) << ");\n";
            }
            os << "    if (ctx.halted) return;\n";
        } else if (insn.op == mips::Opcode::JALR) {
            os << "    {\n";
            os << "        const u32 target = " << rs << ";\n";
            if (insn.rd != 0) {
                os << "        ctx.r[" << static_cast<int>(insn.rd) << "] = " << hex32(pc + 8) << ";\n";
            }
            emit_single_insn(os, ds, "        ", opts.emit_disasm_comments);
            os << "        rt.dispatch(ctx, target);\n";
            os << "        if (ctx.halted) return;\n";
            os << "    }\n";
        } else if (insn.op == mips::Opcode::JR) {
            os << "    {\n";
            os << "        const u32 target = " << rs << ";\n";
            emit_single_insn(os, ds, "        ", opts.emit_disasm_comments);
            if (insn.rs == 31) {
                os << "        (void)target;\n";
                os << "        return;\n";
            } else if (!fn.switch_targets.empty()) {
                os << "        if (target == entry_ra) return;\n";
                os << "        switch (target) {\n";
                for (u32 st : fn.switch_targets) {
                    if (addr_set.count(st)) {
                        os << "            case " << hex32(st) << ": goto L_" << hex8_upper(st) << ";\n";
                    }
                }
                os << "            default: rt.dispatch(ctx, target); return;\n";
                os << "        }\n";
            } else {
                os << "        if (target == entry_ra) return;\n";
                os << "        rt.dispatch(ctx, target);\n";
                os << "        return;\n";
            }
            os << "    }\n";
        }

        // Skip the delay slot in linear order UNLESS another branch explicitly labels it.
        if (i + 1 < fn.insn_addrs.size() && fn.insn_addrs[i + 1] == pc + 4 && !fn.internal_labels.count(pc + 4)) {
            ++i;
        }
    }

    // If control can fall through past the last instruction into the immediately adjacent function, chain to it.
    if (!fn.insn_addrs.empty() && analysis.functions.count(fn.end_addr)) {
        const u32 last_pc = fn.insn_addrs.back();
        const auto last_insn = mips::decode(exe.read_word(last_pc), last_pc);
        bool ends_with_transfer = last_insn.is_unconditional_branch() || last_insn.op == mips::Opcode::BREAK;
        if (!ends_with_transfer && fn.insn_addrs.size() >= 2) {
            const u32 prev_pc = fn.insn_addrs[fn.insn_addrs.size() - 2];
            if (prev_pc + 4 == last_pc) {
                const auto prev_insn = mips::decode(exe.read_word(prev_pc), prev_pc);
                if (prev_insn.is_unconditional_branch()) {
                    ends_with_transfer = true;
                }
            }
        }
        if (!ends_with_transfer) {
            os << "    fn_" << hex8_upper(fn.end_addr) << "(rt, ctx);\n";
        }
    }

    os << "}\n";
    return os.str();
}

bool Emitter::emit_project(
    const PsxExe& exe,
    const AnalysisResult& analysis,
    const std::filesystem::path& out_dir,
    const EmitOptions& opts,
    std::string* error_out) const {

    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    if (ec) {
        if (error_out) *error_out = "Failed to create output directory: " + out_dir.string();
        return false;
    }

    // 1. Emit master header declaring all recompiled functions + table registration.
    {
        std::ofstream hdr(out_dir / "scus_94467.hpp");
        if (!hdr.is_open()) {
            if (error_out) *error_out = "Failed to write scus_94467.hpp";
            return false;
        }
        hdr << "#pragma once\n\n";
        hdr << "#include \"common/types.hpp\"\n";
        hdr << "#include \"runtime/runtime.hpp\"\n\n";
        hdr << "namespace spyro3::gen {\n\n";
        hdr << "void register_scus_94467_functions(runtime::Runtime& rt);\n\n";
        for (const auto& [addr, fn] : analysis.functions) {
            hdr << "void " << fn.name << "(runtime::Runtime& rt, runtime::CpuContext& ctx);\n";
        }
        hdr << "\n} // namespace spyro3::gen\n";
    }

    // 2. Collect function pointers in order and shard across multiple .cpp files.
    std::vector<const RecompFunction*> fn_list;
    fn_list.reserve(analysis.functions.size());
    for (const auto& [addr, fn] : analysis.functions) {
        fn_list.push_back(&fn);
    }

    std::vector<std::string> generated_files;
    const std::size_t per_shard = std::max<std::size_t>(1, opts.functions_per_shard);
    const std::size_t shard_count = (fn_list.size() + per_shard - 1) / per_shard;

    for (std::size_t s = 0; s < shard_count; ++s) {
        char fname[64];
        std::snprintf(fname, sizeof(fname), "scus_part_%03zu.cpp", s);
        generated_files.push_back(fname);

        std::ofstream src(out_dir / fname);
        if (!src.is_open()) {
            if (error_out) *error_out = std::string("Failed to write ") + fname;
            return false;
        }

        src << "#include \"scus_94467.hpp\"\n\n";
        src << "namespace spyro3::gen {\n\n";

        const std::size_t begin = s * per_shard;
        const std::size_t end = std::min(fn_list.size(), begin + per_shard);
        for (std::size_t i = begin; i < end; ++i) {
            src << emit_function_source(exe, *fn_list[i], analysis, opts) << "\n";
        }

        src << "} // namespace spyro3::gen\n";
    }

    // 3. Emit dispatch table registration file.
    {
        const std::string reg_name = "scus_94467_table.cpp";
        generated_files.push_back(reg_name);
        std::ofstream reg(out_dir / reg_name);
        if (!reg.is_open()) {
            if (error_out) *error_out = "Failed to write scus_94467_table.cpp";
            return false;
        }

        reg << "#include \"scus_94467.hpp\"\n\n";
        reg << "namespace spyro3::gen {\n\n";
        reg << "void register_scus_94467_functions(runtime::Runtime& rt) {\n";
        for (const auto& [addr, fn] : analysis.functions) {
            reg << "    rt.register_function(" << hex32(addr) << ", &" << fn.name << ");\n";
        }
        reg << "}\n\n";
        reg << "} // namespace spyro3::gen\n";
    }

    // 4. Emit CMake manifest so CMakeLists.txt can build spyro3_game automatically.
    {
        std::ofstream cmake(out_dir / "scus_94467_manifest.cmake");
        if (!cmake.is_open()) {
            if (error_out) *error_out = "Failed to write scus_94467_manifest.cmake";
            return false;
        }
        cmake << "# Auto-generated by spyro3_recomp\n";
        cmake << "set(SPYRO3_GENERATED_SOURCES\n";
        for (const auto& f : generated_files) {
            cmake << "    \"${CMAKE_CURRENT_SOURCE_DIR}/generated/" << f << "\"\n";
        }
        cmake << ")\n";
    }

    return true;
}

} // namespace spyro3::recomp

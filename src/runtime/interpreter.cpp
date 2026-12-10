#include "runtime/interpreter.hpp"
#include "mips/decoder.hpp"
#include "runtime/runtime.hpp"

#include <cstdio>

namespace spyro3::runtime {

void Interpreter::exec_non_branch(CpuContext& ctx, Memory& mem, BiosHle& bios, u32 raw, u32 pc) {
    const auto insn = mips::decode(raw, pc);
    auto set_reg = [&](u8 reg, u32 val) {
        if (reg != 0) ctx.r[reg] = val;
    };

    const u32 rs = ctx.r[insn.rs];
    const u32 rt = ctx.r[insn.rt];
    const s32 s_imm = static_cast<s32>(insn.simm16);
    const u32 eff = rs + static_cast<u32>(s_imm);

    switch (insn.op) {
        case mips::Opcode::Nop: break;
        case mips::Opcode::SLL:  set_reg(insn.rd, rt << insn.shamt); break;
        case mips::Opcode::SRL:  set_reg(insn.rd, rt >> insn.shamt); break;
        case mips::Opcode::SRA:  set_reg(insn.rd, static_cast<u32>(static_cast<s32>(rt) >> insn.shamt)); break;
        case mips::Opcode::SLLV: set_reg(insn.rd, rt << (rs & 31u)); break;
        case mips::Opcode::SRLV: set_reg(insn.rd, rt >> (rs & 31u)); break;
        case mips::Opcode::SRAV: set_reg(insn.rd, static_cast<u32>(static_cast<s32>(rt) >> (rs & 31u))); break;

        case mips::Opcode::MFHI: set_reg(insn.rd, ctx.hi); break;
        case mips::Opcode::MFLO: set_reg(insn.rd, ctx.lo); break;
        case mips::Opcode::MTHI: ctx.hi = rs; break;
        case mips::Opcode::MTLO: ctx.lo = rs; break;

        case mips::Opcode::MULT: {
            const s64 prod = static_cast<s64>(static_cast<s32>(rs)) * static_cast<s64>(static_cast<s32>(rt));
            ctx.lo = static_cast<u32>(prod);
            ctx.hi = static_cast<u32>(static_cast<u64>(prod) >> 32);
            break;
        }
        case mips::Opcode::MULTU: {
            const u64 prod = static_cast<u64>(rs) * static_cast<u64>(rt);
            ctx.lo = static_cast<u32>(prod);
            ctx.hi = static_cast<u32>(prod >> 32);
            break;
        }
        case mips::Opcode::DIV:
            Runtime::mips_div(ctx, static_cast<s32>(rs), static_cast<s32>(rt));
            break;
        case mips::Opcode::DIVU:
            Runtime::mips_divu(ctx, rs, rt);
            break;

        case mips::Opcode::ADD:
        case mips::Opcode::ADDU: set_reg(insn.rd, rs + rt); break;
        case mips::Opcode::SUB:
        case mips::Opcode::SUBU: set_reg(insn.rd, rs - rt); break;
        case mips::Opcode::AND:  set_reg(insn.rd, rs & rt); break;
        case mips::Opcode::OR:   set_reg(insn.rd, rs | rt); break;
        case mips::Opcode::XOR:  set_reg(insn.rd, rs ^ rt); break;
        case mips::Opcode::NOR:  set_reg(insn.rd, ~(rs | rt)); break;
        case mips::Opcode::SLT:  set_reg(insn.rd, static_cast<s32>(rs) < static_cast<s32>(rt) ? 1u : 0u); break;
        case mips::Opcode::SLTU: set_reg(insn.rd, rs < rt ? 1u : 0u); break;

        case mips::Opcode::ADDI:
        case mips::Opcode::ADDIU: set_reg(insn.rt, rs + static_cast<u32>(s_imm)); break;
        case mips::Opcode::SLTI:  set_reg(insn.rt, static_cast<s32>(rs) < s_imm ? 1u : 0u); break;
        case mips::Opcode::SLTIU: set_reg(insn.rt, rs < static_cast<u32>(s_imm) ? 1u : 0u); break;
        case mips::Opcode::ANDI:  set_reg(insn.rt, rs & insn.imm16); break;
        case mips::Opcode::ORI:   set_reg(insn.rt, rs | insn.imm16); break;
        case mips::Opcode::XORI:  set_reg(insn.rt, rs ^ insn.imm16); break;
        case mips::Opcode::LUI:   set_reg(insn.rt, static_cast<u32>(insn.imm16) << 16); break;

        case mips::Opcode::LB:  set_reg(insn.rt, static_cast<u32>(static_cast<s32>(static_cast<s8>(mem.read8(eff))))); break;
        case mips::Opcode::LBU: set_reg(insn.rt, static_cast<u32>(mem.read8(eff))); break;
        case mips::Opcode::LH:  set_reg(insn.rt, static_cast<u32>(static_cast<s32>(static_cast<s16>(mem.read16(eff))))); break;
        case mips::Opcode::LHU: set_reg(insn.rt, static_cast<u32>(mem.read16(eff))); break;
        case mips::Opcode::LW:  set_reg(insn.rt, mem.read32(eff)); break;
        case mips::Opcode::LWL: {
            const u32 aligned = mem.read32(eff & ~3u);
            const u32 shift = (3u - (eff & 3u)) * 8u;
            const u32 mask = 0x00FFFFFFu >> ((eff & 3u) * 8u);
            set_reg(insn.rt, (rt & mask) | (aligned << shift));
            break;
        }
        case mips::Opcode::LWR: {
            const u32 aligned = mem.read32(eff & ~3u);
            const u32 shift = (eff & 3u) * 8u;
            const u32 mask = 0xFFFFFF00u << ((3u - (eff & 3u)) * 8u);
            set_reg(insn.rt, (rt & mask) | (aligned >> shift));
            break;
        }

        case mips::Opcode::SB: mem.write8(eff, static_cast<u8>(rt)); break;
        case mips::Opcode::SH: mem.write16(eff, static_cast<u16>(rt)); break;
        case mips::Opcode::SW: mem.write32(eff, rt); break;
        case mips::Opcode::SWL: {
            const u32 a = eff & ~3u;
            const u32 cur = mem.read32(a);
            const u32 shift = (3u - (eff & 3u)) * 8u;
            const u32 mask = 0xFFFFFF00u << ((eff & 3u) * 8u);
            mem.write32(a, (cur & mask) | (rt >> shift));
            break;
        }
        case mips::Opcode::SWR: {
            const u32 a = eff & ~3u;
            const u32 cur = mem.read32(a);
            const u32 shift = (eff & 3u) * 8u;
            const u32 mask = 0x00FFFFFFu >> ((3u - (eff & 3u)) * 8u);
            mem.write32(a, (cur & mask) | (rt << shift));
            break;
        }

        case mips::Opcode::MFC0: set_reg(insn.rt, ctx.cop0[insn.rd]); break;
        case mips::Opcode::MTC0: ctx.cop0[insn.rd] = rt; break;
        case mips::Opcode::RFE:
            ctx.cop0[12] = (ctx.cop0[12] & ~0x0Fu) | ((ctx.cop0[12] >> 2) & 0x0Fu);
            break;

        case mips::Opcode::MFC2: set_reg(insn.rt, ctx.gte.read_data(insn.rd)); break;
        case mips::Opcode::CFC2: set_reg(insn.rt, ctx.gte.read_ctrl(insn.rd)); break;
        case mips::Opcode::MTC2: ctx.gte.write_data(insn.rd, rt); break;
        case mips::Opcode::CTC2: ctx.gte.write_ctrl(insn.rd, rt); break;
        case mips::Opcode::LWC2: ctx.gte.write_data(insn.rt, mem.read32(eff)); break;
        case mips::Opcode::SWC2: mem.write32(eff, ctx.gte.read_data(insn.rt)); break;
        case mips::Opcode::GTE_CMD: ctx.gte.execute(insn.gte_cmd); break;

        case mips::Opcode::SYSCALL:
            bios.handle_syscall(ctx, mem, pc);
            break;
        case mips::Opcode::BREAK:
            fault_kind_ = 1; fault_pc_ = pc; fault_raw_ = raw;
            ctx.halted = true;
            break;
        default:
            std::fprintf(stderr, "[INTERP] Invalid instruction 0x%08X at 0x%08X\n", raw, pc);
            fault_kind_ = 2; fault_pc_ = pc; fault_raw_ = raw;
            ctx.halted = true;
            break;
    }
    ctx.r[0] = 0;
}

void Interpreter::step(CpuContext& ctx, Memory& mem, BiosHle& bios, Runtime* rt) {
    if (ctx.halted) return;

    if (bios.try_handle_vector(ctx, mem, ctx.pc)) {
        ctx.pc = ctx.r[31];
        return;
    }

    const u32 pc = ctx.pc;
    const u32 raw = mem.read32(pc);
    const auto insn = mips::decode(raw, pc);
    ++ctx.insn_count;

    if (!insn.has_delay_slot()) {
        exec_non_branch(ctx, mem, bios, raw, pc);
        ctx.pc = pc + 4;
        return;
    }

    const u32 rs = ctx.r[insn.rs];
    const u32 rt_val = ctx.r[insn.rt];
    bool take = false;
    u32 next_pc = pc + 8;

    switch (insn.op) {
        case mips::Opcode::BEQ:    take = (rs == rt_val); next_pc = insn.branch_target(); break;
        case mips::Opcode::BNE:    take = (rs != rt_val); next_pc = insn.branch_target(); break;
        case mips::Opcode::BLEZ:   take = (static_cast<s32>(rs) <= 0); next_pc = insn.branch_target(); break;
        case mips::Opcode::BGTZ:   take = (static_cast<s32>(rs) > 0); next_pc = insn.branch_target(); break;
        case mips::Opcode::BLTZ:   take = (static_cast<s32>(rs) < 0); next_pc = insn.branch_target(); break;
        case mips::Opcode::BGEZ:   take = (static_cast<s32>(rs) >= 0); next_pc = insn.branch_target(); break;
        case mips::Opcode::BLTZAL: take = (static_cast<s32>(rs) < 0); next_pc = insn.branch_target(); ctx.r[31] = pc + 8; break;
        case mips::Opcode::BGEZAL: take = (static_cast<s32>(rs) >= 0); next_pc = insn.branch_target(); ctx.r[31] = pc + 8; break;
        case mips::Opcode::J:      take = true; next_pc = insn.jump_target(); break;
        case mips::Opcode::JAL:    take = true; next_pc = insn.jump_target(); ctx.r[31] = pc + 8; break;
        case mips::Opcode::JR:     take = true; next_pc = rs; break;
        case mips::Opcode::JALR:   take = true; next_pc = rs; if (insn.rd != 0) ctx.r[insn.rd] = pc + 8; break;
        default: break;
    }

    // Execute delay slot instruction.
    const u32 ds_raw = mem.read32(pc + 4);
    exec_non_branch(ctx, mem, bios, ds_raw, pc + 4);
    ++ctx.insn_count;

    // If an overlay calls a statically recompiled function in SCUS_944.67, run it natively!
    if (rt && take && (insn.op == mips::Opcode::JAL || insn.op == mips::Opcode::JALR) && rt->has_recompiled_function(next_pc)) {
        rt->dispatch(ctx, next_pc);
        ctx.pc = pc + 8;
        return;
    }

    ctx.pc = take ? next_pc : (pc + 8);
}

u64 Interpreter::run_until(CpuContext& ctx, Memory& mem, BiosHle& bios, u32 stop_pc, u64 max_steps, Runtime* rt) {
    u64 steps = 0;
    while (!ctx.halted && ctx.pc != stop_pc && (max_steps == 0 || steps < max_steps)) {
        step(ctx, mem, bios, rt);
        ++steps;
        if (rt && (steps & 0xFFu) == 0) {
            rt->tick_from_interpreter(ctx);
        }
    }
    return steps;
}

} // namespace spyro3::runtime

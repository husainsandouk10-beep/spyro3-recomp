#pragma once

#include "common/types.hpp"
#include <string>

namespace spyro3::mips {

enum class Opcode : u16 {
    Invalid = 0,
    Nop,

    // SPECIAL (op == 0x00)
    SLL, SRL, SRA, SLLV, SRLV, SRAV,
    JR, JALR,
    SYSCALL, BREAK,
    MFHI, MTHI, MFLO, MTLO,
    MULT, MULTU, DIV, DIVU,
    ADD, ADDU, SUB, SUBU,
    AND, OR, XOR, NOR,
    SLT, SLTU,

    // REGIMM (op == 0x01)
    BLTZ, BGEZ, BLTZAL, BGEZAL,

    // Jumps & Branches
    J, JAL,
    BEQ, BNE, BLEZ, BGTZ,

    // Immediate ALU
    ADDI, ADDIU, SLTI, SLTIU,
    ANDI, ORI, XORI, LUI,

    // Loads & Stores
    LB, LH, LWL, LW, LBU, LHU, LWR,
    SB, SH, SWL, SW, SWR,
    LWC2, SWC2,

    // COP0
    MFC0, MTC0, RFE,

    // COP2 (GTE)
    MFC2, CFC2, MTC2, CTC2,
    GTE_CMD,
};

struct Instruction {
    u32 pc = 0;
    u32 raw = 0;
    Opcode op = Opcode::Invalid;

    u8 rs = 0;
    u8 rt = 0;
    u8 rd = 0;
    u8 shamt = 0;
    u16 imm16 = 0;
    s16 simm16 = 0;
    u32 target26 = 0; // raw 26-bit jump field
    u32 gte_cmd = 0;  // lower 25 bits of COP2 command

    bool is_conditional_branch() const {
        switch (op) {
            case Opcode::BEQ:
            case Opcode::BNE:
            case Opcode::BLEZ:
            case Opcode::BGTZ:
            case Opcode::BLTZ:
            case Opcode::BGEZ:
            case Opcode::BLTZAL:
            case Opcode::BGEZAL:
                return true;
            default:
                return false;
        }
    }

    bool is_direct_jump() const {
        return op == Opcode::J || op == Opcode::JAL;
    }

    bool is_indirect_jump() const {
        return op == Opcode::JR || op == Opcode::JALR;
    }

    bool is_call() const {
        return op == Opcode::JAL || op == Opcode::JALR || op == Opcode::BLTZAL || op == Opcode::BGEZAL;
    }

    bool is_return() const {
        return op == Opcode::JR && rs == 31;
    }

    bool has_delay_slot() const {
        return is_conditional_branch() || is_direct_jump() || is_indirect_jump();
    }

    // Unconditional control transfer (no fallthrough after delay slot)
    bool is_unconditional_branch() const {
        if (op == Opcode::J || op == Opcode::JR) return true;
        if (op == Opcode::BEQ && rs == rt) return true;
        if (op == Opcode::BGEZ && rs == 0) return true;
        if (op == Opcode::BLEZ && rs == 0) return true;
        return false;
    }

    u32 branch_target() const {
        return pc + 4u + (static_cast<u32>(static_cast<s32>(simm16)) << 2);
    }

    u32 jump_target() const {
        return ((pc + 4u) & 0xF0000000u) | (target26 << 2);
    }
};

const char* reg_name(u8 reg);
const char* opcode_name(Opcode op);
const char* gte_cmd_name(u32 cmd);

} // namespace spyro3::mips

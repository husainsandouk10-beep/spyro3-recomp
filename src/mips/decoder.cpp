#include "mips/decoder.hpp"

#include <cstdio>

namespace spyro3::mips {

const char* reg_name(u8 reg) {
    static constexpr const char* kNames[32] = {
        "$zero", "$at", "$v0", "$v1", "$a0", "$a1", "$a2", "$a3",
        "$t0",   "$t1", "$t2", "$t3", "$t4", "$t5", "$t6", "$t7",
        "$s0",   "$s1", "$s2", "$s3", "$s4", "$s5", "$s6", "$s7",
        "$t8",   "$t9", "$k0", "$k1", "$gp", "$sp", "$fp", "$ra"
    };
    return kNames[reg & 31u];
}

const char* opcode_name(Opcode op) {
    switch (op) {
        case Opcode::Invalid: return "invalid";
        case Opcode::Nop:     return "nop";
        case Opcode::SLL:     return "sll";
        case Opcode::SRL:     return "srl";
        case Opcode::SRA:     return "sra";
        case Opcode::SLLV:    return "sllv";
        case Opcode::SRLV:    return "srlv";
        case Opcode::SRAV:    return "srav";
        case Opcode::JR:      return "jr";
        case Opcode::JALR:    return "jalr";
        case Opcode::SYSCALL: return "syscall";
        case Opcode::BREAK:   return "break";
        case Opcode::MFHI:    return "mfhi";
        case Opcode::MTHI:    return "mthi";
        case Opcode::MFLO:    return "mflo";
        case Opcode::MTLO:    return "mtlo";
        case Opcode::MULT:    return "mult";
        case Opcode::MULTU:   return "multu";
        case Opcode::DIV:     return "div";
        case Opcode::DIVU:    return "divu";
        case Opcode::ADD:     return "add";
        case Opcode::ADDU:    return "addu";
        case Opcode::SUB:     return "sub";
        case Opcode::SUBU:    return "subu";
        case Opcode::AND:     return "and";
        case Opcode::OR:      return "or";
        case Opcode::XOR:     return "xor";
        case Opcode::NOR:     return "nor";
        case Opcode::SLT:     return "slt";
        case Opcode::SLTU:    return "sltu";
        case Opcode::BLTZ:    return "bltz";
        case Opcode::BGEZ:    return "bgez";
        case Opcode::BLTZAL:  return "bltzal";
        case Opcode::BGEZAL:  return "bgezal";
        case Opcode::J:       return "j";
        case Opcode::JAL:     return "jal";
        case Opcode::BEQ:     return "beq";
        case Opcode::BNE:     return "bne";
        case Opcode::BLEZ:    return "blez";
        case Opcode::BGTZ:    return "bgtz";
        case Opcode::ADDI:    return "addi";
        case Opcode::ADDIU:   return "addiu";
        case Opcode::SLTI:    return "slti";
        case Opcode::SLTIU:   return "sltiu";
        case Opcode::ANDI:    return "andi";
        case Opcode::ORI:     return "ori";
        case Opcode::XORI:    return "xori";
        case Opcode::LUI:     return "lui";
        case Opcode::LB:      return "lb";
        case Opcode::LH:      return "lh";
        case Opcode::LWL:     return "lwl";
        case Opcode::LW:      return "lw";
        case Opcode::LBU:     return "lbu";
        case Opcode::LHU:     return "lhu";
        case Opcode::LWR:     return "lwr";
        case Opcode::SB:      return "sb";
        case Opcode::SH:      return "sh";
        case Opcode::SWL:     return "swl";
        case Opcode::SW:      return "sw";
        case Opcode::SWR:     return "swr";
        case Opcode::LWC2:    return "lwc2";
        case Opcode::SWC2:    return "swc2";
        case Opcode::MFC0:    return "mfc0";
        case Opcode::MTC0:    return "mtc0";
        case Opcode::RFE:     return "rfe";
        case Opcode::MFC2:    return "mfc2";
        case Opcode::CFC2:    return "cfc2";
        case Opcode::MTC2:    return "mtc2";
        case Opcode::CTC2:    return "ctc2";
        case Opcode::GTE_CMD: return "cop2";
    }
    return "unknown";
}

const char* gte_cmd_name(u32 cmd) {
    switch (cmd & 0x3Fu) {
        case 0x01: return "RTPS";
        case 0x06: return "NCLIP";
        case 0x0C: return "OP";
        case 0x10: return "DPCS";
        case 0x11: return "INTPL";
        case 0x12: return "MVMVA";
        case 0x13: return "NCDS";
        case 0x14: return "CDP";
        case 0x16: return "NCDT";
        case 0x1B: return "NCCS";
        case 0x1C: return "CC";
        case 0x1E: return "NCS";
        case 0x20: return "NCT";
        case 0x28: return "SQR";
        case 0x29: return "DCPL";
        case 0x2A: return "DPCT";
        case 0x2D: return "AVSZ3";
        case 0x2E: return "AVSZ4";
        case 0x30: return "RTPT";
        case 0x3D: return "GPF";
        case 0x3E: return "GPL";
        case 0x3F: return "NCCT";
        default:   return "GTE_UNK";
    }
}

Instruction decode(u32 raw, u32 pc) {
    Instruction insn{};
    insn.pc = pc;
    insn.raw = raw;

    const u32 primary = (raw >> 26) & 0x3Fu;
    insn.rs = static_cast<u8>((raw >> 21) & 0x1Fu);
    insn.rt = static_cast<u8>((raw >> 16) & 0x1Fu);
    insn.rd = static_cast<u8>((raw >> 11) & 0x1Fu);
    insn.shamt = static_cast<u8>((raw >> 6) & 0x1Fu);
    insn.imm16 = static_cast<u16>(raw & 0xFFFFu);
    insn.simm16 = static_cast<s16>(insn.imm16);
    insn.target26 = raw & 0x03FFFFFFu;

    if (raw == 0) {
        insn.op = Opcode::Nop;
        return insn;
    }

    switch (primary) {
        case 0x00: { // SPECIAL
            const u32 funct = raw & 0x3Fu;
            switch (funct) {
                case 0x00: insn.op = Opcode::SLL; break;
                case 0x02: insn.op = Opcode::SRL; break;
                case 0x03: insn.op = Opcode::SRA; break;
                case 0x04: insn.op = Opcode::SLLV; break;
                case 0x06: insn.op = Opcode::SRLV; break;
                case 0x07: insn.op = Opcode::SRAV; break;
                case 0x08: insn.op = Opcode::JR; break;
                case 0x09: insn.op = Opcode::JALR; break;
                case 0x0C: insn.op = Opcode::SYSCALL; break;
                case 0x0D: insn.op = Opcode::BREAK; break;
                case 0x10: insn.op = Opcode::MFHI; break;
                case 0x11: insn.op = Opcode::MTHI; break;
                case 0x12: insn.op = Opcode::MFLO; break;
                case 0x13: insn.op = Opcode::MTLO; break;
                case 0x18: insn.op = Opcode::MULT; break;
                case 0x19: insn.op = Opcode::MULTU; break;
                case 0x1A: insn.op = Opcode::DIV; break;
                case 0x1B: insn.op = Opcode::DIVU; break;
                case 0x20: insn.op = Opcode::ADD; break;
                case 0x21: insn.op = Opcode::ADDU; break;
                case 0x22: insn.op = Opcode::SUB; break;
                case 0x23: insn.op = Opcode::SUBU; break;
                case 0x24: insn.op = Opcode::AND; break;
                case 0x25: insn.op = Opcode::OR; break;
                case 0x26: insn.op = Opcode::XOR; break;
                case 0x27: insn.op = Opcode::NOR; break;
                case 0x2A: insn.op = Opcode::SLT; break;
                case 0x2B: insn.op = Opcode::SLTU; break;
                default:   insn.op = Opcode::Invalid; break;
            }
            break;
        }
        case 0x01: { // REGIMM (PS1 R3000A exact bit decode)
            const bool is_bgez = (insn.rt & 1u) != 0;
            const bool is_link = (insn.rt & 0x1Eu) == 0x10u;
            if (is_link) {
                insn.op = is_bgez ? Opcode::BGEZAL : Opcode::BLTZAL;
            } else {
                insn.op = is_bgez ? Opcode::BGEZ : Opcode::BLTZ;
            }
            break;
        }
        case 0x02: insn.op = Opcode::J; break;
        case 0x03: insn.op = Opcode::JAL; break;
        case 0x04: insn.op = Opcode::BEQ; break;
        case 0x05: insn.op = Opcode::BNE; break;
        case 0x06: insn.op = Opcode::BLEZ; break;
        case 0x07: insn.op = Opcode::BGTZ; break;
        case 0x08: insn.op = Opcode::ADDI; break;
        case 0x09: insn.op = Opcode::ADDIU; break;
        case 0x0A: insn.op = Opcode::SLTI; break;
        case 0x0B: insn.op = Opcode::SLTIU; break;
        case 0x0C: insn.op = Opcode::ANDI; break;
        case 0x0D: insn.op = Opcode::ORI; break;
        case 0x0E: insn.op = Opcode::XORI; break;
        case 0x0F: insn.op = Opcode::LUI; break;
        case 0x10: { // COP0
            if (insn.rs == 0x00) {
                insn.op = Opcode::MFC0;
            } else if (insn.rs == 0x04) {
                insn.op = Opcode::MTC0;
            } else if ((insn.rs & 0x10u) != 0 && (raw & 0x3Fu) == 0x10u) {
                insn.op = Opcode::RFE;
            } else {
                insn.op = Opcode::Invalid;
            }
            break;
        }
        case 0x12: { // COP2 (GTE)
            if ((raw & (1u << 25)) != 0) {
                insn.op = Opcode::GTE_CMD;
                insn.gte_cmd = raw & 0x01FFFFFFu;
            } else {
                switch (insn.rs) {
                    case 0x00: insn.op = Opcode::MFC2; break;
                    case 0x02: insn.op = Opcode::CFC2; break;
                    case 0x04: insn.op = Opcode::MTC2; break;
                    case 0x06: insn.op = Opcode::CTC2; break;
                    default:   insn.op = Opcode::Invalid; break;
                }
            }
            break;
        }
        case 0x20: insn.op = Opcode::LB; break;
        case 0x21: insn.op = Opcode::LH; break;
        case 0x22: insn.op = Opcode::LWL; break;
        case 0x23: insn.op = Opcode::LW; break;
        case 0x24: insn.op = Opcode::LBU; break;
        case 0x25: insn.op = Opcode::LHU; break;
        case 0x26: insn.op = Opcode::LWR; break;
        case 0x28: insn.op = Opcode::SB; break;
        case 0x29: insn.op = Opcode::SH; break;
        case 0x2A: insn.op = Opcode::SWL; break;
        case 0x2B: insn.op = Opcode::SW; break;
        case 0x2E: insn.op = Opcode::SWR; break;
        case 0x32: insn.op = Opcode::LWC2; break;
        case 0x3A: insn.op = Opcode::SWC2; break;
        default:   insn.op = Opcode::Invalid; break;
    }

    return insn;
}

std::string disassemble(const Instruction& insn) {
    char buf[128];
    const char* name = opcode_name(insn.op);
    switch (insn.op) {
        case Opcode::Nop:
        case Opcode::RFE:
        case Opcode::SYSCALL:
        case Opcode::BREAK:
            std::snprintf(buf, sizeof(buf), "%s", name);
            break;

        case Opcode::SLL:
        case Opcode::SRL:
        case Opcode::SRA:
            std::snprintf(buf, sizeof(buf), "%s %s, %s, %u", name, reg_name(insn.rd), reg_name(insn.rt), insn.shamt);
            break;

        case Opcode::SLLV:
        case Opcode::SRLV:
        case Opcode::SRAV:
            std::snprintf(buf, sizeof(buf), "%s %s, %s, %s", name, reg_name(insn.rd), reg_name(insn.rt), reg_name(insn.rs));
            break;

        case Opcode::JR:
            std::snprintf(buf, sizeof(buf), "jr %s", reg_name(insn.rs));
            break;
        case Opcode::JALR:
            std::snprintf(buf, sizeof(buf), "jalr %s, %s", reg_name(insn.rd), reg_name(insn.rs));
            break;

        case Opcode::MFHI:
        case Opcode::MFLO:
            std::snprintf(buf, sizeof(buf), "%s %s", name, reg_name(insn.rd));
            break;
        case Opcode::MTHI:
        case Opcode::MTLO:
            std::snprintf(buf, sizeof(buf), "%s %s", name, reg_name(insn.rs));
            break;

        case Opcode::MULT:
        case Opcode::MULTU:
        case Opcode::DIV:
        case Opcode::DIVU:
            std::snprintf(buf, sizeof(buf), "%s %s, %s", name, reg_name(insn.rs), reg_name(insn.rt));
            break;

        case Opcode::ADD:
        case Opcode::ADDU:
        case Opcode::SUB:
        case Opcode::SUBU:
        case Opcode::AND:
        case Opcode::OR:
        case Opcode::XOR:
        case Opcode::NOR:
        case Opcode::SLT:
        case Opcode::SLTU:
            std::snprintf(buf, sizeof(buf), "%s %s, %s, %s", name, reg_name(insn.rd), reg_name(insn.rs), reg_name(insn.rt));
            break;

        case Opcode::J:
        case Opcode::JAL:
            std::snprintf(buf, sizeof(buf), "%s 0x%08X", name, insn.jump_target());
            break;

        case Opcode::BEQ:
        case Opcode::BNE:
            std::snprintf(buf, sizeof(buf), "%s %s, %s, 0x%08X", name, reg_name(insn.rs), reg_name(insn.rt), insn.branch_target());
            break;

        case Opcode::BLEZ:
        case Opcode::BGTZ:
        case Opcode::BLTZ:
        case Opcode::BGEZ:
        case Opcode::BLTZAL:
        case Opcode::BGEZAL:
            std::snprintf(buf, sizeof(buf), "%s %s, 0x%08X", name, reg_name(insn.rs), insn.branch_target());
            break;

        case Opcode::ADDI:
        case Opcode::ADDIU:
        case Opcode::SLTI:
        case Opcode::SLTIU:
            std::snprintf(buf, sizeof(buf), "%s %s, %s, %d", name, reg_name(insn.rt), reg_name(insn.rs), static_cast<int>(insn.simm16));
            break;

        case Opcode::ANDI:
        case Opcode::ORI:
        case Opcode::XORI:
            std::snprintf(buf, sizeof(buf), "%s %s, %s, 0x%04X", name, reg_name(insn.rt), reg_name(insn.rs), insn.imm16);
            break;

        case Opcode::LUI:
            std::snprintf(buf, sizeof(buf), "lui %s, 0x%04X", reg_name(insn.rt), insn.imm16);
            break;

        case Opcode::LB:
        case Opcode::LH:
        case Opcode::LWL:
        case Opcode::LW:
        case Opcode::LBU:
        case Opcode::LHU:
        case Opcode::LWR:
        case Opcode::SB:
        case Opcode::SH:
        case Opcode::SWL:
        case Opcode::SW:
        case Opcode::SWR:
            std::snprintf(buf, sizeof(buf), "%s %s, %d(%s)", name, reg_name(insn.rt), static_cast<int>(insn.simm16), reg_name(insn.rs));
            break;

        case Opcode::LWC2:
        case Opcode::SWC2:
            std::snprintf(buf, sizeof(buf), "%s $c2d%u, %d(%s)", name, insn.rt, static_cast<int>(insn.simm16), reg_name(insn.rs));
            break;

        case Opcode::MFC0:
        case Opcode::MTC0:
            std::snprintf(buf, sizeof(buf), "%s %s, $c0_%u", name, reg_name(insn.rt), insn.rd);
            break;

        case Opcode::MFC2:
        case Opcode::MTC2:
            std::snprintf(buf, sizeof(buf), "%s %s, $c2d%u", name, reg_name(insn.rt), insn.rd);
            break;

        case Opcode::CFC2:
        case Opcode::CTC2:
            std::snprintf(buf, sizeof(buf), "%s %s, $c2c%u", name, reg_name(insn.rt), insn.rd);
            break;

        case Opcode::GTE_CMD:
            std::snprintf(buf, sizeof(buf), "gte.%s (0x%07X)", gte_cmd_name(insn.gte_cmd), insn.gte_cmd);
            break;

        default:
            std::snprintf(buf, sizeof(buf), ".word 0x%08X", insn.raw);
            break;
    }
    return std::string(buf);
}

} // namespace spyro3::mips

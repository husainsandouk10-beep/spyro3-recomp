#pragma once

#include "mips/instruction.hpp"
#include <string>

namespace spyro3::mips {

Instruction decode(u32 raw, u32 pc);
std::string disassemble(const Instruction& insn);

} // namespace spyro3::mips

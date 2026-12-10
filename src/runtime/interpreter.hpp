#pragma once

#include "common/types.hpp"
#include "runtime/cpu_context.hpp"
#include "runtime/memory.hpp"
#include "runtime/bios_hle.hpp"

namespace spyro3::runtime {

class Runtime;

// Reference MIPS R3000A + COP0 + GTE interpreter.
// Used both for lockstep verification of statically recompiled functions
// and as a fallback executor for dynamic/unrecompiled overlay code.
class Interpreter {
public:
    void step(CpuContext& ctx, Memory& mem, BiosHle& bios, Runtime* rt = nullptr);

    // Executes until ctx.pc == stop_pc, ctx.halted is set, or max_steps is reached.
    u64 run_until(CpuContext& ctx, Memory& mem, BiosHle& bios, u32 stop_pc, u64 max_steps, Runtime* rt = nullptr);

private:
    void exec_non_branch(CpuContext& ctx, Memory& mem, BiosHle& bios, u32 raw, u32 pc);
};

} // namespace spyro3::runtime

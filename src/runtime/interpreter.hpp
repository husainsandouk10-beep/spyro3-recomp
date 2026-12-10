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

    // Set when the interpreter halts on BREAK (1) or an invalid instruction (2). take_fault() clears it.
    bool take_fault(u8& kind, u32& pc, u32& raw) {
        if (fault_kind_ == 0) return false;
        kind = fault_kind_; pc = fault_pc_; raw = fault_raw_;
        fault_kind_ = 0;
        return true;
    }

private:
    u8 fault_kind_ = 0;
    u32 fault_pc_ = 0;
    u32 fault_raw_ = 0;
    void exec_non_branch(CpuContext& ctx, Memory& mem, BiosHle& bios, u32 raw, u32 pc);
};

} // namespace spyro3::runtime

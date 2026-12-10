#pragma once

#include "common/types.hpp"
#include "runtime/gte.hpp"
#include <array>

namespace spyro3::runtime {

struct CpuContext {
    std::array<u32, 32> r{};
    u32 hi = 0;
    u32 lo = 0;
    u32 pc = 0;
    std::array<u32, 32> cop0{};
    Gte gte;

    bool halted = false;
    u64 insn_count = 0;

    void reset() {
        r.fill(0);
        hi = 0;
        lo = 0;
        pc = 0;
        cop0.fill(0);
        cop0[12] = 0x10900401u; // SR: CU0 + CU2 + IM2 (HW IRQ) + IEc enabled (BIOS post-boot state)
        cop0[15] = 0x00000002u; // PRId: R3000A
        gte.reset();
        halted = false;
        insn_count = 0;
    }
};

} // namespace spyro3::runtime

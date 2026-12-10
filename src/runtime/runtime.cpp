#include "runtime/runtime.hpp"
#include "mips/decoder.hpp"

#include <cstdio>

namespace spyro3::runtime {

Runtime::Runtime() {
    reset();
}

void Runtime::reset() {
    mem_.reset();
    bios_.reset();
    dispatch_calls_ = 0;
    fallback_calls_ = 0;
    irqs_delivered_ = 0;
    pad_hle_updates_ = 0;
    in_irq_ = false;
    pad_buf1_addr_ = 0;
    pad_buf2_addr_ = 0;
    pad_act1_addr_ = 0;
    pad_act1_len_ = 0;
    pad_act1_small_idx_ = 0;
    pad_act1_large_idx_ = 1;
    pad_com_active_ = false;
    pad1_state_ = PadState{};
}

void Runtime::update_pad1_state(const PadState& state) {
    pad1_state_ = state;
    mem_.sio0().set_pad1(state);
    write_pad_buffers();
}

void Runtime::read_pad1_rumble(u8& small_motor, u8& large_motor) const {
    small_motor = 0;
    large_motor = 0;
    if (!pad_com_active_ || pad_act1_len_ == 0 || !psx_is_ram_addr(pad_act1_addr_)) return;
    const u8* ram = mem_.ram_ptr();
    const u32 base = psx_phys_addr(pad_act1_addr_);
    if (pad_act1_small_idx_ < pad_act1_len_) {
        const u8 v = ram[(base + pad_act1_small_idx_) & (Memory::kRamSize - 1u)];
        small_motor = (v != 0) ? 255u : 0u; // PS1 small motor is 1-bit on/off
    }
    if (pad_act1_large_idx_ < pad_act1_len_) {
        large_motor = ram[(base + pad_act1_large_idx_) & (Memory::kRamSize - 1u)];
    }
}

void Runtime::write_pad_buffers() {
    if (!pad_com_active_) return;
    if (psx_is_ram_addr(pad_buf1_addr_)) {
        ++pad_hle_updates_;
        mem_.write8(pad_buf1_addr_ + 0, 0x00u); // Status: OK / Connected
        mem_.write8(pad_buf1_addr_ + 1, 0x73u); // DualShock Analog Controller (16 buttons + 2 sticks)
        mem_.write8(pad_buf1_addr_ + 2, static_cast<u8>(pad1_state_.buttons & 0xFFu));
        mem_.write8(pad_buf1_addr_ + 3, static_cast<u8>((pad1_state_.buttons >> 8) & 0xFFu));
        mem_.write8(pad_buf1_addr_ + 4, pad1_state_.rx);
        mem_.write8(pad_buf1_addr_ + 5, pad1_state_.ry);
        mem_.write8(pad_buf1_addr_ + 6, pad1_state_.lx);
        mem_.write8(pad_buf1_addr_ + 7, pad1_state_.ly);
    }
    if (psx_is_ram_addr(pad_buf2_addr_)) {
        mem_.write8(pad_buf2_addr_ + 0, 0xFFu); // Port 2 disconnected
    }
}

bool Runtime::try_handle_libpad_hle(CpuContext& ctx, u32 func_addr) {
    switch (func_addr) {
        case 0x8005CD94u: // PadInitDirect(buf1, buf2)
            pad_buf1_addr_ = ctx.r[4];
            pad_buf2_addr_ = ctx.r[5];
            pad_com_active_ = true;
            write_pad_buffers();
            ctx.r[2] = 1;
            return true;
        case 0x8005DD04u: // PadStartCom()
            pad_com_active_ = true;
            write_pad_buffers();
            ctx.r[2] = 1;
            return true;
        case 0x8005DD24u: // PadStopCom()
            pad_com_active_ = false;
            ctx.r[2] = 1;
            return true;
        case 0x8005DD44u: // PadGetState(port)
            ctx.r[2] = (ctx.r[4] == 0) ? 6u : 0u; // 6 = PadStateStable (DualShock ready), 0 = Disconnected
            return true;
        case 0x8005DE10u: { // PadInfoMode(port, term, offs)
            const u32 port = ctx.r[4];
            const u32 term = ctx.r[5];
            if (port != 0) { ctx.r[2] = 0; return true; }
            switch (term) {
                case 1: ctx.r[2] = 7u; break; // InfoModeCurID -> 7 (DualShock Analog)
                case 2: ctx.r[2] = 7u; break; // InfoModeCurExID -> 7 (DualShock)
                case 3: ctx.r[2] = 1u; break; // InfoModeCurExOffs -> 1 (Analog active)
                case 4: ctx.r[2] = 7u; break; // InfoModeIdTable -> 7
                default: ctx.r[2] = 1u; break;
            }
            return true;
        }
        case 0x8005DF08u: { // PadInfoAct(port, actno, term)
            const u32 port = ctx.r[4];
            const s32 actno = static_cast<s32>(ctx.r[5]);
            const u32 term = ctx.r[6];
            if (port != 0) { ctx.r[2] = 0; return true; }
            if (actno < 0) { ctx.r[2] = 2u; return true; } // 2 DualShock motors
            switch (term) {
                case 1: ctx.r[2] = 1u; break;                          // InfoActFunc: vibration
                case 2: ctx.r[2] = (actno == 0) ? 1u : 2u; break;      // InfoActSub: small / large
                case 3: ctx.r[2] = (actno == 0) ? 0u : 1u; break;      // InfoActSize: 1-bit / 8-bit
                case 4: ctx.r[2] = 10u; break;                         // InfoActCurr
                default: ctx.r[2] = 0u; break;
            }
            return true;
        }
        case 0x8005DFDCu: // PadSetMainMode(port, offs, lock)
            ctx.r[2] = 1;
            return true;
        case 0x8005E014u: // PadSetAct(port, data, len)
            if (ctx.r[4] == 0u) {
                pad_act1_addr_ = ctx.r[5];
                pad_act1_len_ = ctx.r[6];
            }
            ctx.r[2] = 1;
            return true;
        case 0x8005E05Cu: // PadSetActAlign(port, data)
            if (ctx.r[4] == 0u && psx_is_ram_addr(ctx.r[5])) {
                pad_act1_small_idx_ = 0xFFu;
                pad_act1_large_idx_ = 0xFFu;
                for (u8 i = 0; i < 6; ++i) {
                    const u8 v = mem_.read8(ctx.r[5] + i);
                    if (v == 0u) pad_act1_small_idx_ = i;
                    else if (v == 1u) pad_act1_large_idx_ = i;
                }
            }
            ctx.r[2] = 1;
            return true;
        default:
            return false;
    }
}

void Runtime::load_exe(const PsxExe& exe, CpuContext& ctx) {
    ctx.reset();
    mem_.load_psx_exe(exe);
    ctx.pc = exe.header.pc0;
    ctx.r[28] = exe.header.gp0;
    const u32 sp = exe.header.s_addr ? (exe.header.s_addr + exe.header.s_size) : 0x801FFFF0u;
    ctx.r[29] = sp;
    ctx.r[30] = sp;
    ctx.r[31] = 0xDEADBEEFu; // Sentinel return address for top-level entry
}

void Runtime::register_function(u32 addr, RecompFn fn) {
    fn_table_[addr] = fn;
}

bool Runtime::has_recompiled_function(u32 addr) const {
    if (!psx_is_ram_addr(addr)) return false;
    return fn_table_.find(psx_ram_vaddr(addr)) != fn_table_.end();
}

void Runtime::tick_from_interpreter(CpuContext& ctx) {
    if (ctx.halted) return;
    if (!in_irq_) {
        mem_.tick_hardware(384);
        deliver_pending_irq(ctx);
    }
}

void Runtime::deliver_pending_irq(CpuContext& ctx) {
    if (in_irq_ || ctx.halted) return;
    if (!mem_.irq_pending()) return;
    if ((ctx.cop0[12] & 0x0401u) != 0x0401u) return; // Interrupts masked in COP0 SR
    const u32 jb = bios_.hook_entry_int_addr();
    if (jb == 0) return;

    // Psy-Q HookEntryInt JMP_BUF layout:
    //   +0x00: return PC inside ResetCallback (right after setjmp)
    //   +0x04: SP, +0x08: FP, +0x0C..+0x28: S0..S7, +0x2C: GP
    // At (jmp_pc + 8), Psy-Q places `jal _intr_handler`.
    const u32 jmp_pc = mem_.read32(jb);
    const auto jal_insn = mips::decode(mem_.read32(jmp_pc + 8), jmp_pc + 8);
    if (jal_insn.op != mips::Opcode::JAL) return;
    const u32 handler_addr = jal_insn.jump_target();

    const bool is_vblank = (mem_.i_stat() & 1u) != 0;

    in_irq_ = true;
    ++irqs_delivered_;
    if (trace_calls_ && irqs_delivered_ <= 30) {
        std::printf("[IRQ #%llu] I_STAT=0x%04X I_MASK=0x%04X -> handler 0x%08X\n",
            static_cast<unsigned long long>(irqs_delivered_),
            mem_.i_stat(), mem_.i_mask(), handler_addr);
        std::fflush(stdout);
    }

    // Save interrupted CPU context (preserve main thread registers across IRQ)
    const CpuContext saved = ctx;
    const u32 irq_sp = mem_.read32(jb + 4);
    if (psx_is_ram_addr(irq_sp)) {
        ctx.r[29] = irq_sp;
        ctx.r[30] = mem_.read32(jb + 8);
    }
    ctx.r[28] = mem_.read32(jb + 0x2C);
    ctx.r[31] = 0xDEADBEEFu;

    // 1. Run BIOS SysEnqIntRP kernel interrupt chain (used by Sony libpad for DualShock polling).
    const auto int_rps = bios_.int_rps();
    for (const auto& rp : int_rps) {
        if (ctx.halted) break;
        const u32 func1 = mem_.read32(rp.struct_addr + 8);
        const u32 func2 = mem_.read32(rp.struct_addr + 4);
        if (func1 != 0) {
            ctx.r[2] = 0;
            ctx.r[31] = 0xDEADBEEFu;
            dispatch(ctx, func1);
            if (!ctx.halted && ctx.r[2] != 0 && func2 != 0) {
                ctx.r[31] = 0xDEADBEEFu;
                dispatch(ctx, func2);
            }
        }
    }

    // 1b. Run any queued asynchronous BIOS event callbacks (e.g. Memory Card SwCARD/HwCARD events).
    if (is_vblank && !ctx.halted && bios_.has_pending_callbacks()) {
        const auto cbs = bios_.take_pending_callbacks();
        for (u32 cb : cbs) {
            if (ctx.halted || cb == 0) break;
            ctx.r[31] = 0xDEADBEEFu;
            dispatch(ctx, cb);
        }
    }

    // 2. Dispatch Psy-Q's master IRQ handler (VBlank / DMA / CD-ROM callbacks)
    if (!ctx.halted && mem_.irq_pending()) {
        ctx.r[31] = 0xDEADBEEFu;
        auto it = fn_table_.find(handler_addr);
        if (it != fn_table_.end()) {
            it->second(*this, ctx);
        }
    }

    // Restore interrupted thread context (preserving halted flag & insn_count)
    const bool now_halted = ctx.halted;
    const u64 now_insns = ctx.insn_count;
    ctx = saved;
    ctx.halted = now_halted;
    ctx.insn_count = now_insns;
    in_irq_ = false;

    if (is_vblank && !ctx.halted) {
        write_pad_buffers();
        if (vblank_hook_) {
            vblank_hook_(*this, ctx);
        }
    }
}

bool Runtime::enter_function(CpuContext& ctx, u32 func_addr) {
    if (ctx.halted) return false;
    last_func_addr_ = func_addr;
    recent_calls_[recent_calls_pos_ & 31u] = func_addr;
    ++recent_calls_pos_;
    if (try_handle_libpad_hle(ctx, func_addr)) {
        return false; // Handled natively by DualShock HLE
    }
    ++dispatch_calls_;
    if (max_dispatch_calls_ > 0 && dispatch_calls_ > max_dispatch_calls_) {
        std::printf("[RUNTIME] Reached max calls (%llu) at 0x%08X, halting cleanly.\n",
            static_cast<unsigned long long>(max_dispatch_calls_), func_addr);
        ctx.halted = true;
        return false;
    }
    if (!in_irq_) {
        mem_.tick_hardware(64);
        deliver_pending_irq(ctx);
    } else {
        mem_.tick_fast_timers(32);
    }
    if (trace_calls_ && dispatch_calls_ <= 250) {
        std::printf("[FN #%llu] 0x%08X (a0=0x%08X, a1=0x%08X, sp=0x%08X, ra=0x%08X)\n",
            static_cast<unsigned long long>(dispatch_calls_), func_addr, ctx.r[4], ctx.r[5], ctx.r[29], ctx.r[31]);
        std::fflush(stdout);
    }
    return true;
}

bool Runtime::check_loop_tick(CpuContext& ctx, u32 pc) {
    if (ctx.halted) return false;
    ++ctx.insn_count;
    if (!in_irq_) {
        if (pc == 0x800597FCu) {
            // Psy-Q _v_wait VSync idle loop: advance hardware clock smoothly (128 cycles/iter)
            // so VSync never spuriously times out while active gameplay loops stay full-speed.
            if ((ctx.insn_count & 0x3Fu) == 0) {
                mem_.tick_hardware(8192);
                deliver_pending_irq(ctx);
            }
        } else if ((ctx.insn_count & 0xFFu) == 0) {
            mem_.tick_hardware(1024);
            deliver_pending_irq(ctx);
        }
    } else if ((ctx.insn_count & 0x0Fu) == 0) {
        mem_.tick_fast_timers(32);
    }
    if (max_dispatch_calls_ > 0 && ctx.insn_count > max_dispatch_calls_ * 1000ull) {
        std::printf("[RUNTIME] Loop watchdog reached at 0x%08X (ticks=%llu), halting cleanly.\n",
            pc, static_cast<unsigned long long>(ctx.insn_count));
        std::fflush(stdout);
        ctx.halted = true;
        return false;
    }
    return true;
}

void Runtime::dump_recent_calls() const {
    std::fprintf(stderr, "  call_depth=%u  dispatch_stack:", call_depth_);
    const u32 n = (call_depth_ < 64u) ? call_depth_ : 64u;
    for (u32 i = 0; i < n; ++i) {
        std::fprintf(stderr, " 0x%08X", dispatch_stack_[i]);
    }
    std::fprintf(stderr, "\n  recent_calls:");
    for (u32 i = 0; i < 16; ++i) {
        const u32 idx = (recent_calls_pos_ - 16u + i) & 31u;
        std::fprintf(stderr, " 0x%08X", recent_calls_[idx]);
    }
    std::fprintf(stderr, "\n");
}

void Runtime::dispatch(CpuContext& ctx, u32 target_addr) {
    if (ctx.halted) return;
    last_dispatch_addr_ = target_addr;
    if (target_addr == 0) {
        return; // Ignore NULL callback pointers cleanly
    }
    if (call_depth_ < 256u) {
        dispatch_stack_[call_depth_] = target_addr;
    }

    struct DepthGuard {
        u32& d;
        explicit DepthGuard(u32& x) : d(x) { ++d; }
        ~DepthGuard() { --d; }
    } depth_guard(call_depth_);

    if (call_depth_ > 180) {
        std::printf("[DEPTH=%u] dispatch -> 0x%08X (last_fn=0x%08X, pc=0x%08X, sp=0x%08X, ra=0x%08X)\n",
            call_depth_, target_addr, last_func_addr_, ctx.pc, ctx.r[29], ctx.r[31]);
        std::fflush(stdout);
        if (call_depth_ > 200) {
            std::printf("[RUNTIME] Recursion guard triggered, halting cleanly.\n");
            ctx.halted = true;
            return;
        }
    }

    ++dispatch_calls_;
    if (max_dispatch_calls_ > 0 && dispatch_calls_ > max_dispatch_calls_) {
        std::printf("[RUNTIME] Reached max dispatch calls (%llu), halting cleanly.\n",
            static_cast<unsigned long long>(max_dispatch_calls_));
        ctx.halted = true;
        return;
    }

    // Periodically tick PS1 hardware timers/CD-ROM/VBlank.
    mem_.tick_hardware(256);

    // 1. Intercept PS1 BIOS vectors (A0/B0/C0).
    if (bios_.try_handle_vector(ctx, mem_, target_addr)) {
        return;
    }

    // 2. Normalize KSEG0/KUSEG RAM addresses when looking up static functions.
    const u32 lookup_addr = psx_is_ram_addr(target_addr) ? psx_ram_vaddr(target_addr) : target_addr;
    if (trace_calls_ && dispatch_calls_ <= 200) {
        std::printf("[CALL #%llu] -> 0x%08X (a0=0x%08X, a1=0x%08X, sp=0x%08X)\n",
            static_cast<unsigned long long>(dispatch_calls_), lookup_addr, ctx.r[4], ctx.r[5], ctx.r[29]);
    }

    auto it = fn_table_.find(lookup_addr);
    if (it != fn_table_.end()) {
        it->second(*this, ctx);
        return;
    }

    // 3. Fallback to reference interpreter for uncompiled addresses (e.g., dynamic overlays or mid-fn jumps).
    if (allow_interp_fallback_ && psx_is_ram_addr(target_addr)) {
        ++fallback_calls_;
        if (trace_calls_ && fallback_calls_ <= 20) {
            std::printf("[OVERLAY/INTERP #%llu] PC=0x%08X ra=0x%08X sp=0x%08X\n",
                static_cast<unsigned long long>(fallback_calls_), lookup_addr, ctx.r[31], ctx.r[29]);
            std::fflush(stdout);
        }
        const u32 ret_addr = ctx.r[31];
        ctx.pc = lookup_addr;
        const u64 limit = (max_dispatch_calls_ == 0) ? 0ull : max_fallback_steps_;
        const u64 ran = interp_.run_until(ctx, mem_, bios_, ret_addr, limit, this);
        if (!ctx.halted && ctx.pc != ret_addr) {
            std::printf("[OVERLAY/INTERP] Watchdog reached at PC=0x%08X after %llu steps, halting cleanly.\n",
                ctx.pc, static_cast<unsigned long long>(ran));
            ctx.halted = true;
        }
        return;
    }

    std::printf("[RUNTIME] Unmapped dispatch target 0x%08X (ra=0x%08X)\n", target_addr, ctx.r[31]);
    ctx.halted = true;
}

u32 Runtime::mips_lwl(CpuContext&, u32 addr, u32 rt) {
    const u32 aligned = mem_.read32(addr & ~3u);
    const u32 shift = (3u - (addr & 3u)) * 8u;
    const u32 mask = 0x00FFFFFFu >> ((addr & 3u) * 8u);
    return (rt & mask) | (aligned << shift);
}

u32 Runtime::mips_lwr(CpuContext&, u32 addr, u32 rt) {
    const u32 aligned = mem_.read32(addr & ~3u);
    const u32 shift = (addr & 3u) * 8u;
    const u32 mask = 0xFFFFFF00u << ((3u - (addr & 3u)) * 8u);
    return (rt & mask) | (aligned >> shift);
}

void Runtime::mips_swl(CpuContext&, u32 addr, u32 rt) {
    const u32 a = addr & ~3u;
    const u32 cur = mem_.read32(a);
    const u32 shift = (3u - (addr & 3u)) * 8u;
    const u32 mask = 0xFFFFFF00u << ((addr & 3u) * 8u);
    mem_.write32(a, (cur & mask) | (rt >> shift));
}

void Runtime::mips_swr(CpuContext&, u32 addr, u32 rt) {
    const u32 a = addr & ~3u;
    const u32 cur = mem_.read32(a);
    const u32 shift = (addr & 3u) * 8u;
    const u32 mask = 0x00FFFFFFu >> ((3u - (addr & 3u)) * 8u);
    mem_.write32(a, (cur & mask) | (rt << shift));
}

void Runtime::mips_div(CpuContext& ctx, s32 lhs, s32 rhs) {
    if (rhs == 0) {
        ctx.hi = static_cast<u32>(lhs);
        ctx.lo = (lhs >= 0) ? 0xFFFFFFFFu : 0x00000001u;
    } else if (static_cast<u32>(lhs) == 0x80000000u && rhs == -1) {
        ctx.lo = 0x80000000u;
        ctx.hi = 0;
    } else {
        ctx.lo = static_cast<u32>(lhs / rhs);
        ctx.hi = static_cast<u32>(lhs % rhs);
    }
}

void Runtime::mips_divu(CpuContext& ctx, u32 lhs, u32 rhs) {
    if (rhs == 0) {
        ctx.hi = lhs;
        ctx.lo = 0xFFFFFFFFu;
    } else {
        ctx.lo = lhs / rhs;
        ctx.hi = lhs % rhs;
    }
}

void Runtime::cop0_rfe(CpuContext& ctx) {
    ctx.cop0[12] = (ctx.cop0[12] & ~0x0Fu) | ((ctx.cop0[12] >> 2) & 0x0Fu);
}

void Runtime::handle_syscall(CpuContext& ctx, u32 pc) {
    bios_.handle_syscall(ctx, mem_, pc);
}

void Runtime::handle_break(CpuContext& ctx, u32 pc) {
    std::printf("[RUNTIME] BREAK at 0x%08X\n", pc);
    ctx.halted = true;
}

} // namespace spyro3::runtime

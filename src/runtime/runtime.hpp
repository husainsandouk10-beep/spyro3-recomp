#pragma once

#include "common/psx_exe.hpp"
#include "common/types.hpp"
#include "runtime/bios_hle.hpp"
#include "runtime/cpu_context.hpp"
#include "runtime/interpreter.hpp"
#include "runtime/memory.hpp"
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace spyro3::runtime {

class Runtime;
using RecompFn = void (*)(Runtime&, CpuContext&);

// Why the emulated CPU stopped. Anything other than PlayerQuit / WindowClosed / HostRequest is a failure.
enum class StopReason : u8 {
    None = 0,
    PlayerQuit,    // Esc in windowed mode
    WindowClosed,  // Window close button / Alt+F4
    HostRequest,   // QA sweep or diagnostic run finished
    Fatal,         // A runtime watchdog or error path fired (see FatalInfo)
};

enum class FatalKind : u8 {
    None = 0,
    MaxCalls,           // --max-calls limit hit in enter_function
    MaxDispatchCalls,   // --max-calls limit hit in dispatch
    LoopWatchdog,       // --max-calls * 1000 loop iterations
    RecursionGuard,     // dispatch nesting deeper than kMaxDispatchDepth
    OverlayWatchdog,    // interpreter fallback did not return within its step limit
    UnmappedTarget,     // jump to an address with no code (not RAM, not a BIOS vector)
    Break,              // MIPS BREAK (e.g. integer divide by zero)
    InvalidInstruction, // interpreter hit an undecodable instruction
    MainReturned,       // the game's entry point returned (it never does on hardware)
};

struct FatalInfo {
    FatalKind kind = FatalKind::None;
    std::string detail;
    u32 pc = 0;
    u32 ra = 0;
    u32 sp = 0;
    u32 last_fn = 0;
    u32 last_dispatch = 0;
    u32 depth = 0;
    u64 dispatch_calls = 0;
    std::vector<u32> dispatch_stack; // outermost first
    std::vector<u32> recent_calls;   // oldest first
};

class Runtime {
public:
    Runtime();

    void reset();
    void load_exe(const PsxExe& exe, CpuContext& ctx);

    void register_function(u32 addr, RecompFn fn);
    bool has_recompiled_function(u32 addr) const;
    void dispatch(CpuContext& ctx, u32 target_addr);
    bool enter_function(CpuContext& ctx, u32 func_addr);
    bool check_loop_tick(CpuContext& ctx, u32 pc);
    void tick_from_interpreter(CpuContext& ctx);

    // Memory accessors used by generated C++ functions
    u8  read8(CpuContext&, u32 addr)  { return mem_.read8(addr); }
    u16 read16(CpuContext&, u32 addr) { return mem_.read16(addr); }
    u32 read32(CpuContext&, u32 addr) { return mem_.read32(addr); }

    void write8(CpuContext&, u32 addr, u8 v)   { mem_.write8(addr, v); }
    void write16(CpuContext&, u32 addr, u16 v) { mem_.write16(addr, v); }
    void write32(CpuContext&, u32 addr, u32 v) { mem_.write32(addr, v); }

    // Unaligned MIPS load/store helpers
    u32  mips_lwl(CpuContext&, u32 addr, u32 rt);
    u32  mips_lwr(CpuContext&, u32 addr, u32 rt);
    void mips_swl(CpuContext&, u32 addr, u32 rt);
    void mips_swr(CpuContext&, u32 addr, u32 rt);

    // Exact PS1 R3000A DIV / DIVU behavior (including divide-by-zero & INT_MIN / -1)
    static void mips_div(CpuContext& ctx, s32 lhs, s32 rhs);
    static void mips_divu(CpuContext& ctx, u32 lhs, u32 rhs);

    // COP0 / exceptions
    void cop0_rfe(CpuContext& ctx);
    void handle_syscall(CpuContext& ctx, u32 pc);
    void handle_break(CpuContext& ctx, u32 pc);

    Memory& memory() { return mem_; }
    const Memory& memory() const { return mem_; }
    BiosHle& bios() { return bios_; }
    const BiosHle& bios() const { return bios_; }
    Interpreter& interpreter() { return interp_; }

    void set_allow_interp_fallback(bool allow) { allow_interp_fallback_ = allow; }
    void set_max_fallback_steps(u64 max_steps) { max_fallback_steps_ = max_steps; }
    void set_trace_calls(bool enabled) { trace_calls_ = enabled; }
    void set_max_dispatch_calls(u64 max_calls) { max_dispatch_calls_ = max_calls; }
    void set_vblank_hook(std::function<void(Runtime&, CpuContext&)> hook) { vblank_hook_ = std::move(hook); }
    void update_pad1_state(const PadState& state);
    // Returns live DualShock actuator motor strengths (small: 0..255 high-freq, large: 0..255 low-freq).
    void read_pad1_rumble(u8& small_motor, u8& large_motor) const;

    // ---- Stop / fatal-error reporting ----
    static constexpr u32 kMaxDispatchDepth = 200;
    static const char* fatal_kind_name(FatalKind k);
    static const char* stop_reason_name(StopReason r);
    // Halts the CPU for a normal reason (player quit, window closed, QA finished).
    void request_stop(CpuContext& ctx, StopReason reason);
    // Halts the CPU and records a fatal error with PC/RA/last_fn and the call stack. First error wins.
    void raise_fatal(CpuContext& ctx, FatalKind kind, u32 pc, const std::string& detail);
    StopReason stop_reason() const { return stop_reason_; }
    bool has_fatal() const { return fatal_.kind != FatalKind::None; }
    const FatalInfo& fatal_info() const { return fatal_; }
    // One-line "[FATAL] ..." summary and a call-stack line, for logs and stderr.
    std::string fatal_summary_line() const;
    std::string fatal_stack_line() const;
    u32 max_call_depth() const { return max_call_depth_; }
    u64 vblanks_seen() const { return vblanks_seen_; }
    // Hidden debug switch (--debug-fatal): forces one fatal path to fire after `at_vblank` VBlanks.
    void set_debug_fatal(FatalKind kind, u64 at_vblank) { debug_fatal_kind_ = kind; debug_fatal_at_vb_ = at_vblank; }

    std::size_t registered_function_count() const { return fn_table_.size(); }
    u64 dispatch_calls() const { return dispatch_calls_; }
    u64 fallback_calls() const { return fallback_calls_; }
    u64 irqs_delivered() const { return irqs_delivered_; }
    u64 pad_hle_updates() const { return pad_hle_updates_; }
    u32 last_func_addr() const { return last_func_addr_; }
    u32 last_dispatch_addr() const { return last_dispatch_addr_; }
    u32 call_depth() const { return call_depth_; }
    void dump_recent_calls() const;

private:
    void deliver_pending_irq(CpuContext& ctx);
    bool debug_force(FatalKind kind);
    bool try_handle_libpad_hle(CpuContext& ctx, u32 func_addr);
    void write_pad_buffers();

    Memory mem_;
    BiosHle bios_;
    Interpreter interp_;
    std::unordered_map<u32, RecompFn> fn_table_;
    bool allow_interp_fallback_ = true;
    u64 max_fallback_steps_ = 50000000;
    bool trace_calls_ = false;
    u64 dispatch_calls_ = 0;
    u64 fallback_calls_ = 0;
    u64 irqs_delivered_ = 0;
    u64 pad_hle_updates_ = 0;
    u32 last_func_addr_ = 0;
    u32 last_dispatch_addr_ = 0;
    u32 call_depth_ = 0;
    u32 dispatch_stack_[256] = {};
    u32 recent_calls_[32] = {};
    u32 recent_calls_pos_ = 0;
    u64 max_dispatch_calls_ = 0; // 0 = unlimited
    bool in_irq_ = false;
    u32 pad_buf1_addr_ = 0;
    u32 pad_buf2_addr_ = 0;
    u32 pad_act1_addr_ = 0;
    u32 pad_act1_len_ = 0;
    u8  pad_act1_small_idx_ = 0;
    u8  pad_act1_large_idx_ = 1;
    bool pad_com_active_ = false;
    PadState pad1_state_{};
    std::function<void(Runtime&, CpuContext&)> vblank_hook_;

    StopReason stop_reason_ = StopReason::None;
    FatalInfo fatal_{};
    u32 max_call_depth_ = 0;
    u64 vblanks_seen_ = 0;
    FatalKind debug_fatal_kind_ = FatalKind::None;
    u64 debug_fatal_at_vb_ = 0;
    bool debug_fatal_armed_ = false;
};

} // namespace spyro3::runtime

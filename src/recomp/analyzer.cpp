#include "recomp/analyzer.hpp"
#include "mips/decoder.hpp"

#include <algorithm>
#include <cstdio>
#include <queue>

namespace spyro3::recomp {

namespace {

std::string make_fn_name(u32 addr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "fn_%08X", addr);
    return std::string(buf);
}

bool is_aligned_in_exe(const PsxExe& exe, u32 addr) {
    return (addr & 3u) == 0 && exe.contains_addr(addr);
}

// Conservative validity check for a short instruction window (used to filter false-positive pointers).
bool looks_like_code_entry(const PsxExe& exe, u32 addr) {
    if (!is_aligned_in_exe(exe, addr)) return false;
    u32 valid_count = 0;
    for (u32 i = 0; i < 6; ++i) {
        const u32 pc = addr + i * 4;
        if (!exe.contains_addr(pc)) break;
        const u32 raw = exe.read_word(pc);
        const auto insn = mips::decode(raw, pc);
        if (insn.op == mips::Opcode::Invalid) return false;
        ++valid_count;
    }
    return valid_count >= 2;
}

} // namespace

std::set<u32> Analyzer::discover_function_starts(const PsxExe& exe) const {
    std::set<u32> starts;

    // 1. Always seed with PS-X EXE entry point.
    if (is_aligned_in_exe(exe, exe.header.pc0)) {
        starts.insert(exe.header.pc0);
    }

    const u32 load_start = exe.load_start();
    const u32 load_end = exe.load_end();

    // 2. Scan for all direct JAL targets and standard MIPS stack prologues.
    for (u32 pc = load_start; pc + 4 <= load_end; pc += 4) {
        const u32 raw = exe.read_word(pc);
        const auto insn = mips::decode(raw, pc);

        if (insn.op == mips::Opcode::JAL) {
            const u32 target = insn.jump_target();
            if (is_aligned_in_exe(exe, target)) {
                starts.insert(target);
            }
        } else if (insn.op == mips::Opcode::ADDIU && insn.rs == 29 && insn.rt == 29 && insn.simm16 < 0 && (insn.simm16 & 3) == 0) {
            // Standard prologue: addiu $sp, $sp, -frame_size.
            // Only treat as a function start if immediately preceded by a function boundary
            // (jr $ra + delay slot, j + delay slot, break, or nop padding), so Psy-Q's
            // instruction scheduling (e.g. lui/lw placed before stack allocation) never splits a function.
            bool at_boundary = (pc == load_start);
            if (!at_boundary && pc >= load_start + 8) {
                const u32 prev1 = exe.read_word(pc - 4);
                const u32 prev2 = exe.read_word(pc - 8);
                const auto p1 = mips::decode(prev1, pc - 4);
                const auto p2 = mips::decode(prev2, pc - 8);
                if (prev1 == 0 || p1.op == mips::Opcode::BREAK ||
                    p2.op == mips::Opcode::JR || p2.op == mips::Opcode::J) {
                    at_boundary = true;
                }
            }
            if (at_boundary && looks_like_code_entry(exe, pc)) {
                bool saves_reg = false;
                for (u32 k = 1; k <= 6 && exe.contains_addr(pc + k * 4); ++k) {
                    const auto next = mips::decode(exe.read_word(pc + k * 4), pc + k * 4);
                    if (next.op == mips::Opcode::SW && next.rs == 29 && (next.rt == 31 || (next.rt >= 16 && next.rt <= 23))) {
                        saves_reg = true;
                        break;
                    }
                }
                if (saves_reg) {
                    starts.insert(pc);
                }
            }
        }
    }

    // 3. Scan EXE data/rodata for aligned pointers to post-return entry candidates (captures leaf functions called via pointers).
    std::set<u32> post_return_candidates;
    for (u32 pc = load_start; pc + 12 <= load_end; pc += 4) {
        if (exe.read_word(pc) == 0x03E00008u) {
            u32 next_pc = pc + 8;
            while (next_pc + 4 <= load_end && exe.read_word(next_pc) == 0) {
                next_pc += 4;
            }
            if (looks_like_code_entry(exe, next_pc)) {
                post_return_candidates.insert(next_pc);
            }
        }
    }

    for (u32 addr = load_start; addr + 4 <= load_end; addr += 4) {
        const u32 word = exe.read_word(addr);
        if (post_return_candidates.count(word)) {
            starts.insert(word);
        }
    }

    // 4. Discover callback/handler addresses loaded via `lui reg, hi` + `addiu reg, reg, lo`
    //    (e.g. InterruptCallback(0, 0x8005F73C), CdReadyCallback, VSyncCallback).
    u32 hi_reg[32] = {};
    u32 hi_pc[32] = {};
    for (u32 pc = load_start; pc + 4 <= load_end; pc += 4) {
        const auto insn = mips::decode(exe.read_word(pc), pc);
        if (insn.op == mips::Opcode::LUI) {
            hi_reg[insn.rt] = static_cast<u32>(insn.imm16) << 16;
            hi_pc[insn.rt] = pc;
        } else if (insn.op == mips::Opcode::ADDIU && hi_pc[insn.rs] != 0 && pc - hi_pc[insn.rs] <= 32) {
            const u32 candidate = hi_reg[insn.rs] + static_cast<u32>(static_cast<s32>(insn.simm16));
            if (post_return_candidates.count(candidate)) {
                starts.insert(candidate);
            }
        }
    }

    return starts;
}

RecompFunction Analyzer::analyze_function(const PsxExe& exe, u32 start_addr, const std::set<u32>& all_starts) const {
    RecompFunction fn;
    fn.start_addr = start_addr;
    fn.name = make_fn_name(start_addr);

    // Determine hard upper bound from the next discovered function start (if any).
    u32 next_fn_addr = exe.load_end();
    auto it = all_starts.upper_bound(start_addr);
    if (it != all_starts.end()) {
        next_fn_addr = *it;
    }

    std::set<u32> visited;
    std::set<u32> internal_addr_loads;
    std::queue<u32> worklist;
    worklist.push(start_addr);

    auto enqueue = [&](u32 target, bool is_label) {
        if (!is_aligned_in_exe(exe, target)) return;
        // Stay within [start_addr, next_fn_addr) to avoid swallowing adjacent functions.
        if (target < start_addr || target >= next_fn_addr) return;
        if (is_label) {
            fn.internal_labels.insert(target);
        }
        if (visited.insert(target).second) {
            worklist.push(target);
        }
    };

    visited.insert(start_addr);

    while (!worklist.empty()) {
        u32 pc = worklist.front();
        worklist.pop();

        u32 blk_hi_vals[32] = {};
        bool blk_has_hi[32] = {};

        while (pc >= start_addr && pc < next_fn_addr && exe.contains_addr(pc)) {
            const u32 raw = exe.read_word(pc);
            const auto insn = mips::decode(raw, pc);

            if (insn.op == mips::Opcode::Invalid) {
                break;
            }

            // Track `lui reg, hi; addiu/addi/ori reg, reg, lo` loading an internal code address
            // within [start_addr, next_fn_addr). Insomniac's hand-written MIPS routines use this
            // pattern to set a continuation address in a temp register (e.g. $t4) before jumping to
            // a shared helper block that returns via `jr $t4`.
            if (insn.op == mips::Opcode::LUI) {
                blk_hi_vals[insn.rt] = static_cast<u32>(insn.imm16) << 16;
                blk_has_hi[insn.rt] = true;
            } else if ((insn.op == mips::Opcode::ADDIU || insn.op == mips::Opcode::ADDI || insn.op == mips::Opcode::ORI) &&
                       blk_has_hi[insn.rs]) {
                const u32 cand = (insn.op == mips::Opcode::ORI)
                    ? (blk_hi_vals[insn.rs] | insn.imm16)
                    : (blk_hi_vals[insn.rs] + static_cast<u32>(static_cast<s32>(insn.simm16)));
                if (cand > start_addr && cand < next_fn_addr && looks_like_code_entry(exe, cand)) {
                    internal_addr_loads.insert(cand);
                    if (fn.has_indirect_jump && fn.switch_targets.insert(cand).second) {
                        enqueue(cand, true);
                    }
                }
                if (insn.rt != insn.rs) blk_has_hi[insn.rt] = false;
            } else if (insn.op == mips::Opcode::LW || insn.op == mips::Opcode::LH || insn.op == mips::Opcode::LHU ||
                       insn.op == mips::Opcode::LB || insn.op == mips::Opcode::LBU) {
                blk_has_hi[insn.rt] = false;
            }

            if (insn.op == mips::Opcode::GTE_CMD || insn.op == mips::Opcode::MFC2 ||
                insn.op == mips::Opcode::MTC2 || insn.op == mips::Opcode::CFC2 ||
                insn.op == mips::Opcode::CTC2 || insn.op == mips::Opcode::LWC2 ||
                insn.op == mips::Opcode::SWC2) {
                fn.has_gte = true;
            }
            if (insn.op == mips::Opcode::SYSCALL || insn.op == mips::Opcode::BREAK) {
                fn.has_syscall = true;
            }

            if (insn.has_delay_slot()) {
                // Record the delay slot instruction as part of the function too.
                if (pc + 4 < next_fn_addr && exe.contains_addr(pc + 4)) {
                    visited.insert(pc + 4);
                    const auto ds = mips::decode(exe.read_word(pc + 4), pc + 4);
                    if (ds.op == mips::Opcode::GTE_CMD || ds.op == mips::Opcode::MFC2 ||
                        ds.op == mips::Opcode::MTC2 || ds.op == mips::Opcode::CFC2 ||
                        ds.op == mips::Opcode::CTC2 || ds.op == mips::Opcode::LWC2 ||
                        ds.op == mips::Opcode::SWC2) {
                        fn.has_gte = true;
                    }
                }

                if (insn.is_conditional_branch()) {
                    const u32 target = insn.branch_target();
                    enqueue(target, true);
                    if (!insn.is_unconditional_branch()) {
                        if (pc + 8 < next_fn_addr && visited.insert(pc + 8).second) {
                            worklist.push(pc + 8);
                        }
                    }
                    break;
                }

                if (insn.op == mips::Opcode::J) {
                    const u32 target = insn.jump_target();
                    if (target >= start_addr && target < next_fn_addr) {
                        enqueue(target, true);
                    } else if (is_aligned_in_exe(exe, target)) {
                        fn.direct_callees.insert(target); // tail call
                    }
                    break;
                }

                if (insn.op == mips::Opcode::JAL) {
                    const u32 target = insn.jump_target();
                    if (is_aligned_in_exe(exe, target)) {
                        fn.direct_callees.insert(target);
                    }
                    pc += 8;
                    if (pc < next_fn_addr && !visited.insert(pc).second) break;
                    continue;
                }

                if (insn.op == mips::Opcode::JALR) {
                    fn.has_indirect_jump = true;
                    pc += 8;
                    if (pc < next_fn_addr && !visited.insert(pc).second) break;
                    continue;
                }

                if (insn.op == mips::Opcode::JR) {
                    if (insn.rs != 31) {
                        fn.has_indirect_jump = true;
                        for (u32 cand : internal_addr_loads) {
                            if (fn.switch_targets.insert(cand).second) {
                                enqueue(cand, true);
                            }
                        }
                        // Try to detect a jump table pointing inside [start_addr, next_fn_addr).
                        // Look back up to 8 instructions for `lui reg, hi; addu/addiu reg, lo` referencing a table in EXE.
                        u32 hi_vals[32] = {};
                        bool has_hi[32] = {};
                        const u32 scan_start = (pc >= start_addr + 32) ? (pc - 32) : start_addr;
                        for (u32 s = scan_start; s < pc; s += 4) {
                            const auto prev = mips::decode(exe.read_word(s), s);
                            if (prev.op == mips::Opcode::LUI) {
                                hi_vals[prev.rt] = static_cast<u32>(prev.imm16) << 16;
                                has_hi[prev.rt] = true;
                            } else if ((prev.op == mips::Opcode::ADDIU || prev.op == mips::Opcode::ORI || prev.op == mips::Opcode::LW) && has_hi[prev.rs]) {
                                const u32 base = (prev.op == mips::Opcode::ORI)
                                    ? (hi_vals[prev.rs] | prev.imm16)
                                    : (hi_vals[prev.rs] + static_cast<u32>(static_cast<s32>(prev.simm16)));
                                if (is_aligned_in_exe(exe, base)) {
                                    // Read consecutive addresses in [start_addr, next_fn_addr)
                                    u32 table_hits = 0;
                                    for (u32 idx = 0; idx < 256; ++idx) {
                                        const u32 entry_addr = base + idx * 4;
                                        if (!exe.contains_addr(entry_addr)) break;
                                        const u32 dst = exe.read_word(entry_addr);
                                        if ((dst & 3u) == 0 && dst >= start_addr && dst < next_fn_addr) {
                                            fn.switch_targets.insert(dst);
                                            enqueue(dst, true);
                                            ++table_hits;
                                        } else {
                                            break;
                                        }
                                    }
                                    if (table_hits >= 2) break;
                                }
                            }
                        }

                        // Also detect inline code jump tables immediately after `jr $reg; <delay_slot>`:
                        // e.g. consecutive 8-byte `j target; <delay_slot>` slots (used by Insomniac's 3D clipper).
                        {
                            u32 slot_pc = pc + 8;
                            u32 inline_slots = 0;
                            while (slot_pc + 4 < next_fn_addr && exe.contains_addr(slot_pc + 4) && inline_slots < 64) {
                                const auto slot_insn = mips::decode(exe.read_word(slot_pc), slot_pc);
                                if (slot_insn.op == mips::Opcode::J) {
                                    const u32 jdst = slot_insn.jump_target();
                                    if (jdst >= start_addr && jdst < next_fn_addr) {
                                        fn.switch_targets.insert(slot_pc);
                                        enqueue(slot_pc, true);
                                        ++inline_slots;
                                        slot_pc += 8;
                                        continue;
                                    }
                                }
                                break;
                            }
                        }
                    }
                    break;
                }
            }

            pc += 4;
            if (pc < next_fn_addr && !visited.insert(pc).second) {
                break;
            }
        }
    }

    fn.insn_addrs.assign(visited.begin(), visited.end());
    if (!fn.insn_addrs.empty()) {
        fn.end_addr = fn.insn_addrs.back() + 4;
    } else {
        fn.end_addr = start_addr;
    }
    return fn;
}

AnalysisResult Analyzer::analyze(const PsxExe& exe) const {
    AnalysisResult result;
    std::set<u32> starts = discover_function_starts(exe);

    // Fixpoint pass: add any external tail-call J targets discovered during analysis.
    std::set<u32> pending = starts;
    while (!pending.empty()) {
        std::set<u32> new_targets;
        for (u32 addr : pending) {
            if (result.functions.count(addr)) continue;
            auto fn = analyze_function(exe, addr, starts);
            for (u32 callee : fn.direct_callees) {
                if (is_aligned_in_exe(exe, callee) && !starts.count(callee)) {
                    new_targets.insert(callee);
                }
            }
            result.functions.emplace(addr, std::move(fn));
        }
        pending.clear();
        for (u32 t : new_targets) {
            if (starts.insert(t).second) {
                pending.insert(t);
            }
        }
        // Re-analyze functions whose upper bound shrunk due to newly discovered starts.
        if (!pending.empty()) {
            result.functions.clear();
            pending = starts;
        }
    }

    for (const auto& [addr, fn] : result.functions) {
        result.total_instructions += static_cast<u32>(fn.insn_addrs.size());
        if (fn.has_gte) ++result.gte_functions;
        if (fn.has_indirect_jump) ++result.indirect_jump_functions;
    }
    return result;
}

} // namespace spyro3::recomp

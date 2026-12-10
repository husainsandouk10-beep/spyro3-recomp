#pragma once

#include "common/types.hpp"
#include "runtime/cpu_context.hpp"
#include "runtime/memcard.hpp"
#include "runtime/memory.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace spyro3::runtime {

struct IntRpEntry {
    u32 priority = 0;
    u32 struct_addr = 0;
};

struct BiosEvent {
    u32 class_id = 0;
    u32 spec = 0;
    u32 mode = 0;
    u32 callback = 0;
    bool enabled = false;
    bool delivered = false;
};

class BiosHle {
public:
    void reset();

    // Attaches a 128 KB PS1 Memory Card (.mcr) to Slot 1 (bu00:).
    bool attach_memcard_slot1(const std::filesystem::path& path);
    MemoryCard& memcard_slot1() { return memcard1_; }
    const MemoryCard& memcard_slot1() const { return memcard1_; }
    bool memcard_slot1_inserted() const { return memcard1_inserted_; }
    void set_memcard_slot1_inserted(bool inserted) { memcard1_inserted_ = inserted; }

    // Handles jumps to 0x000000A0 / 0x000000B0 / 0x000000C0 (and KSEG0/KSEG1 mirrors).
    bool try_handle_vector(CpuContext& ctx, Memory& mem, u32 target_pc);

    // Handles MIPS SYSCALL instruction.
    void handle_syscall(CpuContext& ctx, Memory& mem, u32 pc);

    u32 hook_entry_int_addr() const { return hook_entry_int_; }
    const std::vector<IntRpEntry>& int_rps() const { return int_rps_; }
    bool has_pending_callbacks() const { return !pending_callbacks_.empty(); }
    std::vector<u32> take_pending_callbacks();
    u64 call_count() const { return bios_calls_; }
    void set_trace(bool enabled) { trace_ = enabled; }

private:
    struct OpenFile {
        int head_block = -1; // 0..14
        u32 offset = 0;
        bool nowait = false;
        std::string name;
    };

    void handle_a0(CpuContext& ctx, Memory& mem, u32 fn);
    void handle_b0(CpuContext& ctx, Memory& mem, u32 fn);
    void handle_c0(CpuContext& ctx, Memory& mem, u32 fn);
    void deliver_event(u32 class_id, u32 spec);

    // Shared PS1 BIOS file I/O helpers (used by both A0 and B0 vectors).
    u32 bios_open(Memory& mem, u32 path_addr, u32 flags);
    u32 bios_lseek(u32 fd, s32 offset, u32 whence);
    u32 bios_read(Memory& mem, u32 fd, u32 dst_addr, u32 len);
    u32 bios_write(Memory& mem, u32 fd, u32 src_addr, u32 len);
    u32 bios_close(u32 fd);
    void write_dirent(Memory& mem, u32 addr, const MemoryCard::DirEntry& de);

    u32 next_event_id_ = 0xF1000001u;
    std::unordered_map<u32, BiosEvent> events_;
    std::vector<u32> pending_callbacks_;
    std::vector<IntRpEntry> int_rps_;
    u32 hook_entry_int_ = 0;
    u32 heap_base_ = 0;
    u32 heap_size_ = 0;
    u64 bios_calls_ = 0;
    bool trace_ = true;

    // Virtual Slot 1 Memory Card (bu00:)
    MemoryCard memcard1_;
    bool memcard1_inserted_ = false;
    bool memcard1_loaded_ = false;
    u32 next_fd_ = 3;
    std::unordered_map<u32, OpenFile> open_files_;
    std::vector<MemoryCard::DirEntry> dir_results_;
    std::size_t dir_cursor_ = 0;
};

} // namespace spyro3::runtime

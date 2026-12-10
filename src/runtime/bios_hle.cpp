#include "runtime/bios_hle.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>

namespace spyro3::runtime {

namespace {

constexpr u32 kSwCardClass = 0xF4000001u;
constexpr u32 kHwCardClass = 0xF0000011u;
constexpr u32 kEvSpIOE     = 0x0004u;
constexpr u32 kEvSpTIMOUT  = 0x0100u;
constexpr u32 kEvSpNEW     = 0x2000u;
constexpr u32 kEvSpERROR   = 0x8000u;

std::string read_cstr(Memory& mem, u32 addr, std::size_t max_len = 256) {
    std::string out;
    for (std::size_t i = 0; i < max_len; ++i) {
        const u8 ch = mem.read8(addr + static_cast<u32>(i));
        if (ch == 0) break;
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

// Strips "bu00:" (case-insensitive) and returns true if the path targets Slot 1.
bool parse_bu00_path(const std::string& raw, std::string& rel_out) {
    if (raw.size() >= 5 &&
        (raw[0] == 'b' || raw[0] == 'B') &&
        (raw[1] == 'u' || raw[1] == 'U') &&
        raw[2] == '0' && raw[3] == '0' && raw[4] == ':') {
        rel_out = raw.substr(5);
        return true;
    }
    return false;
}

} // namespace

void BiosHle::reset() {
    next_event_id_ = 0xF1000001u;
    events_.clear();
    pending_callbacks_.clear();
    int_rps_.clear();
    hook_entry_int_ = 0;
    heap_base_ = 0;
    heap_size_ = 0;
    bios_calls_ = 0;
    memcard1_loaded_ = false;
    next_fd_ = 3;
    open_files_.clear();
    dir_results_.clear();
    dir_cursor_ = 0;
}

bool BiosHle::attach_memcard_slot1(const std::filesystem::path& path) {
    if (!memcard1_.attach_file(path)) {
        memcard1_inserted_ = false;
        return false;
    }
    memcard1_inserted_ = true;
    memcard1_loaded_ = false;
    return true;
}

std::vector<u32> BiosHle::take_pending_callbacks() {
    std::vector<u32> out;
    out.swap(pending_callbacks_);
    return out;
}

void BiosHle::write_dirent(Memory& mem, u32 addr, const MemoryCard::DirEntry& de) {
    // PS1 struct DIRENTRY (40 bytes):
    //   +0x00: char name[20]
    //   +0x14: s32  attr
    //   +0x18: s32  size
    //   +0x1C: u32  next
    //   +0x20: s32  head
    //   +0x24: u8   system[4]
    for (u32 i = 0; i < 40; ++i) {
        mem.write8(addr + i, 0);
    }
    const std::size_t n = std::min<std::size_t>(19, de.name.size());
    for (std::size_t i = 0; i < n; ++i) {
        mem.write8(addr + static_cast<u32>(i), static_cast<u8>(de.name[i]));
    }
    mem.write32(addr + 0x14u, de.attr);
    mem.write32(addr + 0x18u, de.size);
    mem.write32(addr + 0x1Cu, 0u);
    mem.write32(addr + 0x20u, de.head_block);
    mem.write32(addr + 0x24u, 0u);
}

u32 BiosHle::bios_open(Memory& mem, u32 path_addr, u32 flags) {
    const std::string raw = read_cstr(mem, path_addr);
    std::string rel;
    if (!memcard1_inserted_ || !parse_bu00_path(raw, rel) || rel.empty()) {
        if (trace_) std::printf("[BIOS] open(\"%s\", 0x%X) -> -1\n", raw.c_str(), flags);
        return 0xFFFFFFFFu;
    }

    const bool is_creat = (flags & 0x0200u) != 0;
    const bool is_nowait = (flags & 0x8000u) != 0;
    int head = memcard1_.find_file_head(rel);

    if (is_creat) {
        u32 blocks = (flags >> 16) & 0xFFFFu;
        if (blocks == 0) blocks = 1;
        if (head >= 0) {
            if (trace_) std::printf("[BIOS] open(CREAT \"%s\", blocks=%u) -> exists (-1)\n", rel.c_str(), blocks);
            return 0xFFFFFFFFu;
        }
        head = memcard1_.create_file(rel, blocks);
        if (head < 0) {
            if (trace_) std::printf("[BIOS] open(CREAT \"%s\", blocks=%u) -> full (-1)\n", rel.c_str(), blocks);
            return 0xFFFFFFFFu;
        }
    } else if (head < 0) {
        if (trace_) std::printf("[BIOS] open(\"%s\", 0x%X) -> not found (-1)\n", rel.c_str(), flags);
        return 0xFFFFFFFFu;
    }

    const u32 fd = next_fd_++;
    open_files_[fd] = OpenFile{head, 0u, is_nowait, rel};
    if (trace_) {
        std::printf("[BIOS] open(\"%s\", 0x%X) -> fd=%u (head=%d)\n", raw.c_str(), flags, fd, head);
    }
    return fd;
}

u32 BiosHle::bios_lseek(u32 fd, s32 offset, u32 whence) {
    auto it = open_files_.find(fd);
    if (it == open_files_.end()) return 0xFFFFFFFFu;
    const u32 size = memcard1_.get_file_size(it->second.head_block);
    s64 target = 0;
    switch (whence) {
        case 0: target = offset; break;
        case 1: target = static_cast<s64>(it->second.offset) + offset; break;
        case 2: target = static_cast<s64>(size) + offset; break;
        default: return 0xFFFFFFFFu;
    }
    if (target < 0) target = 0;
    if (target > static_cast<s64>(size)) target = static_cast<s64>(size);
    it->second.offset = static_cast<u32>(target);
    return it->second.offset;
}

u32 BiosHle::bios_read(Memory& mem, u32 fd, u32 dst_addr, u32 len) {
    auto it = open_files_.find(fd);
    if (it == open_files_.end()) return 0xFFFFFFFFu;
    std::vector<u8> tmp(len, 0);
    const u32 got = memcard1_.read_file_bytes(it->second.head_block, it->second.offset, tmp.data(), len);
    for (u32 i = 0; i < got; ++i) {
        mem.write8(dst_addr + i, tmp[i]);
    }
    it->second.offset += got;
    if (trace_) {
        std::printf("[BIOS] read(fd=%u \"%s\", len=%u) -> %u (nowait=%d)\n",
            fd, it->second.name.c_str(), len, got, it->second.nowait ? 1 : 0);
    }
    if (it->second.nowait) {
        deliver_event(kSwCardClass, kEvSpIOE);
        return 0u;
    }
    return got;
}

u32 BiosHle::bios_write(Memory& mem, u32 fd, u32 src_addr, u32 len) {
    if (fd == 1 || fd == 2) {
        std::string s;
        s.reserve(len);
        for (u32 i = 0; i < len && i < 512; ++i) s.push_back(static_cast<char>(mem.read8(src_addr + i)));
        std::printf("[PSX tty] %s", s.c_str());
        std::fflush(stdout);
        return len;
    }

    auto it = open_files_.find(fd);
    if (it == open_files_.end()) return 0xFFFFFFFFu;
    std::vector<u8> tmp(len, 0);
    for (u32 i = 0; i < len; ++i) {
        tmp[i] = mem.read8(src_addr + i);
    }
    const u32 wrote = memcard1_.write_file_bytes(it->second.head_block, it->second.offset, tmp.data(), len);
    it->second.offset += wrote;
    if (trace_) {
        std::printf("[BIOS] write(fd=%u \"%s\", len=%u) -> %u (nowait=%d)\n",
            fd, it->second.name.c_str(), len, wrote, it->second.nowait ? 1 : 0);
    }
    if (it->second.nowait) {
        deliver_event(kSwCardClass, kEvSpIOE);
        return 0u;
    }
    return wrote;
}

u32 BiosHle::bios_close(u32 fd) {
    auto it = open_files_.find(fd);
    if (it == open_files_.end()) return 0xFFFFFFFFu;
    if (trace_) std::printf("[BIOS] close(fd=%u \"%s\")\n", fd, it->second.name.c_str());
    open_files_.erase(it);
    memcard1_.save_to_disk();
    return fd;
}

bool BiosHle::try_handle_vector(CpuContext& ctx, Memory& mem, u32 target_pc) {
    const u32 phys = psx_phys_addr(target_pc);
    if (phys == 0x000000A0u) {
        ++bios_calls_;
        handle_a0(ctx, mem, ctx.r[9] & 0xFFu);
        return true;
    }
    if (phys == 0x000000B0u) {
        ++bios_calls_;
        handle_b0(ctx, mem, ctx.r[9] & 0xFFu);
        return true;
    }
    if (phys == 0x000000C0u) {
        ++bios_calls_;
        handle_c0(ctx, mem, ctx.r[9] & 0xFFu);
        return true;
    }
    return false;
}

void BiosHle::handle_syscall(CpuContext& ctx, Memory&, u32 pc) {
    ++bios_calls_;
    const u32 fn = ctx.r[4]; // $a0
    switch (fn) {
        case 0x01: // EnterCriticalSection
            ctx.r[2] = ((ctx.cop0[12] & 0x0401u) == 0x0401u) ? 1u : 0u;
            ctx.cop0[12] &= ~0x0401u;
            break;
        case 0x02: // ExitCriticalSection
            ctx.cop0[12] |= 0x0401u;
            break;
        default:
            if (trace_) {
                std::printf("[BIOS] SYSCALL fn=0x%X at PC=0x%08X\n", fn, pc);
            }
            break;
    }
}

void BiosHle::handle_a0(CpuContext& ctx, Memory& mem, u32 fn) {
    switch (fn) {
        case 0x00: // open
            ctx.r[2] = bios_open(mem, ctx.r[4], ctx.r[5]);
            break;
        case 0x01: // lseek
            ctx.r[2] = bios_lseek(ctx.r[4], static_cast<s32>(ctx.r[5]), ctx.r[6]);
            break;
        case 0x02: // read
            ctx.r[2] = bios_read(mem, ctx.r[4], ctx.r[5], ctx.r[6]);
            break;
        case 0x03: // write
            ctx.r[2] = bios_write(mem, ctx.r[4], ctx.r[5], ctx.r[6]);
            break;
        case 0x04: // close
            ctx.r[2] = bios_close(ctx.r[4]);
            break;
        case 0x17: { // strcmp
            u32 p1 = ctx.r[4], p2 = ctx.r[5];
            s32 diff = 0;
            while (true) {
                u8 a = mem.read8(p1++);
                u8 b = mem.read8(p2++);
                if (a != b || a == 0) { diff = static_cast<s32>(a) - static_cast<s32>(b); break; }
            }
            ctx.r[2] = static_cast<u32>(diff);
            break;
        }
        case 0x1B: { // strlen
            u32 p = ctx.r[4], len = 0;
            while (mem.read8(p + len) != 0) ++len;
            ctx.r[2] = len;
            break;
        }
        case 0x28: { // bzero(dst, len)
            u32 dst = ctx.r[4], len = ctx.r[5];
            for (u32 i = 0; i < len; ++i) mem.write8(dst + i, 0);
            break;
        }
        case 0x2A: { // memcpy
            u32 dst = ctx.r[4], src = ctx.r[5], len = ctx.r[6];
            for (u32 i = 0; i < len; ++i) mem.write8(dst + i, mem.read8(src + i));
            ctx.r[2] = dst;
            break;
        }
        case 0x2B: { // memset
            u32 dst = ctx.r[4], len = ctx.r[6];
            u8 val = static_cast<u8>(ctx.r[5] & 0xFFu);
            for (u32 i = 0; i < len; ++i) mem.write8(dst + i, val);
            ctx.r[2] = dst;
            break;
        }
        case 0x2C: { // memmove
            u32 dst = ctx.r[4], src = ctx.r[5], len = ctx.r[6];
            if (dst < src) {
                for (u32 i = 0; i < len; ++i) mem.write8(dst + i, mem.read8(src + i));
            } else {
                for (u32 i = len; i > 0; --i) mem.write8(dst + i - 1, mem.read8(src + i - 1));
            }
            ctx.r[2] = dst;
            break;
        }
        case 0x2F: { // rand
            static u32 seed = 1;
            seed = seed * 1103515245u + 12345u;
            ctx.r[2] = (seed >> 16) & 0x7FFFu;
            break;
        }
        case 0x39: { // InitHeap(addr, size)
            heap_base_ = ctx.r[4];
            heap_size_ = ctx.r[5];
            if (trace_) std::printf("[BIOS] InitHeap(0x%08X, 0x%08X)\n", heap_base_, heap_size_);
            break;
        }
        case 0x3E: { // puts
            std::string s = read_cstr(mem, ctx.r[4]);
            std::printf("[PSX puts] %s\n", s.c_str());
            ctx.r[2] = 0;
            break;
        }
        case 0x3F: { // printf
            std::string fmt = read_cstr(mem, ctx.r[4]);
            std::printf("[PSX printf] %s (a1=0x%X, a2=0x%X, a3=0x%X)\n", fmt.c_str(), ctx.r[5], ctx.r[6], ctx.r[7]);
            ctx.r[2] = 0;
            break;
        }
        case 0x44: // FlushCache
            if (trace_) std::printf("[BIOS] FlushCache()\n");
            break;
        case 0x70: // _bu_init
        case 0x71: // _96_init
        case 0x72: // _96_remove
            if (trace_) std::printf("[BIOS] A0(0x%02X) CD/BU init\n", fn);
            ctx.r[2] = 1;
            break;
        case 0x9F: // SetMemSize
            if (trace_) std::printf("[BIOS] SetMemSize(%u MB)\n", ctx.r[4]);
            break;
        case 0xAB: { // _card_info(chan)
            const u32 chan = ctx.r[4];
            if (chan == 0u && memcard1_inserted_) {
                const u32 spec = memcard1_loaded_ ? kEvSpIOE : kEvSpNEW;
                if (trace_) std::printf("[BIOS] _card_info(chan=0) -> %s\n", memcard1_loaded_ ? "IOE" : "NEW");
                deliver_event(kSwCardClass, spec);
            } else {
                if (trace_) std::printf("[BIOS] _card_info(chan=0x%X) -> TIMOUT\n", chan);
                deliver_event(kSwCardClass, kEvSpTIMOUT);
            }
            ctx.r[2] = 1;
            break;
        }
        case 0xAC: { // _card_load(chan)
            const u32 chan = ctx.r[4];
            if (chan == 0u && memcard1_inserted_) {
                memcard1_loaded_ = true;
                const u32 spec = memcard1_.is_formatted() ? kEvSpIOE : kEvSpERROR;
                if (trace_) std::printf("[BIOS] _card_load(chan=0) -> %s\n", memcard1_.is_formatted() ? "IOE" : "UNFORMATTED");
                deliver_event(kSwCardClass, spec);
            } else {
                deliver_event(kSwCardClass, kEvSpTIMOUT);
            }
            ctx.r[2] = 1;
            break;
        }
        case 0xAD: // _card_auto(flag)
            ctx.r[2] = ctx.r[4];
            break;
        case 0xAE: { // _card_clear(chan, sector)
            const u32 chan = ctx.r[4];
            const u32 sector = ctx.r[5];
            if (chan == 0u && memcard1_inserted_ && sector < MemoryCard::kNumSectors) {
                u8 zero[MemoryCard::kSectorSize]{};
                memcard1_.write_sector(sector, zero);
                deliver_event(kHwCardClass, kEvSpIOE);
            } else {
                deliver_event(kHwCardClass, kEvSpTIMOUT);
            }
            ctx.r[2] = 1;
            break;
        }
        default:
            if (trace_) {
                std::printf("[BIOS] A0(0x%02X) a0=0x%08X a1=0x%08X a2=0x%08X\n", fn, ctx.r[4], ctx.r[5], ctx.r[6]);
            }
            ctx.r[2] = 0;
            break;
    }
}

void BiosHle::deliver_event(u32 class_id, u32 spec) {
    for (auto& [id, ev] : events_) {
        if (ev.enabled && ev.class_id == class_id && ev.spec == spec) {
            if (ev.mode == 0x1000u && ev.callback != 0) {
                pending_callbacks_.push_back(ev.callback);
            } else {
                ev.delivered = true;
            }
        }
    }
}

void BiosHle::handle_b0(CpuContext& ctx, Memory& mem, u32 fn) {
    switch (fn) {
        case 0x07: // DeliverEvent(class, spec)
            deliver_event(ctx.r[4], ctx.r[5]);
            break;
        case 0x08: { // OpenEvent(class, spec, mode, func)
            const u32 id = next_event_id_++;
            events_[id] = BiosEvent{ctx.r[4], ctx.r[5], ctx.r[6], ctx.r[7], false, false};
            if (trace_) {
                std::printf("[BIOS] OpenEvent(class=0x%08X, spec=0x%X, mode=0x%X, cb=0x%08X) -> 0x%08X\n",
                    ctx.r[4], ctx.r[5], ctx.r[6], ctx.r[7], id);
            }
            ctx.r[2] = id;
            break;
        }
        case 0x09: // CloseEvent
            events_.erase(ctx.r[4]);
            ctx.r[2] = 1;
            break;
        case 0x0A: // WaitEvent
            ctx.r[2] = 1;
            break;
        case 0x0B: { // TestEvent
            auto it = events_.find(ctx.r[4]);
            if (it != events_.end() && it->second.delivered) {
                it->second.delivered = false;
                ctx.r[2] = 1;
            } else {
                ctx.r[2] = 0;
            }
            break;
        }
        case 0x0C: // EnableEvent
            if (auto it = events_.find(ctx.r[4]); it != events_.end()) it->second.enabled = true;
            ctx.r[2] = 1;
            break;
        case 0x0D: // DisableEvent
            if (auto it = events_.find(ctx.r[4]); it != events_.end()) it->second.enabled = false;
            ctx.r[2] = 1;
            break;
        case 0x17: // ReturnFromException
            ctx.cop0[12] = (ctx.cop0[12] & ~0x0Fu) | ((ctx.cop0[12] >> 2) & 0x0Fu);
            break;
        case 0x18: // SetDefaultExitFromException
            break;
        case 0x19: // SetCustomExitFromException (addr in $a0)
            hook_entry_int_ = ctx.r[4];
            if (trace_) std::printf("[BIOS] SetCustomExitFromException(0x%08X)\n", hook_entry_int_);
            break;
        case 0x32: // open(filename, flags)
            ctx.r[2] = bios_open(mem, ctx.r[4], ctx.r[5]);
            break;
        case 0x33: // lseek(fd, offset, whence)
            ctx.r[2] = bios_lseek(ctx.r[4], static_cast<s32>(ctx.r[5]), ctx.r[6]);
            break;
        case 0x34: // read(fd, dst, len)
            ctx.r[2] = bios_read(mem, ctx.r[4], ctx.r[5], ctx.r[6]);
            break;
        case 0x35: // write(fd, src, len)
            ctx.r[2] = bios_write(mem, ctx.r[4], ctx.r[5], ctx.r[6]);
            break;
        case 0x36: // close(fd)
            ctx.r[2] = bios_close(ctx.r[4]);
            break;
        case 0x3D: // std_out_putchar
            std::putchar(static_cast<int>(ctx.r[4] & 0xFFu));
            break;
        case 0x3F: { // std_out_puts
            std::string s = read_cstr(mem, ctx.r[4]);
            std::printf("[PSX stdout] %s", s.c_str());
            break;
        }
        case 0x41: { // format(devicename)
            const std::string dev = read_cstr(mem, ctx.r[4]);
            std::string rel;
            if (memcard1_inserted_ && parse_bu00_path(dev, rel)) {
                memcard1_.format();
                memcard1_.save_to_disk();
                memcard1_loaded_ = true;
                if (trace_) std::printf("[BIOS] format(\"%s\") -> OK\n", dev.c_str());
                ctx.r[2] = 1;
            } else {
                ctx.r[2] = 0;
            }
            break;
        }
        case 0x42: { // firstfile(pattern, dirent)
            const std::string pat = read_cstr(mem, ctx.r[4]);
            const u32 dirent_addr = ctx.r[5];
            std::string rel;
            dir_results_.clear();
            dir_cursor_ = 0;
            if (memcard1_inserted_ && parse_bu00_path(pat, rel)) {
                dir_results_ = memcard1_.list_files(rel);
                if (!dir_results_.empty()) {
                    write_dirent(mem, dirent_addr, dir_results_[0]);
                    if (trace_) {
                        std::printf("[BIOS] firstfile(\"%s\") -> \"%s\" (%u B)\n",
                            pat.c_str(), dir_results_[0].name.c_str(), dir_results_[0].size);
                    }
                    ctx.r[2] = dirent_addr;
                    break;
                }
            }
            ctx.r[2] = 0;
            break;
        }
        case 0x43: { // nextfile(dirent)
            const u32 dirent_addr = ctx.r[4];
            if (dir_cursor_ + 1 < dir_results_.size()) {
                ++dir_cursor_;
                write_dirent(mem, dirent_addr, dir_results_[dir_cursor_]);
                ctx.r[2] = dirent_addr;
            } else {
                ctx.r[2] = 0;
            }
            break;
        }
        case 0x45: { // erase(filename)
            const std::string raw = read_cstr(mem, ctx.r[4]);
            std::string rel;
            if (memcard1_inserted_ && parse_bu00_path(raw, rel)) {
                const bool ok = memcard1_.erase_file(rel);
                if (trace_) std::printf("[BIOS] erase(\"%s\") -> %d\n", raw.c_str(), ok ? 1 : 0);
                ctx.r[2] = ok ? 1u : 0u;
            } else {
                ctx.r[2] = 0;
            }
            break;
        }
        case 0x4A: // InitCARD(pad_enable)
        case 0x4B: // StartCARD()
        case 0x4C: // StopCARD()
            if (trace_) std::printf("[BIOS] B0(0x%02X) CardInit/Start/Stop\n", fn);
            ctx.r[2] = 1;
            break;
        case 0x4D: { // _card_info_subfunc(chan)
            const u32 chan = ctx.r[4];
            if (chan == 0u && memcard1_inserted_) {
                deliver_event(kHwCardClass, memcard1_loaded_ ? kEvSpIOE : kEvSpNEW);
            } else {
                deliver_event(kHwCardClass, kEvSpTIMOUT);
            }
            ctx.r[2] = 1;
            break;
        }
        case 0x4E: { // _card_write(chan, sector, src)
            const u32 chan = ctx.r[4];
            const u32 sector = ctx.r[5];
            const u32 src = ctx.r[6];
            if (chan == 0u && memcard1_inserted_ && sector < MemoryCard::kNumSectors) {
                u8 buf[MemoryCard::kSectorSize]{};
                for (u32 i = 0; i < MemoryCard::kSectorSize; ++i) {
                    buf[i] = mem.read8(src + i);
                }
                memcard1_.write_sector(sector, buf);
                if (trace_) std::printf("[BIOS] _card_write(chan=0, sec=%u, src=0x%08X)\n", sector, src);
                deliver_event(kHwCardClass, kEvSpIOE);
            } else {
                deliver_event(kHwCardClass, kEvSpTIMOUT);
            }
            ctx.r[2] = 1;
            break;
        }
        case 0x4F: { // _card_read(chan, sector, dst)
            const u32 chan = ctx.r[4];
            const u32 sector = ctx.r[5];
            const u32 dst = ctx.r[6];
            if (chan == 0u && memcard1_inserted_ && sector < MemoryCard::kNumSectors) {
                u8 buf[MemoryCard::kSectorSize]{};
                memcard1_.read_sector(sector, buf);
                for (u32 i = 0; i < MemoryCard::kSectorSize; ++i) {
                    mem.write8(dst + i, buf[i]);
                }
                if (trace_) std::printf("[BIOS] _card_read(chan=0, sec=%u, dst=0x%08X)\n", sector, dst);
                deliver_event(kHwCardClass, kEvSpIOE);
            } else {
                deliver_event(kHwCardClass, kEvSpTIMOUT);
            }
            ctx.r[2] = 1;
            break;
        }
        case 0x50: // _new_card()
            memcard1_loaded_ = false;
            if (trace_) std::printf("[BIOS] _new_card()\n");
            ctx.r[2] = 1;
            break;
        case 0x5B: // ChangeClearPAD
            if (trace_) std::printf("[BIOS] ChangeClearPAD(%u)\n", ctx.r[4]);
            ctx.r[2] = 1;
            break;
        case 0x5C: // _card_status(slot)
            ctx.r[2] = (ctx.r[4] == 0u && memcard1_inserted_) ? 1u : 0u;
            break;
        default:
            if (trace_) {
                std::printf("[BIOS] B0(0x%02X) a0=0x%08X a1=0x%08X a2=0x%08X\n", fn, ctx.r[4], ctx.r[5], ctx.r[6]);
            }
            ctx.r[2] = 0;
            break;
    }
}

void BiosHle::handle_c0(CpuContext& ctx, Memory&, u32 fn) {
    switch (fn) {
        case 0x02: { // SysEnqIntRP(priority, struc)
            const u32 pri = ctx.r[4] & 3u;
            const u32 addr = ctx.r[5];
            if (trace_) std::printf("[BIOS] SysEnqIntRP(pri=%u, struc=0x%08X)\n", pri, addr);
            auto it = std::find_if(int_rps_.begin(), int_rps_.end(), [&](const IntRpEntry& e) {
                return e.priority == pri && e.struct_addr == addr;
            });
            if (it == int_rps_.end() && addr != 0) {
                int_rps_.push_back(IntRpEntry{pri, addr});
                std::stable_sort(int_rps_.begin(), int_rps_.end(), [](const IntRpEntry& a, const IntRpEntry& b) {
                    return a.priority < b.priority;
                });
            }
            ctx.r[2] = 0;
            break;
        }
        case 0x03: { // SysDeqIntRP(priority, struc)
            const u32 pri = ctx.r[4] & 3u;
            const u32 addr = ctx.r[5];
            if (trace_) std::printf("[BIOS] SysDeqIntRP(pri=%u, struc=0x%08X)\n", pri, addr);
            int_rps_.erase(std::remove_if(int_rps_.begin(), int_rps_.end(), [&](const IntRpEntry& e) {
                return e.priority == pri && e.struct_addr == addr;
            }), int_rps_.end());
            ctx.r[2] = 0;
            break;
        }
        case 0x0A: // ChangeClearRCnt(t, flag)
            if (trace_) std::printf("[BIOS] ChangeClearRCnt(t=%u, flag=%u)\n", ctx.r[4], ctx.r[5]);
            ctx.r[2] = 0;
            break;
        default:
            if (trace_) {
                std::printf("[BIOS] C0(0x%02X) a0=0x%08X a1=0x%08X a2=0x%08X\n", fn, ctx.r[4], ctx.r[5], ctx.r[6]);
            }
            ctx.r[2] = 0;
            break;
    }
}

} // namespace spyro3::runtime

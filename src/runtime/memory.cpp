#include "runtime/memory.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace spyro3::runtime {

Memory::Memory()
    : ram_(kRamSize, 0)
    , bios_(kBiosSize, 0) {
    reset();
}

void Memory::reset() {
    std::fill(ram_.begin(), ram_.end(), u8{0});
    scratchpad_.fill(0);
    std::fill(bios_.begin(), bios_.end(), u8{0});
    io_.fill(0);
    gpu_.reset();
    cdrom_.reset();
    cdrom_.attach_spu(&spu_);
    dma_.reset();
    sio0_.reset();
    spu_.reset();
    i_stat_ = 0;
    i_mask_ = 0;
    for (int i = 0; i < 3; ++i) {
        timer_val_[i] = 0;
        timer_mode_[i] = 0;
        timer_target_[i] = 0xFFFFu;
    }
    vblank_counter_ = 0;

    // Seed PS1 BIOS RAM-size globals and default exception/BIOS jump stubs so Psy-Q reads sane values.
    // Standard BIOS leaves 2 MB RAM size info and basic kernel tables in low RAM (0x00000000..0x0000FFFF).
    write_le32(&ram_[0x00000060], 0x00200000u);
}

void Memory::load_psx_exe(const PsxExe& exe) {
    const u32 phys = psx_phys_addr(exe.header.t_addr);
    if (phys < kRamSize) {
        const std::size_t copy_len = std::min<std::size_t>(exe.payload.size(), kRamSize - phys);
        std::memcpy(ram_.data() + phys, exe.payload.data(), copy_len);
    }
    if (exe.header.b_size > 0) {
        const u32 bss_phys = psx_phys_addr(exe.header.b_addr);
        if (bss_phys < kRamSize) {
            const std::size_t zero_len = std::min<std::size_t>(exe.header.b_size, kRamSize - bss_phys);
            std::memset(ram_.data() + bss_phys, 0, zero_len);
        }
    }
}

void Memory::raise_irq(u32 irq_bit) {
    i_stat_ |= (1u << (irq_bit & 31u));
}

void Memory::tick_fast_timers(u32 cycles) {
    // Timer 2 & SIO0 ACK advance even inside IRQ handlers (used by Psy-Q libpad microsecond waits).
    const u32 t2_step = (timer_mode_[2] & 0x0200u) ? std::max<u32>(1u, cycles >> 3) : cycles;
    timer_val_[2] += t2_step;
    if (timer_target_[2] > 0 && timer_val_[2] >= timer_target_[2]) {
        if (timer_mode_[2] & 0x0010u) {
            raise_irq(6);
        }
        if (timer_mode_[2] & 0x0008u) {
            timer_val_[2] = 0;
        }
    }
    timer_val_[2] &= 0xFFFFu;
    if (sio0_.tick()) {
        raise_irq(7);
    }
}

void Memory::tick_hardware(u32 cycles) {
    // Advance root counters (timer 1 counts HBlanks ~263 per frame, timers 0/2 count system clocks).
    timer_val_[0] = (timer_val_[0] + cycles) & 0xFFFFu;
    tick_fast_timers(cycles);

    // Real NTSC PS1 CPU runs at 33.8688 MHz: 564,480 cycles per 59.94 Hz VBlank (~263 HBlanks/frame).
    static constexpr u32 kCyclesPerVblank = 564480u;
    static constexpr u32 kCyclesPerHblank = 2146u;
    const u32 old_hb = vblank_counter_ / kCyclesPerHblank;
    vblank_counter_ += cycles;
    const u32 new_hb = vblank_counter_ / kCyclesPerHblank;
    if (new_hb > old_hb) {
        timer_val_[1] = (timer_val_[1] + (new_hb - old_hb)) & 0xFFFFu;
    }
    if (vblank_counter_ >= kCyclesPerVblank) {
        vblank_counter_ -= kCyclesPerVblank;
        raise_irq(0); // VBlank IRQ
    }
    if (cdrom_.tick(cycles)) {
        raise_irq(2); // CD-ROM IRQ
    }
}

u8 Memory::read8(u32 vaddr) {
    const u32 phys = psx_phys_addr(vaddr);
    if (phys < 0x00800000u) {
        return ram_[phys & (kRamSize - 1u)];
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        return scratchpad_[phys - 0x1F800000u];
    }
    if (phys >= 0x1F801040u && phys < 0x1F801050u) {
        return sio0_.read8(phys);
    }
    if (phys >= 0x1F801800u && phys <= 0x1F801803u) {
        return cdrom_.read_reg(phys - 0x1F801800u);
    }
    if (phys >= 0x1F801000u && phys < 0x1F804000u) {
        return io_[phys - 0x1F801000u];
    }
    if (phys >= 0x1FC00000u && phys < 0x1FC80000u) {
        return bios_[phys - 0x1FC00000u];
    }
    return 0;
}

u16 Memory::read16(u32 vaddr) {
    const u32 phys = psx_phys_addr(vaddr);
    if (phys < 0x00800000u) {
        return read_le16(&ram_[phys & (kRamSize - 2u)]);
    }
    if (phys >= 0x1F800000u && phys + 2 <= 0x1F800400u) {
        return read_le16(&scratchpad_[phys - 0x1F800000u]);
    }
    if (phys >= 0x1F801040u && phys < 0x1F801050u) {
        return sio0_.read16(phys);
    }
    if (phys == 0x1F801070u) return static_cast<u16>(i_stat_);
    if (phys == 0x1F801074u) return static_cast<u16>(i_mask_);
    if (phys >= 0x1F801100u && phys < 0x1F801130u) {
        const int idx = static_cast<int>((phys - 0x1F801100u) >> 4);
        switch (phys & 0xFu) {
            case 0x0: return static_cast<u16>(timer_val_[idx]);
            case 0x4: return static_cast<u16>(timer_mode_[idx]);
            case 0x8: return static_cast<u16>(timer_target_[idx]);
            default:  return 0;
        }
    }
    if (phys >= 0x1F801C00u && phys < 0x1F801E80u) {
        return spu_.read16(phys);
    }
    if (phys >= 0x1F801000u && phys + 2 <= 0x1F804000u) {
        return read_le16(&io_[phys - 0x1F801000u]);
    }
    if (phys >= 0x1FC00000u && phys + 2 <= 0x1FC80000u) {
        return read_le16(&bios_[phys - 0x1FC00000u]);
    }
    return 0;
}

u32 Memory::read32(u32 vaddr) {
    const u32 phys = psx_phys_addr(vaddr);
    if (phys < 0x00800000u) {
        return read_le32(&ram_[phys & (kRamSize - 4u)]);
    }
    if (phys >= 0x1F800000u && phys + 4 <= 0x1F800400u) {
        return read_le32(&scratchpad_[phys - 0x1F800000u]);
    }
    if (phys >= 0x1F801040u && phys < 0x1F801050u) {
        return sio0_.read32(phys);
    }
    if (phys == 0x1F801070u) return i_stat_;
    if (phys == 0x1F801074u) return i_mask_;
    if (phys >= 0x1F801080u && phys <= 0x1F8010FCu) {
        return dma_.read_reg(phys);
    }
    if (phys >= 0x1F801100u && phys < 0x1F801130u) {
        const int idx = static_cast<int>((phys - 0x1F801100u) >> 4);
        switch (phys & 0xFu) {
            case 0x0: return timer_val_[idx];
            case 0x4: return timer_mode_[idx];
            case 0x8: return timer_target_[idx];
            default:  return 0;
        }
    }
    if (phys == 0x1F801810u) return gpu_.read_gpuread();
    if (phys == 0x1F801814u) return gpu_.read_gpustat();
    if (phys >= 0x1F801C00u && phys < 0x1F801E80u) {
        return spu_.read32(phys);
    }
    if (phys >= 0x1F801000u && phys + 4 <= 0x1F804000u) {
        return read_le32(&io_[phys - 0x1F801000u]);
    }
    if (phys >= 0x1FC00000u && phys + 4 <= 0x1FC80000u) {
        return read_le32(&bios_[phys - 0x1FC00000u]);
    }
    return 0;
}

void Memory::write8(u32 vaddr, u8 val) {
    const u32 phys = psx_phys_addr(vaddr);
    if (phys < 0x00800000u) {
        ram_[phys & (kRamSize - 1u)] = val;
        return;
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        scratchpad_[phys - 0x1F800000u] = val;
        return;
    }
    if (phys >= 0x1F801040u && phys < 0x1F801050u) {
        if (sio0_.write8(phys, val)) raise_irq(7);
        return;
    }
    if (phys >= 0x1F801800u && phys <= 0x1F801803u) {
        cdrom_.write_reg(phys - 0x1F801800u, val);
        return;
    }
    if (phys >= 0x1F801000u && phys < 0x1F804000u) {
        io_[phys - 0x1F801000u] = val;
        if (log_mmio_) {
            std::printf("[MMIO W8 ] 0x%08X <- 0x%02X\n", phys, val);
        }
    }
}

void Memory::write16(u32 vaddr, u16 val) {
    const u32 phys = psx_phys_addr(vaddr);
    if (phys < 0x00800000u) {
        write_le16(&ram_[phys & (kRamSize - 2u)], val);
        return;
    }
    if (phys >= 0x1F800000u && phys + 2 <= 0x1F800400u) {
        write_le16(&scratchpad_[phys - 0x1F800000u], val);
        return;
    }
    if (phys >= 0x1F801040u && phys < 0x1F801050u) {
        if (sio0_.write16(phys, val)) raise_irq(7);
        return;
    }
    if (phys == 0x1F801070u) { i_stat_ &= val; return; }
    if (phys == 0x1F801074u) { i_mask_ = val & 0x7FFu; return; }
    if (phys >= 0x1F801100u && phys < 0x1F801130u) {
        const int idx = static_cast<int>((phys - 0x1F801100u) >> 4);
        switch (phys & 0xFu) {
            case 0x0: timer_val_[idx] = val; break;
            case 0x4: timer_mode_[idx] = val; timer_val_[idx] = 0; break;
            case 0x8: timer_target_[idx] = val; break;
            default:  break;
        }
        return;
    }
    if (phys >= 0x1F801C00u && phys < 0x1F801E80u) {
        spu_.write16(phys, val);
        return;
    }
    if (phys >= 0x1F801000u && phys + 2 <= 0x1F804000u) {
        write_le16(&io_[phys - 0x1F801000u], val);
        if (log_mmio_) {
            std::printf("[MMIO W16] 0x%08X <- 0x%04X\n", phys, val);
        }
    }
}

void Memory::write32(u32 vaddr, u32 val) {
    const u32 phys = psx_phys_addr(vaddr);
    if (phys < 0x00800000u) {
        write_le32(&ram_[phys & (kRamSize - 4u)], val);
        return;
    }
    if (phys >= 0x1F800000u && phys + 4 <= 0x1F800400u) {
        write_le32(&scratchpad_[phys - 0x1F800000u], val);
        return;
    }
    if (phys >= 0x1F801040u && phys < 0x1F801050u) {
        if (sio0_.write32(phys, val)) raise_irq(7);
        return;
    }
    if (phys == 0x1F801070u) { i_stat_ &= val; return; }
    if (phys == 0x1F801074u) { i_mask_ = val & 0x7FFu; return; }
    if (phys >= 0x1F801080u && phys <= 0x1F8010FCu) {
        if (dma_.write_reg(phys, val, *this, gpu_, cdrom_, spu_)) {
            raise_irq(3); // DMA IRQ
        }
        return;
    }
    if (phys >= 0x1F801100u && phys < 0x1F801130u) {
        const int idx = static_cast<int>((phys - 0x1F801100u) >> 4);
        switch (phys & 0xFu) {
            case 0x0: timer_val_[idx] = val & 0xFFFFu; break;
            case 0x4: timer_mode_[idx] = val & 0xFFFFu; timer_val_[idx] = 0; break;
            case 0x8: timer_target_[idx] = val & 0xFFFFu; break;
            default:  break;
        }
        return;
    }
    if (phys == 0x1F801810u) { gpu_.write_gp0(val); return; }
    if (phys == 0x1F801814u) { gpu_.write_gp1(val); return; }
    if (phys >= 0x1F801C00u && phys < 0x1F801E80u) {
        spu_.write32(phys, val);
        return;
    }
    if (phys >= 0x1F801000u && phys + 4 <= 0x1F804000u) {
        write_le32(&io_[phys - 0x1F801000u], val);
        if (log_mmio_) {
            std::printf("[MMIO W32] 0x%08X <- 0x%08X\n", phys, val);
        }
    }
}

} // namespace spyro3::runtime

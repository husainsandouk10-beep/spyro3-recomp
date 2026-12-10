#pragma once

#include "common/psx_exe.hpp"
#include "common/types.hpp"
#include "runtime/cdrom.hpp"
#include "runtime/dma.hpp"
#include "runtime/gpu.hpp"
#include "runtime/sio0.hpp"
#include "runtime/spu.hpp"
#include <array>
#include <vector>

namespace spyro3::runtime {

class Memory {
public:
    static constexpr u32 kRamSize = 2u * 1024u * 1024u;        // 2 MB
    static constexpr u32 kScratchpadSize = 1024u;              // 1 KB
    static constexpr u32 kBiosSize = 512u * 1024u;             // 512 KB
    static constexpr u32 kIoSize = 0x3000u;                    // 0x1F801000..0x1F803FFF

    Memory();
    void reset();
    void load_psx_exe(const PsxExe& exe);

    u8  read8(u32 vaddr);
    u16 read16(u32 vaddr);
    u32 read32(u32 vaddr);

    void write8(u32 vaddr, u8 val);
    void write16(u32 vaddr, u16 val);
    void write32(u32 vaddr, u32 val);

    // Advances root timers, CD-ROM state, and optional VBlank IRQ.
    void tick_hardware(u32 cycles);
    void tick_fast_timers(u32 cycles);
    void raise_irq(u32 irq_bit);
    bool irq_pending() const { return (i_stat_ & i_mask_) != 0; }
    u32 i_stat() const { return i_stat_; }
    u32 i_mask() const { return i_mask_; }

    u8* ram_ptr() { return ram_.data(); }
    const u8* ram_ptr() const { return ram_.data(); }

    Gpu& gpu() { return gpu_; }
    const Gpu& gpu() const { return gpu_; }
    Cdrom& cdrom() { return cdrom_; }
    const Cdrom& cdrom() const { return cdrom_; }
    Dma& dma() { return dma_; }
    const Dma& dma() const { return dma_; }
    Sio0& sio0() { return sio0_; }
    const Sio0& sio0() const { return sio0_; }
    Spu& spu() { return spu_; }
    const Spu& spu() const { return spu_; }

    void set_log_mmio(bool enabled) { log_mmio_ = enabled; }

private:
    std::vector<u8> ram_;
    std::array<u8, kScratchpadSize> scratchpad_{};
    std::vector<u8> bios_;
    std::array<u8, kIoSize> io_{};

    Gpu gpu_;
    Cdrom cdrom_;
    Dma dma_;
    Sio0 sio0_;
    Spu spu_;

    u32 i_stat_ = 0;
    u32 i_mask_ = 0;
    u32 timer_val_[3] = {};
    u32 timer_mode_[3] = {};
    u32 timer_target_[3] = {};
    u32 vblank_counter_ = 0;
    bool log_mmio_ = false;
};

} // namespace spyro3::runtime

#pragma once

#include "common/types.hpp"
#include <array>

namespace spyro3::runtime {

class Memory;
class Gpu;
class Cdrom;
class Spu;

struct DmaChannel {
    u32 madr = 0; // Base address
    u32 bcr  = 0; // Block control
    u32 chcr = 0; // Channel control
};

// PlayStation 1 7-channel DMA controller (0x1F801080..0x1F8010FF).
class Dma {
public:
    Dma();
    void reset();

    u32 read_reg(u32 phys_addr) const;
    // Returns true if a DMA IRQ (I_STAT bit 3) was triggered.
    bool write_reg(u32 phys_addr, u32 val, Memory& mem, Gpu& gpu, Cdrom& cdrom, Spu& spu);

    u64 transfers_completed() const { return transfers_; }
    void set_log(bool enabled) { log_ = enabled; }

private:
    bool execute_channel(int ch, Memory& mem, Gpu& gpu, Cdrom& cdrom, Spu& spu);
    bool complete_channel(int ch);

    std::array<DmaChannel, 7> channels_{};
    u32 dpcr_ = 0x07654321u;
    u32 dicr_ = 0;
    u64 transfers_ = 0;
    bool log_ = false;
};

} // namespace spyro3::runtime

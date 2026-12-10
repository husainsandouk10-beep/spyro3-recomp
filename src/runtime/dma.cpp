#include "runtime/dma.hpp"
#include "runtime/cdrom.hpp"
#include "runtime/gpu.hpp"
#include "runtime/memory.hpp"
#include "runtime/spu.hpp"

#include <cstdio>

namespace spyro3::runtime {

Dma::Dma() {
    reset();
}

void Dma::reset() {
    channels_.fill(DmaChannel{});
    dpcr_ = 0x07654321u;
    dicr_ = 0;
    transfers_ = 0;
}

u32 Dma::read_reg(u32 phys_addr) const {
    if (phys_addr == 0x1F8010F0u) return dpcr_;
    if (phys_addr == 0x1F8010F4u) return dicr_;

    const int ch = static_cast<int>((phys_addr - 0x1F801080u) >> 4);
    if (ch < 0 || ch >= 7) return 0;
    switch (phys_addr & 0xFu) {
        case 0x0: return channels_[ch].madr;
        case 0x4: return channels_[ch].bcr;
        case 0x8: return channels_[ch].chcr;
        default:  return 0;
    }
}

bool Dma::write_reg(u32 phys_addr, u32 val, Memory& mem, Gpu& gpu, Cdrom& cdrom, Spu& spu) {
    if (phys_addr == 0x1F8010F0u) {
        dpcr_ = val;
        return false;
    }
    if (phys_addr == 0x1F8010F4u) {
        // Bits 24..30 are write-1-to-clear IRQ flags; bit 31 is master flag.
        const u32 ack = (val >> 24) & 0x7Fu;
        u32 flags = ((dicr_ >> 24) & 0x7Fu) & ~ack;
        dicr_ = (val & 0x00FF803Fu) | (flags << 24);
        const bool master_irq = (dicr_ & (1u << 15)) != 0 ||
            (((dicr_ & (1u << 23)) != 0) && (((dicr_ >> 16) & flags) != 0));
        if (master_irq) dicr_ |= (1u << 31);
        return false;
    }

    const int ch = static_cast<int>((phys_addr - 0x1F801080u) >> 4);
    if (ch < 0 || ch >= 7) return false;

    switch (phys_addr & 0xFu) {
        case 0x0: channels_[ch].madr = val & 0x00FFFFFFu; break;
        case 0x4: channels_[ch].bcr = val; break;
        case 0x8: {
            channels_[ch].chcr = val;
            const bool start_busy = (val & (1u << 24)) != 0;
            const bool manual_trigger = (val & (1u << 28)) != 0;
            const u32 sync_mode = (val >> 9) & 3u;
            if (start_busy && (sync_mode != 0 || manual_trigger)) {
                return execute_channel(ch, mem, gpu, cdrom, spu);
            }
            break;
        }
        default: break;
    }
    return false;
}

bool Dma::complete_channel(int ch) {
    channels_[ch].chcr &= ~((1u << 24) | (1u << 28));
    ++transfers_;

    const u32 ch_irq_enable = (dicr_ >> 16) & 0x7Fu;
    if (ch_irq_enable & (1u << ch)) {
        dicr_ |= (1u << (24 + ch));
    }
    const bool prev_master = (dicr_ & (1u << 31)) != 0;
    const u32 flags = (dicr_ >> 24) & 0x7Fu;
    const bool new_master = (dicr_ & (1u << 15)) != 0 ||
        (((dicr_ & (1u << 23)) != 0) && ((ch_irq_enable & flags) != 0));
    if (new_master) dicr_ |= (1u << 31);
    else dicr_ &= ~(1u << 31);

    return !prev_master && new_master;
}

bool Dma::execute_channel(int ch, Memory& mem, Gpu& gpu, Cdrom& cdrom, Spu& spu) {
    auto& c = channels_[ch];
    const bool from_ram = (c.chcr & 1u) != 0;
    const s32 step = (c.chcr & 2u) ? -4 : 4;
    const u32 sync_mode = (c.chcr >> 9) & 3u;
    u32 addr = c.madr & 0x001FFFFCu;

    if (log_) {
        std::printf("[DMA%d] mode=%u dir=%s addr=0x%08X bcr=0x%08X\n",
            ch, sync_mode, from_ram ? "RAM->DEV" : "DEV->RAM", addr, c.bcr);
    }

    if (ch == 6) {
        // OTC (Reverse Clear Ordering Table)
        u32 count = c.bcr & 0xFFFFu;
        if (count == 0) count = 0x10000u;
        while (count > 0) {
            const u32 val = (count == 1) ? 0x00FFFFFFu : ((addr - 4u) & 0x001FFFFFu);
            mem.write32(addr, val);
            addr = (addr - 4u) & 0x001FFFFCu;
            --count;
        }
        return complete_channel(ch);
    }

    if (ch == 2) {
        // GPU DMA
        if (sync_mode == 2) {
            // Linked-list ordering table
            u32 guard = 0;
            while (guard++ < 65536u) {
                const u32 header = mem.read32(addr);
                const u32 word_count = header >> 24;
                for (u32 i = 1; i <= word_count; ++i) {
                    gpu.write_gp0(mem.read32((addr + i * 4u) & 0x001FFFFCu));
                }
                const u32 next = header & 0x00FFFFFFu;
                if (next == 0x00FFFFFFu || (next & 0x00800000u) != 0) break;
                addr = next & 0x001FFFFCu;
            }
        } else {
            const u32 bs = (c.bcr & 0xFFFFu) ? (c.bcr & 0xFFFFu) : 0x10000u;
            const u32 ba = (sync_mode == 1) ? ((c.bcr >> 16) ? (c.bcr >> 16) : 0x10000u) : 1u;
            const u32 words = bs * ba;
            for (u32 i = 0; i < words; ++i) {
                if (from_ram) {
                    gpu.write_gp0(mem.read32(addr));
                } else {
                    mem.write32(addr, gpu.read_gpuread());
                }
                addr = static_cast<u32>(static_cast<s32>(addr) + step) & 0x001FFFFCu;
            }
        }
        c.madr = addr;
        return complete_channel(ch);
    }

    if (ch == 3) {
        // CD-ROM -> RAM DMA
        u32 words = c.bcr & 0xFFFFu;
        if (words == 0) words = 0x10000u;
        for (u32 i = 0; i < words; ++i) {
            mem.write32(addr, cdrom.read_data_word());
            addr = (addr + 4u) & 0x001FFFFCu;
        }
        c.madr = addr;
        return complete_channel(ch);
    }

    if (ch == 4) {
        // SPU DMA (RAM <-> SPU RAM)
        const u32 bs = (c.bcr & 0xFFFFu) ? (c.bcr & 0xFFFFu) : 0x10000u;
        const u32 ba = (sync_mode == 1) ? ((c.bcr >> 16) ? (c.bcr >> 16) : 0x10000u) : 1u;
        const u32 words = bs * ba;
        for (u32 i = 0; i < words; ++i) {
            if (from_ram) {
                spu.dma_write_word(mem.read32(addr));
            } else {
                mem.write32(addr, spu.dma_read_word());
            }
            addr = static_cast<u32>(static_cast<s32>(addr) + step) & 0x001FFFFCu;
        }
        c.madr = addr;
        return complete_channel(ch);
    }

    // Other channels (MDEC, PIO): complete cleanly for boot bring-up.
    return complete_channel(ch);
}

} // namespace spyro3::runtime

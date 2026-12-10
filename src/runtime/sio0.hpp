#pragma once

#include "common/types.hpp"
#include <deque>

namespace spyro3::runtime {

struct PadState {
    // Active-low 16-bit button mask (0 = pressed, 1 = released):
    // bit 0:Select, 1:L3, 2:R3, 3:Start, 4:Up, 5:Right, 6:Down, 7:Left
    // bit 8:L2, 9:R2, 10:L1, 11:R1, 12:Triangle, 13:Circle, 14:Cross, 15:Square
    u16 buttons = 0xFFFFu;
    u8 rx = 0x80; // Right stick X (0x00=left, 0x80=center, 0xFF=right)
    u8 ry = 0x80; // Right stick Y (0x00=up,   0x80=center, 0xFF=down)
    u8 lx = 0x80; // Left stick X
    u8 ly = 0x80; // Left stick Y
};

// PlayStation 1 SIO0 Controller / Memory Card serial bus (0x1F801040..0x1F80104E).
// Emulates an official PS1 DualShock (Digital 0x41 + Analog 0x73 + Config Mode) on Port 1.
class Sio0 {
public:
    Sio0();
    void reset();

    void set_pad1(const PadState& state) { pad1_ = state; }
    const PadState& pad1() const { return pad1_; }

    u8  read8(u32 phys_addr);
    u16 read16(u32 phys_addr);
    u32 read32(u32 phys_addr);

    bool write8(u32 phys_addr, u8 val);
    bool write16(u32 phys_addr, u16 val);
    bool write32(u32 phys_addr, u32 val);

    // Advances pending ACK IRQ delay; returns true if IRQ 7 should be raised.
    bool tick();

    u64 pad_polls() const { return pad_polls_; }

private:
    bool transfer_byte(u8 tx);
    void reset_transaction();

    PadState pad1_{};

    u16 mode_ = 0;
    u16 ctrl_ = 0;
    u16 baud_ = 0x0088;
    bool irq_flag_ = false;
    bool ack_pending_ = false;
    u32 ack_delay_ = 0;

    std::deque<u8> rx_fifo_;

    // Active serial device state
    enum class Device { None, Pad1, MemCard1 };
    Device active_dev_ = Device::None;
    u32 byte_idx_ = 0;
    u8 active_cmd_ = 0;
    bool analog_mode_ = false;
    bool config_mode_ = false;
    u8 cmd_reply_[10] = {};
    u32 cmd_len_ = 0;

    u64 pad_polls_ = 0;
};

} // namespace spyro3::runtime

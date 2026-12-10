#include "runtime/sio0.hpp"

#include <cstdio>
#include <cstring>

namespace spyro3::runtime {

Sio0::Sio0() {
    reset();
}

void Sio0::reset() {
    mode_ = 0;
    ctrl_ = 0;
    baud_ = 0x0088;
    irq_flag_ = false;
    ack_pending_ = false;
    ack_delay_ = 0;
    rx_fifo_.clear();
    analog_mode_ = false;
    config_mode_ = false;
    pad_polls_ = 0;
    reset_transaction();
}

void Sio0::reset_transaction() {
    active_dev_ = Device::None;
    byte_idx_ = 0;
    active_cmd_ = 0;
    cmd_len_ = 0;
    ack_pending_ = false;
    ack_delay_ = 0;
}

bool Sio0::tick() {
    return false;
}

bool Sio0::transfer_byte(u8 tx) {
    u8 rx = 0xFF;
    bool do_ack = false;

    const bool cs_selected = (ctrl_ & 0x0002u) != 0;
    const u32 port = (ctrl_ >> 13) & 1u;

    if (cs_selected && port == 0) {
        if (byte_idx_ == 0) {
            if (tx == 0x01) {
                active_dev_ = Device::Pad1;
                rx = 0xFF;
                do_ack = true;
                byte_idx_ = 1;
            } else {
                // Port 1 Memory Card (0x81) or unknown: no ACK (no card inserted).
                active_dev_ = Device::None;
                rx = 0xFF;
                do_ack = false;
            }
        } else if (active_dev_ == Device::Pad1) {
            if (byte_idx_ == 1) {
                active_cmd_ = tx;
                std::memset(cmd_reply_, 0x00, sizeof(cmd_reply_));

                const u8 id = config_mode_ ? 0xF3u : (analog_mode_ ? 0x73u : 0x41u);
                cmd_reply_[1] = id;
                cmd_reply_[2] = 0x5Au;

                if (tx == 0x42) { // Read Controller
                    ++pad_polls_;
                    cmd_reply_[3] = static_cast<u8>(pad1_.buttons & 0xFFu);
                    cmd_reply_[4] = static_cast<u8>((pad1_.buttons >> 8) & 0xFFu);
                    if (analog_mode_ || config_mode_) {
                        cmd_reply_[5] = pad1_.rx;
                        cmd_reply_[6] = pad1_.ry;
                        cmd_reply_[7] = pad1_.lx;
                        cmd_reply_[8] = pad1_.ly;
                        cmd_len_ = 9;
                    } else {
                        cmd_len_ = 5;
                    }
                } else if (tx == 0x43) { // Enter/Exit Config Mode
                    cmd_reply_[3] = static_cast<u8>(pad1_.buttons & 0xFFu);
                    cmd_reply_[4] = static_cast<u8>((pad1_.buttons >> 8) & 0xFFu);
                    if (analog_mode_ || config_mode_) {
                        cmd_reply_[5] = pad1_.rx;
                        cmd_reply_[6] = pad1_.ry;
                        cmd_reply_[7] = pad1_.lx;
                        cmd_reply_[8] = pad1_.ly;
                        cmd_len_ = 9;
                    } else {
                        cmd_len_ = 5;
                    }
                } else if (config_mode_ && tx == 0x44) { // Set Analog/Digital Mode
                    cmd_len_ = 9;
                } else if (config_mode_ && tx == 0x45) { // Query DualShock Model
                    cmd_reply_[3] = 0x01; // DualShock
                    cmd_reply_[4] = 0x02;
                    cmd_reply_[5] = analog_mode_ ? 0x01 : 0x00;
                    cmd_reply_[6] = 0x02;
                    cmd_reply_[7] = 0x01;
                    cmd_reply_[8] = 0x00;
                    cmd_len_ = 9;
                } else if (config_mode_ && tx == 0x46) { // Query Actuator
                    cmd_reply_[4] = 0x00; cmd_reply_[5] = 0x01; cmd_reply_[6] = 0x02;
                    cmd_reply_[7] = 0x00; cmd_reply_[8] = 0x0A;
                    cmd_len_ = 9;
                } else if (config_mode_ && tx == 0x47) { // Query Combos
                    cmd_reply_[5] = 0x02; cmd_reply_[6] = 0x00; cmd_reply_[7] = 0x01;
                    cmd_len_ = 9;
                } else if (config_mode_ && tx == 0x4C) { // Query Modes
                    cmd_reply_[6] = 0x04;
                    cmd_len_ = 9;
                } else if (config_mode_ && tx == 0x4D) { // Unlock Rumble Motors
                    cmd_reply_[3] = 0xFF; cmd_reply_[4] = 0xFF; cmd_reply_[5] = 0xFF;
                    cmd_reply_[6] = 0xFF; cmd_reply_[7] = 0xFF; cmd_reply_[8] = 0xFF;
                    cmd_len_ = 9;
                } else {
                    // Unsupported command: return 0xFF, no ACK.
                    active_dev_ = Device::None;
                    cmd_len_ = 0;
                }

                if (cmd_len_ > 0) {
                    rx = cmd_reply_[1];
                    do_ack = true;
                    byte_idx_ = 2;
                }
            } else if (byte_idx_ < cmd_len_) {
                // Handle parameter bytes for config commands
                if (active_cmd_ == 0x43 && byte_idx_ == 3) {
                    config_mode_ = (tx == 0x01);
                } else if (active_cmd_ == 0x44 && byte_idx_ == 3) {
                    analog_mode_ = (tx == 0x01);
                }
                rx = cmd_reply_[byte_idx_];
                ++byte_idx_;
                do_ack = (byte_idx_ < cmd_len_); // ACK every byte except the final byte!
            }
        }
    }

    if (rx_fifo_.size() >= 8) rx_fifo_.pop_front();
    rx_fifo_.push_back(rx);

    if (do_ack) {
        ack_pending_ = true;
        if ((ctrl_ & 0x1000u) != 0) {
            irq_flag_ = true;
            return true;
        }
    } else {
        ack_pending_ = false;
    }
    return false;
}

u8 Sio0::read8(u32 phys_addr) {
    const u32 reg = phys_addr & 0xFu;
    if (reg == 0x0) {
        if (rx_fifo_.empty()) return 0xFF;
        const u8 v = rx_fifo_.front();
        rx_fifo_.pop_front();
        return v;
    }
    return static_cast<u8>(read16(phys_addr & ~1u) >> ((phys_addr & 1u) * 8u));
}

u16 Sio0::read16(u32 phys_addr) {
    switch (phys_addr & 0xFu) {
        case 0x0: return read8(phys_addr);
        case 0x4: { // JOY_STAT
            u16 st = 0x0005u; // TX Ready 1 & TX Ready 2
            if (!rx_fifo_.empty()) st |= 0x0002u; // RX FIFO Not Empty
            if (ack_pending_) st |= 0x0080u;      // /ACK active
            if (irq_flag_) st |= 0x0200u;         // IRQ request
            return st;
        }
        case 0x8: return mode_;
        case 0xA: return ctrl_;
        case 0xE: return baud_;
        default:  return 0;
    }
}

u32 Sio0::read32(u32 phys_addr) {
    if ((phys_addr & 0xFu) == 0x0) {
        const u8 b = read8(phys_addr);
        return static_cast<u32>(b) | 0xFFFFFF00u;
    }
    return static_cast<u32>(read16(phys_addr));
}

bool Sio0::write8(u32 phys_addr, u8 val) {
    if ((phys_addr & 0xFu) == 0x0) {
        return transfer_byte(val);
    }
    return write16(phys_addr & ~1u, val);
}

bool Sio0::write16(u32 phys_addr, u16 val) {
    switch (phys_addr & 0xFu) {
        case 0x0:
            return transfer_byte(static_cast<u8>(val & 0xFFu));
        case 0x8:
            mode_ = val;
            break;
        case 0xA:
            ctrl_ = val;
            if (val & 0x0010u) { // Acknowledge IRQ
                irq_flag_ = false;
                ack_pending_ = false;
            }
            if (val & 0x0040u) { // Reset SIO0
                ctrl_ = 0;
                irq_flag_ = false;
                rx_fifo_.clear();
                reset_transaction();
            }
            if ((val & 0x0002u) == 0) { // /CS deasserted -> end transaction
                reset_transaction();
            }
            break;
        case 0xE:
            baud_ = val;
            break;
        default:
            break;
    }
    return false;
}

bool Sio0::write32(u32 phys_addr, u32 val) {
    if ((phys_addr & 0xFu) == 0x0) {
        return transfer_byte(static_cast<u8>(val & 0xFFu));
    }
    return write16(phys_addr, static_cast<u16>(val & 0xFFFFu));
}

} // namespace spyro3::runtime

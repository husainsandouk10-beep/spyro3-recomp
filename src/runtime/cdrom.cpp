#include "runtime/cdrom.hpp"
#include "runtime/spu.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace spyro3::runtime {

namespace {

constexpr s32 kXaPos[4] = {0, 60, 115, 98};
constexpr s32 kXaNeg[4] = {0, 0, -52, -55};

// 7-phase x 16-tap Blackman-windowed Sinc low-pass FIR table for exact 37.8k/18.9k -> 44.1k
// XA-ADPCM resampling (eliminates >9.45 kHz imaging hiss/garble on 18.9 kHz character voices!).
const std::array<std::array<s32, 16>, 7>& get_xa_fir_table() {
    static const auto table = []() {
        std::array<std::array<s32, 16>, 7> t{};
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kCutoff = 0.43; // Normalized to input sample rate (0.5 = Nyquist)
        for (int phase = 0; phase < 7; ++phase) {
            const double mu = static_cast<double>(phase) / 7.0;
            double w[16]{};
            double sum = 0.0;
            for (int i = 0; i < 16; ++i) {
                const double x = (static_cast<double>(i) - 7.0) - mu;
                const double arg = 2.0 * kCutoff * x;
                const double sinc = (std::abs(arg) < 1e-9) ? 1.0 : (std::sin(kPi * arg) / (kPi * arg));
                const double n = static_cast<double>(i) / 15.0;
                const double blackman = 0.42 - 0.5 * std::cos(2.0 * kPi * n) + 0.08 * std::cos(4.0 * kPi * n);
                w[i] = (2.0 * kCutoff) * sinc * blackman;
                sum += w[i];
            }
            s32 int_sum = 0;
            for (int i = 0; i < 16; ++i) {
                t[phase][i] = static_cast<s32>(std::llround((w[i] / sum) * 32768.0));
                int_sum += t[phase][i];
            }
            // Guarantee exact unity DC gain (32768) with zero rounding drift.
            t[phase][7] += (32768 - int_sum);
        }
        return t;
    }();
    return table;
}

inline s16 clamp_s16(s32 v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return static_cast<s16>(v);
}

u8 from_bcd(u8 b) {
    return static_cast<u8>(((b >> 4) * 10u) + (b & 0x0Fu));
}

u8 to_bcd(u8 v) {
    return static_cast<u8>(((v / 10u) << 4) | (v % 10u));
}

} // namespace

Cdrom::Cdrom() {
    reset();
}

void Cdrom::reset() {
    index_ = 0;
    irq_enable_ = 0x1Fu; // PS1 BIOS leaves CD-ROM IRQs enabled at EXE boot
    irq_flag_ = 0;
    mode_ = 0;
    filter_file_ = 0;
    filter_channel_ = 0;
    muted_ = false;
    adp_mute_ = false;
    atv_ = {0x80, 0x00, 0x80, 0x00};
    atv_pending_ = {0x80, 0x00, 0x80, 0x00};
    last_hdr_.fill(0);
    reset_xa_state();

    param_fifo_.clear();
    resp_fifo_.clear();
    event_queue_.clear();
    data_buf_.clear();
    data_pos_ = 0;
    bfrd_ = false;
    target_lba_ = 0;
    cur_lba_ = 0;
    read_delay_ = 0;
    reading_ = false;
    seeking_ = false;
    motor_on_ = true;
    cmd_count_ = 0;
    sectors_read_ = 0;
    xa_sectors_decoded_ = 0;
}

void Cdrom::reset_xa_state() {
    xa_old_l_ = 0;
    xa_older_l_ = 0;
    xa_old_r_ = 0;
    xa_older_r_ = 0;
    xa_ring_l_.fill(0);
    xa_ring_r_.fill(0);
    xa_ring_pos_ = 0;
    xa_resamp_accum_ = 0;
}

u8 Cdrom::make_stat() const {
    u8 s = 0;
    if (motor_on_) s |= 0x02u;
    if (reading_)  s |= 0x20u;
    if (seeking_)  s |= 0x40u;
    return s;
}

void Cdrom::queue_event(u8 irq_type, std::vector<u8> response, u32 delay_ticks) {
    event_queue_.push_back(PendingEvent{irq_type, std::move(response), delay_ticks});
}

void Cdrom::emit_xa_sample(s16 left, s16 right, u32 in_rate) {
    if (!spu_ || in_rate == 0) return;

    // Apply CD-ROM stereo volume matrix (ATV0..ATV3).
    s16 cur_l = 0;
    s16 cur_r = 0;
    if (!muted_ && !adp_mute_) {
        const s32 ml = (static_cast<s32>(left) * atv_[0] + static_cast<s32>(right) * atv_[3]) >> 7;
        const s32 mr = (static_cast<s32>(left) * atv_[1] + static_cast<s32>(right) * atv_[2]) >> 7;
        cur_l = clamp_s16(ml);
        cur_r = clamp_s16(mr);
    }

    // Push into 16-tap polyphase Blackman-Sinc FIR ring buffer (removes high-frequency
    // imaging hiss/garble when upsampling 18.9 kHz mono voices & 37.8 kHz music -> 44.1 kHz!).
    xa_ring_l_[xa_ring_pos_] = cur_l;
    xa_ring_r_[xa_ring_pos_] = cur_r;
    xa_ring_pos_ = (xa_ring_pos_ + 1) & (kXaFirTaps - 1);

    constexpr u32 kOutRate = Spu::kSampleRate;
    const auto& fir = get_xa_fir_table();
    while (xa_resamp_accum_ < kOutRate) {
        const int phase = static_cast<int>((static_cast<u64>(xa_resamp_accum_) * 7u) / kOutRate);
        const auto& taps = fir[std::clamp(phase, 0, 6)];
        s32 acc_l = 16384;
        s32 acc_r = 16384;
        for (int i = 0; i < kXaFirTaps; ++i) {
            const int idx = (xa_ring_pos_ + i) & (kXaFirTaps - 1);
            acc_l += static_cast<s32>(xa_ring_l_[idx]) * taps[i];
            acc_r += static_cast<s32>(xa_ring_r_[idx]) * taps[i];
        }
        spu_->push_cd_audio(clamp_s16(acc_l >> 15), clamp_s16(acc_r >> 15));
        xa_resamp_accum_ += in_rate;
    }
    xa_resamp_accum_ -= kOutRate;
}

void Cdrom::decode_xa_sector(const u8 raw[PsxDisc::kRawSectorSize]) {
    const u8 file = raw[16];
    const u8 channel = raw[17];
    const u8 coding = raw[19];

    // If Setmode bit 3 (XA-ADPCM Filter Enable) is set, only play sectors matching Setfilter!
    if ((mode_ & 0x08u) != 0) {
        if (file != filter_file_ || channel != filter_channel_) {
            return;
        }
    }

    const bool stereo = (coding & 0x03u) == 1u;
    const u32 in_rate = ((coding >> 2) & 0x03u) == 1u ? 18900u : 37800u;
    const bool is_8bit = ((coding >> 4) & 0x03u) == 1u;

    ++xa_sectors_decoded_;

    auto decode_unit_4bit = [](const u8* grp, int su, s32& old, s32& older, s16 out[28]) {
        const u8 param = grp[4 + su];
        u32 range = param & 0x0Fu;
        if (range > 12u) range = 9u;
        const u32 filter = (param >> 4) & 0x03u;
        const s32 f0 = kXaPos[filter];
        const s32 f1 = kXaNeg[filter];

        for (int i = 0; i < 28; ++i) {
            const u8 b = grp[16 + i * 4 + (su >> 1)];
            const u32 n = (su & 1) ? ((b >> 4) & 0x0Fu) : (b & 0x0Fu);
            const s32 signed_n = static_cast<s32>(static_cast<s16>(n << 12)) >> range;
            const s32 sample = clamp_s16(signed_n + ((old * f0 + older * f1 + 32) >> 6));
            out[i] = static_cast<s16>(sample);
            older = old;
            old = sample;
        }
    };

    auto decode_unit_8bit = [](const u8* grp, int su, s32& old, s32& older, s16 out[28]) {
        const u8 param = grp[4 + su];
        u32 range = param & 0x0Fu;
        if (range > 8u) range = 8u;
        const u32 filter = (param >> 4) & 0x03u;
        const s32 f0 = kXaPos[filter];
        const s32 f1 = kXaNeg[filter];

        for (int i = 0; i < 28; ++i) {
            const u8 b = grp[16 + i * 4 + su];
            const s32 signed_b = static_cast<s32>(static_cast<s16>(static_cast<u16>(b) << 8)) >> range;
            const s32 sample = clamp_s16(signed_b + ((old * f0 + older * f1 + 32) >> 6));
            out[i] = static_cast<s16>(sample);
            older = old;
            old = sample;
        }
    };

    s16 buf_l[28]{};
    s16 buf_r[28]{};

    for (int g = 0; g < 18; ++g) {
        const u8* grp = raw + 24 + g * 128;
        if (!is_8bit) {
            if (stereo) {
                for (int pair = 0; pair < 4; ++pair) {
                    decode_unit_4bit(grp, pair * 2 + 0, xa_old_l_, xa_older_l_, buf_l);
                    decode_unit_4bit(grp, pair * 2 + 1, xa_old_r_, xa_older_r_, buf_r);
                    for (int i = 0; i < 28; ++i) {
                        emit_xa_sample(buf_l[i], buf_r[i], in_rate);
                    }
                }
            } else {
                for (int su = 0; su < 8; ++su) {
                    decode_unit_4bit(grp, su, xa_old_l_, xa_older_l_, buf_l);
                    for (int i = 0; i < 28; ++i) {
                        emit_xa_sample(buf_l[i], buf_l[i], in_rate);
                    }
                }
            }
        } else {
            if (stereo) {
                for (int pair = 0; pair < 2; ++pair) {
                    decode_unit_8bit(grp, pair * 2 + 0, xa_old_l_, xa_older_l_, buf_l);
                    decode_unit_8bit(grp, pair * 2 + 1, xa_old_r_, xa_older_r_, buf_r);
                    for (int i = 0; i < 28; ++i) {
                        emit_xa_sample(buf_l[i], buf_r[i], in_rate);
                    }
                }
            } else {
                for (int su = 0; su < 4; ++su) {
                    decode_unit_8bit(grp, su, xa_old_l_, xa_older_l_, buf_l);
                    for (int i = 0; i < 28; ++i) {
                        emit_xa_sample(buf_l[i], buf_l[i], in_rate);
                    }
                }
            }
        }
    }
}

void Cdrom::load_next_sector() {
    const bool whole_sector = (mode_ & 0x20u) != 0;
    data_pos_ = 0;
    bfrd_ = false;

    u8 raw[PsxDisc::kRawSectorSize] = {};
    const bool ok = (disc_ && disc_->is_open() && disc_->read_sector_raw(cur_lba_, raw));
    if (ok) {
        std::memcpy(last_hdr_.data(), raw + 12, 8);
    }

    if (whole_sector) {
        data_buf_.assign(2340, 0);
        if (ok) {
            std::memcpy(data_buf_.data(), raw + 12, 2340);
        }
    } else {
        data_buf_.assign(PsxDisc::kUserDataSize, 0);
        if (ok) {
            std::memcpy(data_buf_.data(), raw + 24, PsxDisc::kUserDataSize);
        }
    }
    ++cur_lba_;
    ++sectors_read_;
}

bool Cdrom::tick(u32 cycles) {
    // 1. The physical CD-ROM disc keeps spinning at exact 1x/2x speed even while GetlocP/command IRQs
    //    are pending! Always advance XA-ADPCM audio streaming so GetlocP polling never causes audio underruns.
    bool data_sector_ready = false;
    if (reading_) {
        const s32 sector_cycles = (mode_ & 0x80u) ? 225792 : 451584;
        read_delay_ -= static_cast<s32>(cycles);
        while (read_delay_ <= 0) {
            if ((mode_ & 0x40u) != 0 && disc_ && disc_->is_open()) {
                u8 raw[PsxDisc::kRawSectorSize] = {};
                if (disc_->read_sector_raw(cur_lba_, raw) && (raw[18] & 0x44u) == 0x44u) {
                    read_delay_ += sector_cycles;
                    std::memcpy(last_hdr_.data(), raw + 12, 8);
                    decode_xa_sector(raw);
                    ++cur_lba_;
                    ++sectors_read_;
                    continue;
                }
            }
            // Regular data sector: wait until any previous IRQ is acknowledged before raising INT1.
            if ((irq_flag_ & 0x07u) != 0 || !event_queue_.empty()) {
                read_delay_ = 0;
                break;
            }
            read_delay_ += sector_cycles;
            data_sector_ready = true;
            break;
        }
    }

    // 2. Only pop next queued command/sector IRQ once previous IRQ has been acknowledged.
    if ((irq_flag_ & 0x07u) != 0) {
        return false;
    }

    if (!event_queue_.empty()) {
        auto& ev = event_queue_.front();
        if (ev.delay_ticks > 0) {
            --ev.delay_ticks;
            return false;
        }
        resp_fifo_.clear();
        for (u8 b : ev.response) resp_fifo_.push_back(b);
        irq_flag_ = static_cast<u8>((irq_flag_ & ~0x07u) | (ev.irq_type & 0x07u));
        event_queue_.pop_front();
        return (irq_enable_ & irq_flag_ & 0x1Fu) != 0;
    }

    if (data_sector_ready) {
        load_next_sector();
        resp_fifo_.clear();
        resp_fifo_.push_back(make_stat());
        irq_flag_ = static_cast<u8>((irq_flag_ & ~0x07u) | 1u); // INT1 DataReady
        return (irq_enable_ & irq_flag_ & 0x1Fu) != 0;
    }

    return false;
}

u8 Cdrom::read_reg(u32 offset) {
    switch (offset & 3u) {
        case 0: { // Status register
            u8 st = index_ & 3u;
            if (param_fifo_.empty()) st |= (1u << 3);
            if (param_fifo_.size() < 16) st |= (1u << 4);
            if (!resp_fifo_.empty()) st |= (1u << 5);
            if (bfrd_ && data_pos_ < data_buf_.size()) st |= (1u << 6);
            return st;
        }
        case 1: { // Response FIFO
            if (resp_fifo_.empty()) return 0;
            u8 v = resp_fifo_.front();
            resp_fifo_.pop_front();
            return v;
        }
        case 2: { // Data FIFO
            if (data_pos_ >= data_buf_.size()) return 0;
            return data_buf_[data_pos_++];
        }
        case 3: {
            if (index_ == 0 || index_ == 2) return static_cast<u8>(0xE0u | irq_enable_);
            return static_cast<u8>(0xE0u | irq_flag_);
        }
    }
    return 0;
}

u32 Cdrom::read_data_word() {
    u8 b[4] = {};
    for (int i = 0; i < 4; ++i) {
        if (data_pos_ < data_buf_.size()) {
            b[i] = data_buf_[data_pos_++];
        }
    }
    return read_le32(b);
}

void Cdrom::write_reg(u32 offset, u8 val) {
    switch (offset & 3u) {
        case 0:
            index_ = val & 3u;
            break;
        case 1:
            if (index_ == 0) {
                handle_command(val);
            } else if (index_ == 3) {
                atv_pending_[2] = val; // Right-CD -> Right-SPU volume
            }
            break;
        case 2:
            if (index_ == 0) {
                if (param_fifo_.size() < 16) param_fifo_.push_back(val);
            } else if (index_ == 1) {
                irq_enable_ = val & 0x1Fu;
            } else if (index_ == 2) {
                atv_pending_[0] = val; // Left-CD -> Left-SPU volume
            } else if (index_ == 3) {
                atv_pending_[3] = val; // Right-CD -> Left-SPU volume
            }
            break;
        case 3:
            if (index_ == 0) {
                // Request register: bit 7 = BFRD (enable reading buffered sector data)
                if ((val & 0x80u) != 0) {
                    if (!bfrd_) {
                        bfrd_ = true;
                        data_pos_ = 0;
                    }
                } else {
                    bfrd_ = false;
                }
            } else if (index_ == 1) {
                irq_flag_ &= static_cast<u8>(~(val & 0x1Fu));
                if (val & 0x40u) {
                    param_fifo_.clear();
                }
            } else if (index_ == 2) {
                atv_pending_[1] = val; // Left-CD -> Right-SPU volume
            } else if (index_ == 3) {
                adp_mute_ = (val & 0x01u) != 0;
                if (val & 0x20u) {
                    atv_ = atv_pending_;
                }
            }
            break;
    }
}

void Cdrom::handle_command(u8 cmd) {
    ++cmd_count_;
    if (log_) {
        std::printf("[CDROM] Cmd 0x%02X (params=%zu:", cmd, param_fifo_.size());
        for (u8 p : param_fifo_) std::printf(" %02X", p);
        std::printf(")\n");
        std::fflush(stdout);
    }

    auto pop_param = [&]() -> u8 {
        if (param_fifo_.empty()) return 0;
        u8 v = param_fifo_.front();
        param_fifo_.pop_front();
        return v;
    };

    switch (cmd) {
        case 0x01: // Getstat
            queue_event(3, {make_stat()});
            break;
        case 0x02: { // Setloc (MM, SS, FF in BCD)
            const u8 mm = from_bcd(pop_param());
            const u8 ss = from_bcd(pop_param());
            const u8 ff = from_bcd(pop_param());
            const u32 abs_sec = (static_cast<u32>(mm) * 60u + ss) * 75u + ff;
            target_lba_ = (abs_sec >= 150u) ? (abs_sec - 150u) : 0u;
            queue_event(3, {make_stat()});
            break;
        }
        case 0x06: // ReadN
        case 0x1B: // ReadS
            cur_lba_ = target_lba_;
            reading_ = true;
            seeking_ = false;
            reset_xa_state();
            read_delay_ = (mode_ & 0x80u) ? 225792 : 451584;
            queue_event(3, {make_stat()});
            break;
        case 0x07: // MotorOn
            motor_on_ = true;
            queue_event(3, {make_stat()});
            queue_event(2, {make_stat()}, 1);
            break;
        case 0x08: // Stop
            reading_ = false;
            seeking_ = false;
            motor_on_ = false;
            reset_xa_state();
            queue_event(3, {make_stat()});
            queue_event(2, {make_stat()}, 1);
            break;
        case 0x09: // Pause
            reading_ = false;
            seeking_ = false;
            reset_xa_state();
            queue_event(3, {make_stat()});
            queue_event(2, {make_stat()}, 1);
            break;
        case 0x0A: // Init
            reading_ = false;
            seeking_ = false;
            motor_on_ = true;
            mode_ = 0;
            muted_ = false;
            reset_xa_state();
            queue_event(3, {make_stat()});
            queue_event(2, {make_stat()}, 1);
            break;
        case 0x0B: // Mute
            muted_ = true;
            queue_event(3, {make_stat()});
            break;
        case 0x0C: // Demute
            muted_ = false;
            queue_event(3, {make_stat()});
            break;
        case 0x0D: { // Setfilter (file, channel)
            const u8 nf = pop_param();
            const u8 nc = pop_param();
            if (nf != filter_file_ || nc != filter_channel_) {
                filter_file_ = nf;
                filter_channel_ = nc;
                reset_xa_state();
            }
            queue_event(3, {make_stat()});
            break;
        }
        case 0x0E: // Setmode
            mode_ = pop_param();
            queue_event(3, {make_stat()});
            break;
        case 0x10: { // GetlocL (last read sector header + subheader)
            if (last_hdr_[3] != 0) {
                queue_event(3, {last_hdr_[0], last_hdr_[1], last_hdr_[2], last_hdr_[3],
                                last_hdr_[4], last_hdr_[5], last_hdr_[6], last_hdr_[7]});
            } else {
                const u32 abs_sec = cur_lba_ + 150u;
                const u8 mm = to_bcd(static_cast<u8>(abs_sec / (60u * 75u)));
                const u8 ss = to_bcd(static_cast<u8>((abs_sec / 75u) % 60u));
                const u8 ff = to_bcd(static_cast<u8>(abs_sec % 75u));
                queue_event(3, {mm, ss, ff, 2, 0, 0, 0, 0});
            }
            break;
        }
        case 0x11: { // GetlocP
            const u32 abs_sec = cur_lba_ + 150u;
            const u8 mm = to_bcd(static_cast<u8>(abs_sec / (60u * 75u)));
            const u8 ss = to_bcd(static_cast<u8>((abs_sec / 75u) % 60u));
            const u8 ff = to_bcd(static_cast<u8>(abs_sec % 75u));
            queue_event(3, {1, 1, mm, ss, ff, mm, ss, ff});
            break;
        }
        case 0x13: // GetTN
            queue_event(3, {make_stat(), 0x01, 0x01});
            break;
        case 0x14: { // GetTD
            const u8 track = from_bcd(pop_param());
            if (track == 0) {
                const u32 total_sec = (disc_ && disc_->volume_sectors() ? disc_->volume_sectors() : 282656u) + 150u;
                const u8 mm = to_bcd(static_cast<u8>(total_sec / (60u * 75u)));
                const u8 ss = to_bcd(static_cast<u8>((total_sec / 75u) % 60u));
                queue_event(3, {make_stat(), mm, ss});
            } else {
                queue_event(3, {make_stat(), 0x00, 0x02});
            }
            break;
        }
        case 0x15: // SeekL
        case 0x16: // SeekP
            cur_lba_ = target_lba_;
            reading_ = false;
            reset_xa_state();
            queue_event(3, {make_stat()});
            queue_event(2, {make_stat()}, 1);
            break;
        case 0x19: { // Test
            const u8 sub = pop_param();
            if (sub == 0x20) { // CDROM BIOS date/version (NTSC-U)
                queue_event(3, {0x95, 0x05, 0x16, 0xC1});
            } else if (sub == 0x05) { // Read SCEx counters (unmodded PS1: 0, 0)
                queue_event(3, {0x00, 0x00});
            } else {
                queue_event(3, {make_stat()});
            }
            break;
        }
        case 0x1A: // GetID (authentic SCEA NTSC-U)
            queue_event(3, {make_stat()});
            queue_event(2, {0x02, 0x00, 0x20, 0x00, 'S', 'C', 'E', 'A'}, 1);
            break;
        case 0x1E: // ReadTOC
            reading_ = false;
            seeking_ = false;
            queue_event(3, {make_stat()});
            queue_event(2, {make_stat()}, 1);
            break;
        case 0x50:
        case 0x51:
        case 0x52:
        case 0x53:
        case 0x54:
        case 0x55:
        case 0x56: // Secret unlock commands (rejected with INT5 on retail PS1)
            queue_event(5, {static_cast<u8>(make_stat() | 0x01u), 0x40u});
            break;
        default:
            queue_event(3, {make_stat()});
            break;
    }

    param_fifo_.clear();
}

} // namespace spyro3::runtime

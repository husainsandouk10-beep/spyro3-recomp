#pragma once

#include "common/psx_disc.hpp"
#include "common/types.hpp"
#include <array>
#include <deque>
#include <vector>

namespace spyro3::runtime {

class Spu;

// PlayStation 1 CD-ROM controller (0x1F801800..0x1F801803) backed by PsxDisc,
// including XA-ADPCM audio streaming (music & character voices) into the SPU.
class Cdrom {
public:
    Cdrom();
    void reset();
    void attach_disc(const PsxDisc* disc) { disc_ = disc; }
    void attach_spu(Spu* spu) { spu_ = spu; }

    u8 read_reg(u32 offset);
    void write_reg(u32 offset, u8 val);

    // Reads next 32-bit word from the active CD-ROM sector data buffer (used by DMA3).
    u32 read_data_word();

    // Advances pending async CD-ROM events (INT2 completion / INT1 sector reads).
    // Returns true if a CD-ROM IRQ (I_STAT bit 2) should be raised.
    bool tick(u32 cycles = 1024);

    u64 commands_processed() const { return cmd_count_; }
    u64 sectors_read() const { return sectors_read_; }
    u64 xa_sectors_decoded() const { return xa_sectors_decoded_; }
    void set_log(bool enabled) { log_ = enabled; }

    // Exposed helper for unit testing XA-ADPCM sector decoding.
    void decode_xa_sector(const u8 raw[PsxDisc::kRawSectorSize]);

private:
    struct PendingEvent {
        u8 irq_type = 0; // 1=INT1 (DataReady), 2=INT2 (Complete), 3=INT3 (Ack)
        std::vector<u8> response;
        u32 delay_ticks = 0;
    };

    void handle_command(u8 cmd);
    void queue_event(u8 irq_type, std::vector<u8> response, u32 delay_ticks = 0);
    void load_next_sector();
    void reset_xa_state();
    void emit_xa_sample(s16 left, s16 right, u32 in_rate);
    u8 make_stat() const;

    const PsxDisc* disc_ = nullptr;
    Spu* spu_ = nullptr;
    u8 index_ = 0;
    u8 irq_enable_ = 0;
    u8 irq_flag_ = 0;
    u8 mode_ = 0;

    // XA-ADPCM filter & mute state
    u8 filter_file_ = 0;
    u8 filter_channel_ = 0;
    bool muted_ = false;
    bool adp_mute_ = false;
    std::array<u8, 4> atv_{0x80, 0x00, 0x80, 0x00};         // Active volume matrix (L->L, L->R, R->R, R->L)
    std::array<u8, 4> atv_pending_{0x80, 0x00, 0x80, 0x00}; // Pending writes applied on index 3 reg 3 bit 5

    // XA-ADPCM decoder & 37.8k/18.9k -> 44.1k 16-tap polyphase Sinc FIR resampler state
    static constexpr int kXaFirTaps = 16;
    s32 xa_old_l_ = 0, xa_older_l_ = 0;
    s32 xa_old_r_ = 0, xa_older_r_ = 0;
    std::array<s16, kXaFirTaps> xa_ring_l_{};
    std::array<s16, kXaFirTaps> xa_ring_r_{};
    int xa_ring_pos_ = 0;
    u32 xa_resamp_accum_ = 0;
    std::array<u8, 8> last_hdr_{};

    std::deque<u8> param_fifo_;
    std::deque<u8> resp_fifo_;
    std::deque<PendingEvent> event_queue_;

    std::vector<u8> data_buf_;
    std::size_t data_pos_ = 0;
    bool bfrd_ = false;

    u32 target_lba_ = 0;
    u32 cur_lba_ = 0;
    s32 read_delay_ = 0;
    bool reading_ = false;
    bool seeking_ = false;
    bool motor_on_ = true;

    u64 cmd_count_ = 0;
    u64 sectors_read_ = 0;
    u64 xa_sectors_decoded_ = 0;
    bool log_ = false;
};

} // namespace spyro3::runtime

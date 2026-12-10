#pragma once

#include "common/types.hpp"
#include <array>
#include <cstddef>
#include <vector>

namespace spyro3::runtime {

// PlayStation 1 Sound Processing Unit (SPU): 512 KB RAM, 24 ADPCM voices, ADSR envelopes,
// noise generator, DMA4 RAM transfers, and 44.1 kHz stereo CD-Audio mixer.
class Spu {
public:
    static constexpr u32 kRamSize = 512u * 1024u;
    static constexpr int kNumVoices = 24;
    static constexpr u32 kSampleRate = 44100u;

    Spu();
    void reset();

    u16 read16(u32 phys_addr);
    void write16(u32 phys_addr, u16 val);
    u32 read32(u32 phys_addr);
    void write32(u32 phys_addr, u32 val);

    // DMA4 (SPU DMA) 32-bit word interface.
    void dma_write_word(u32 word);
    u32 dma_read_word();

    // Receives resampled 44.1 kHz stereo PCM frames from the CD-ROM XA-ADPCM decoder.
    void push_cd_audio(s16 left, s16 right);

    // Generates `frame_count` interleaved 16-bit stereo samples (L, R, ...) at 44,100 Hz.
    void generate_samples(s16* out_stereo, std::size_t frame_count);

    u8* ram() { return ram_.data(); }
    const u8* ram() const { return ram_.data(); }

    u64 dma_bytes_written() const { return dma_bytes_written_; }
    u64 key_on_count() const { return key_on_count_; }
    u64 cd_frames_pushed() const { return cd_frames_pushed_; }
    u64 cd_underruns() const { return cd_underruns_; }
    u64 reverb_samples() const { return reverb_samples_; }
    u64 non_zero_samples() const { return non_zero_samples_; }

    void set_log(bool enabled) { log_ = enabled; }

private:
    enum class AdsrPhase : u8 { Off, Attack, Decay, Sustain, Release };

    struct Voice {
        u16 vol_l_reg = 0;
        u16 vol_r_reg = 0;
        s16 cur_vol_l = 0;
        s16 cur_vol_r = 0;
        u16 pitch = 0;
        u16 start_addr = 0;
        u16 adsr_lo = 0;
        u16 adsr_hi = 0;
        u16 repeat_addr = 0;
        bool repeat_addr_written = false;

        // Live playback state
        bool active = false;
        u32 cur_addr = 0;       // Byte address in 512 KB SPU RAM
        u32 pitch_counter = 0;  // 4.12 fixed point sample index within decoded 28-sample block
        s16 old = 0;
        s16 older = 0;
        // 31 samples: [0..2] = previous block's last 3 samples, [3..30] = current 28-sample block
        // (enables seamless PS1 4-point Gaussian interpolation across block boundaries!).
        std::array<s16, 31> pcm_window{};
        bool block_decoded = false;
        u8 block_flags = 0;

        // ADSR envelope state
        AdsrPhase adsr_phase = AdsrPhase::Off;
        s32 adsr_level = 0; // 0..0x7FFF
        s32 adsr_counter = 0;
    };

    void key_on_voice(int v);
    void key_off_voice(int v);
    void decode_adpcm_block(Voice& vc);
    void step_adsr(Voice& vc);
    void step_reverb(s32 in_l, s32 in_r);
    s16 rev_read(u32 rel_addr_8) const;
    void rev_write(u32 rel_addr_8, s16 val);
    static s16 decode_vol_reg(u16 reg);

    std::vector<u8> ram_;
    std::array<Voice, kNumVoices> voices_{};
    std::array<u16, 32> reverb_regs_{};

    u16 main_vol_l_reg_ = 0;
    u16 main_vol_r_reg_ = 0;
    s16 main_vol_l_ = 0;
    s16 main_vol_r_ = 0;
    u16 reverb_vol_l_ = 0;
    u16 reverb_vol_r_ = 0;

    u32 kon_reg_ = 0;
    u32 koff_reg_ = 0;
    u32 pmon_ = 0;
    u32 non_ = 0;
    u32 eon_ = 0;
    u32 endx_ = 0;

    u16 mbase_ = 0;
    u16 irq_addr_ = 0;
    u16 transfer_addr_reg_ = 0;
    u32 cur_transfer_addr_ = 0;
    u16 spu_cnt_ = 0;
    u16 spu_dma_cnt_ = 0x0004;

    s16 cd_vol_l_ = 0;
    s16 cd_vol_r_ = 0;
    s16 ext_vol_l_ = 0;
    s16 ext_vol_r_ = 0;

    // Noise generator state
    s16 noise_level_ = 1;
    u32 noise_timer_ = 0;

    // Hardware SPU Reverb state (22.05 kHz processor using [mbase*8 .. 512KB) in SPU RAM)
    u32 reverb_cur_addr_ = 0;
    bool reverb_phase_ = false;
    s16 rev_out_l_ = 0;
    s16 rev_out_r_ = 0;
    s16 rev_prev_l_ = 0;
    s16 rev_prev_r_ = 0;
    u64 reverb_samples_ = 0;

    // CD Audio ring buffer (interleaved L, R at 44.1 kHz)
    static constexpr std::size_t kCdRingFrames = 32768;
    // Pre-buffer ~1.3 XA sectors (~68 ms) before starting playback so 8-channel interleaved XA bursts
    // (2352 frames every 3.2 VBlanks) never starve the synchronous 735-frame/VBlank audio drain.
    static constexpr std::size_t kCdPrebufferFrames = 3000;
    std::vector<s16> cd_ring_;
    std::size_t cd_read_pos_ = 0;
    std::size_t cd_write_pos_ = 0;
    std::size_t cd_count_ = 0;
    bool cd_primed_ = false;
    u32 cd_unprimed_idle_calls_ = 0;
    u64 cd_frames_pushed_last_gen_ = 0;
    s32 cd_last_l_ = 0;
    s32 cd_last_r_ = 0;

    // Diagnostics
    u64 dma_bytes_written_ = 0;
    u64 key_on_count_ = 0;
    u64 cd_frames_pushed_ = 0;
    u64 cd_underruns_ = 0;
    u64 non_zero_samples_ = 0;
    bool log_ = false;
};

} // namespace spyro3::runtime

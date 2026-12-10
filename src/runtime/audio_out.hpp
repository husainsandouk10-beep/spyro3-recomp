#pragma once

#include "common/types.hpp"
#include <array>
#include <cstddef>
#include <vector>

namespace spyro3::runtime {

// Native Windows 44.1 kHz 16-bit stereo audio output backed by WinMM waveOut (zero external deps).
class AudioOut {
public:
    static constexpr u32 kSampleRate = 44100;
    static constexpr u32 kChannels = 2;
    static constexpr std::size_t kNumBuffers = 12;

    AudioOut();
    ~AudioOut();

    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    bool init();
    void shutdown();

    // Submits interleaved 16-bit stereo samples (L, R, L, R, ...). Non-blocking.
    void submit(const s16* stereo_samples, std::size_t frame_count);

    bool is_open() const { return open_; }

private:
    void* wave_out_ = nullptr; // HWAVEOUT
    bool open_ = false;
    std::array<void*, kNumBuffers> headers_{}; // WAVEHDR*
    std::array<std::vector<s16>, kNumBuffers> buffers_{};
    std::array<bool, kNumBuffers> in_use_{};
    std::size_t next_buf_ = 0;
};

} // namespace spyro3::runtime

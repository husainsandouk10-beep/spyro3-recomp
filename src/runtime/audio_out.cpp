#include "runtime/audio_out.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

#include <cstring>

namespace spyro3::runtime {

AudioOut::AudioOut() = default;

AudioOut::~AudioOut() {
    shutdown();
}

#ifdef _WIN32

bool AudioOut::init() {
    if (open_) return true;

    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = static_cast<WORD>(kChannels);
    wf.nSamplesPerSec = kSampleRate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = static_cast<WORD>(wf.nChannels * (wf.wBitsPerSample / 8));
    wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
    wf.cbSize = 0;

    HWAVEOUT hwo = nullptr;
    if (waveOutOpen(&hwo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR || !hwo) {
        return false;
    }

    wave_out_ = hwo;
    open_ = true;
    next_buf_ = 0;
    for (std::size_t i = 0; i < kNumBuffers; ++i) {
        auto* hdr = new WAVEHDR{};
        headers_[i] = hdr;
        in_use_[i] = false;
    }

    // Pre-queue 3 silent VBlank buffers (~50 ms cushion) so Windows thread scheduling jitter
    // never starves waveOut or causes crackles.
    std::vector<s16> silence(735 * kChannels, 0);
    submit(silence.data(), 735);
    submit(silence.data(), 735);
    submit(silence.data(), 735);
    return true;
}

void AudioOut::shutdown() {
    if (!open_) return;
    HWAVEOUT hwo = reinterpret_cast<HWAVEOUT>(wave_out_);
    if (hwo) {
        waveOutReset(hwo);
        for (std::size_t i = 0; i < kNumBuffers; ++i) {
            auto* hdr = reinterpret_cast<WAVEHDR*>(headers_[i]);
            if (hdr) {
                if (hdr->dwFlags & WHDR_PREPARED) {
                    waveOutUnprepareHeader(hwo, hdr, sizeof(WAVEHDR));
                }
                delete hdr;
                headers_[i] = nullptr;
            }
            buffers_[i].clear();
            in_use_[i] = false;
        }
        waveOutClose(hwo);
    }
    wave_out_ = nullptr;
    open_ = false;
}

void AudioOut::submit(const s16* stereo_samples, std::size_t frame_count) {
    if (!open_ || !wave_out_ || !stereo_samples || frame_count == 0) return;

    HWAVEOUT hwo = reinterpret_cast<HWAVEOUT>(wave_out_);

    // Reclaim completed buffers and count how many are still actively queued in waveOut.
    std::size_t active_count = 0;
    for (std::size_t i = 0; i < kNumBuffers; ++i) {
        if (!in_use_[i]) continue;
        auto* hdr = reinterpret_cast<WAVEHDR*>(headers_[i]);
        if ((hdr->dwFlags & WHDR_DONE) != 0) {
            if (hdr->dwFlags & WHDR_PREPARED) {
                waveOutUnprepareHeader(hwo, hdr, sizeof(WAVEHDR));
            }
            in_use_[i] = false;
        } else {
            ++active_count;
        }
    }

    auto queue_one = [&](const s16* pcm, std::size_t frames) {
        std::size_t slot = kNumBuffers;
        for (std::size_t attempt = 0; attempt < kNumBuffers; ++attempt) {
            const std::size_t idx = (next_buf_ + attempt) % kNumBuffers;
            if (!in_use_[idx]) {
                slot = idx;
                break;
            }
        }
        if (slot == kNumBuffers) return;

        const std::size_t sample_count = frames * kChannels;
        buffers_[slot].resize(sample_count);
        if (pcm) {
            std::memcpy(buffers_[slot].data(), pcm, sample_count * sizeof(s16));
        } else {
            std::memset(buffers_[slot].data(), 0, sample_count * sizeof(s16));
        }

        auto* hdr = reinterpret_cast<WAVEHDR*>(headers_[slot]);
        std::memset(hdr, 0, sizeof(WAVEHDR));
        hdr->lpData = reinterpret_cast<LPSTR>(buffers_[slot].data());
        hdr->dwBufferLength = static_cast<DWORD>(sample_count * sizeof(s16));

        if (waveOutPrepareHeader(hwo, hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
            if (waveOutWrite(hwo, hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
                in_use_[slot] = true;
                next_buf_ = (slot + 1) % kNumBuffers;
            } else {
                waveOutUnprepareHeader(hwo, hdr, sizeof(WAVEHDR));
            }
        }
    };

    // If waveOut ran dry (e.g. after dragging the window or a CPU spike in Classic SW mode),
    // immediately restore a 3-buffer (~50 ms) cushion so uneven draw/idle VBlanks never cause
    // 30 Hz shaky/stuttering audio!
    if (active_count == 0) {
        queue_one(nullptr, frame_count);
        queue_one(nullptr, frame_count);
    }

    queue_one(stereo_samples, frame_count);
}

#else
bool AudioOut::init() { return false; }
void AudioOut::shutdown() {}
void AudioOut::submit(const s16*, std::size_t) {}
#endif

} // namespace spyro3::runtime

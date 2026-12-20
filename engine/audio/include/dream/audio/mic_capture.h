// Microphone capture bridge through SDL3 (dreamcomp addition).
//
// Opens a host recording device with SDL_OpenAudioDeviceStream and lets SDL3 resample natively to
// the Dreamcast Sound Input Peripheral's requested rate (11025 or 8000 Hz mono S16). Applies
// linear software gain (0..200 %), mute/push-to-talk gating, and publishes smoothed RMS/peak
// levels (0..1) for the settings UI and corner HUD indicator.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct SDL_AudioStream;

namespace dream::audio {

// Returns friendly names of currently available recording devices.
std::vector<std::string> enumerate_recording_devices();

class MicCapture {
public:
    MicCapture() = default;
    ~MicCapture();
    MicCapture(const MicCapture&) = delete;
    MicCapture& operator=(const MicCapture&) = delete;

    // Opens the named recording device (empty = system default) at `rate_hz` mono S16.
    // Returns false with error() set if no recording device exists or SDL3 fails.
    bool open(const std::string& device_name = {}, unsigned rate_hz = 11025);
    void close();
    bool is_open() const noexcept { return stream_ != nullptr; }

    unsigned rate_hz() const noexcept { return rate_hz_; }
    const std::string& device_name() const noexcept { return device_name_; }
    const std::string& error() const noexcept { return error_; }

    // Drains up to `max_samples` mono S16 samples from the SDL3 stream into `out`.
    // When `gate_open` is false (muted or PTT released), still drains the OS stream so stale audio
    // never piles up, clears the live meter, and fills `out` with silence when requested.
    std::size_t drain(std::vector<std::int16_t>& out, std::size_t max_samples, bool gate_open,
                      float gain_scale);

    // Live audio levels (0..1) updated during drain(). Thread-safe.
    float rms_level() const noexcept { return rms_.load(std::memory_order_relaxed); }
    float peak_level() const noexcept { return peak_.load(std::memory_order_relaxed); }

    std::uint64_t samples_captured = 0;

private:
    SDL_AudioStream* stream_ = nullptr;
    unsigned rate_hz_ = 11025;
    std::string device_name_;
    std::string error_;
    std::atomic<float> rms_{0.0f};
    std::atomic<float> peak_{0.0f};
    std::vector<std::int16_t> scratch_;
};

}  // namespace dream::audio

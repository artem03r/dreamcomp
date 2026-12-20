// See mic_capture.h.
#include "dream/audio/mic_capture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dream::audio {

std::vector<std::string> enumerate_recording_devices() {
    std::vector<std::string> out;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return out;
    int count = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count)) {
        for (int i = 0; i < count; ++i) {
            const char* name = SDL_GetAudioDeviceName(ids[i]);
            if (name && *name)
                out.emplace_back(name);
        }
        SDL_free(ids);
    }
    return out;
}

MicCapture::~MicCapture() {
    close();
}

bool MicCapture::open(const std::string& device_name, unsigned rate_hz) {
    close();
    if (rate_hz == 0)
        rate_hz = 11025;
    rate_hz_ = rate_hz;
    device_name_ = device_name;
    error_.clear();

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        error_ = std::string("SDL_InitSubSystem(audio): ") + SDL_GetError();
        return false;
    }

    SDL_AudioDeviceID dev_id = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    if (!device_name.empty()) {
        int count = 0;
        if (SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count)) {
            for (int i = 0; i < count; ++i) {
                const char* n = SDL_GetAudioDeviceName(ids[i]);
                if (n && device_name == n) {
                    dev_id = ids[i];
                    break;
                }
            }
            SDL_free(ids);
        }
    }

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 1;
    spec.freq = static_cast<int>(rate_hz);
    stream_ = SDL_OpenAudioDeviceStream(dev_id, &spec, nullptr, nullptr);
    if (!stream_) {
        error_ = std::string("SDL_OpenAudioDeviceStream(recording): ") + SDL_GetError();
        return false;
    }
    if (!SDL_ResumeAudioStreamDevice(stream_)) {
        error_ = std::string("SDL_ResumeAudioStreamDevice(recording): ") + SDL_GetError();
        close();
        return false;
    }
    return true;
}

void MicCapture::close() {
    if (stream_) {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
    rms_.store(0.0f, std::memory_order_relaxed);
    peak_.store(0.0f, std::memory_order_relaxed);
    scratch_.clear();
}

std::size_t MicCapture::drain(std::vector<std::int16_t>& out, std::size_t max_samples,
                              bool gate_open, float gain_scale) {
    out.clear();
    if (!stream_ || max_samples == 0)
        return 0;

    const int avail_bytes = SDL_GetAudioStreamAvailable(stream_);
    if (avail_bytes <= 0) {
        // Decay meter smoothly when no new chunk arrived.
        const float prev = rms_.load(std::memory_order_relaxed);
        rms_.store(prev * 0.85f, std::memory_order_relaxed);
        peak_.store(peak_.load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
        return 0;
    }

    const std::size_t avail_samples = static_cast<std::size_t>(avail_bytes) / sizeof(std::int16_t);
    const std::size_t want = std::min(avail_samples, max_samples);
    scratch_.resize(want);
    const int got_bytes =
        SDL_GetAudioStreamData(stream_, scratch_.data(), static_cast<int>(want * sizeof(std::int16_t)));
    if (got_bytes <= 0)
        return 0;

    const std::size_t got = static_cast<std::size_t>(got_bytes) / sizeof(std::int16_t);
    if (!gate_open) {
        rms_.store(0.0f, std::memory_order_relaxed);
        peak_.store(0.0f, std::memory_order_relaxed);
        out.assign(got, 0);
        return got;
    }

    out.resize(got);
    double sum_sq = 0.0;
    float max_abs = 0.0f;
    const float g = std::clamp(gain_scale, 0.0f, 4.0f);
    for (std::size_t i = 0; i < got; ++i) {
        const float scaled = static_cast<float>(scratch_[i]) * g;
        const float clamped = std::clamp(scaled, -32768.0f, 32767.0f);
        out[i] = static_cast<std::int16_t>(std::lround(clamped));
        const float norm = std::fabs(clamped) / 32768.0f;
        sum_sq += static_cast<double>(norm) * static_cast<double>(norm);
        if (norm > max_abs)
            max_abs = norm;
    }

    const float rms = got ? static_cast<float>(std::sqrt(sum_sq / static_cast<double>(got))) : 0.0f;
    // Slight smoothing so UI meter stays readable while responsive to speech peaks.
    const float prev_rms = rms_.load(std::memory_order_relaxed);
    rms_.store(std::max(rms, prev_rms * 0.72f), std::memory_order_relaxed);
    peak_.store(max_abs, std::memory_order_relaxed);
    samples_captured += got;
    return got;
}

}  // namespace dream::audio

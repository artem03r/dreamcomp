// Dreamcast real-time clock (in the AICA block at 0x00710000): a 32-bit count of seconds since
// 1950-01-01 00:00 read as two 16-bit halves, writable after the enable register is set, as in
// Flycast's aica_if.cpp (GPL-2.0, ADR 1). The owner of the device advances it once per guest second
// with tick() so titles see time pass on the virtual clock (deterministic across runs).
#pragma once

#include <atomic>
#include <cstdint>
#include <ctime>

#include "dream/runtime/mem/dc_memory.h"

namespace dream::aica {

class Rtc final : public mem::MmioHandler {
public:
    static constexpr std::uint32_t kBase = 0x00710000u, kEnd = 0x00710100u;
    static constexpr std::uint32_t kSecondsHi = 0x0, kSecondsLo = 0x4, kEnable = 0x8;
    // Seconds between the Dreamcast epoch (1950-01-01) and the Unix epoch (1970-01-01).
    static constexpr std::uint32_t kUnixEpochOffset = (20u * 365u + 5u) * 24u * 60u * 60u;

    // Host local wall-clock time as Dreamcast epoch seconds (real Dreamcast hardware has no
    // timezone register, matching Flycast's GetRTC_now()).
    static std::int64_t host_local_seconds() noexcept {
        const std::time_t now = std::time(nullptr);
        std::tm lt{};
#ifdef _WIN32
        localtime_s(&lt, &now);
        lt.tm_isdst = 0;
        const std::int64_t local_unix = static_cast<std::int64_t>(_mkgmtime(&lt));
#else
        localtime_r(&now, &lt);
        lt.tm_isdst = 0;
        const std::int64_t local_unix = static_cast<std::int64_t>(timegm(&lt));
#endif
        return local_unix + static_cast<std::int64_t>(kUnixEpochOffset);
    }

    explicit Rtc(std::uint32_t seconds) noexcept : seconds_(seconds) {}

    std::uint32_t seconds() const noexcept { return seconds_.load(std::memory_order_relaxed); }
    void set_seconds(std::uint32_t s) noexcept { seconds_.store(s, std::memory_order_relaxed); }
    void tick() noexcept { seconds_.fetch_add(1u, std::memory_order_relaxed); }

    std::uint32_t read(std::uint32_t addr, unsigned) override {
        const std::uint32_t s = seconds();
        switch (addr & 0xFFu) {
            case kSecondsHi:
                return (s >> 16) & 0xFFFFu;
            case kSecondsLo:
                return s & 0xFFFFu;
            case kEnable:
                return enable_;
            default:
                return 0;
        }
    }
    void write(std::uint32_t addr, std::uint32_t v, unsigned) override {
        switch (addr & 0xFFu) {
            case kSecondsHi:
                if (enable_) {
                    set_seconds((seconds() & 0xFFFFu) | ((v & 0xFFFFu) << 16));
                    enable_ = 0;  // the high half is the last write of a set; it re-locks
                }
                break;
            case kSecondsLo:
                if (enable_)
                    set_seconds((seconds() & 0xFFFF0000u) | (v & 0xFFFFu));
                break;
            case kEnable:
                enable_ = v & 1u;
                break;
            default:
                break;
        }
    }

private:
    std::atomic<std::uint32_t> seconds_;
    std::uint32_t enable_ = 0;
};

}  // namespace dream::aica

#include "doctest.h"

#include <cstdint>
#include <cstring>
#include <ctime>
#include <vector>

#include "dream/runtime/aica/rtc.h"
#include "dream/runtime/maple/maple.h"

namespace {
inline std::uint32_t bswap32(std::uint32_t v) noexcept {
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}
}  // namespace

TEST_CASE("maple microphone: discovery, reset, and function code") {
    dream::maple::Microphone mic;
    CHECK(mic.functions() == dream::maple::kMicrophone);
    CHECK(mic.functions() == 0x10000000u);

    dream::maple::Payload out;
    CHECK(mic.handle(dream::maple::kDeviceRequest, nullptr, 0, out) == dream::maple::kDeviceStatus);
    REQUIRE(out.bytes().size() == 112);
    std::uint32_t func = 0;
    std::memcpy(&func, out.bytes().data(), 4);
    CHECK(func == dream::maple::kMicrophone);

    dream::maple::Payload all_out;
    CHECK(mic.handle(dream::maple::kAllStatusReq, nullptr, 0, all_out) ==
          dream::maple::kDeviceStatusAll);
    CHECK(all_out.bytes().size() > out.bytes().size());
    CHECK((all_out.bytes().size() % 4) == 0);

    dream::maple::Payload rst_out;
    CHECK(mic.handle(dream::maple::kDeviceReset, nullptr, 0, rst_out) ==
          dream::maple::kDeviceReply);
    CHECK(mic.reset_cmds == 1);
}

TEST_CASE("maple microphone: BasicControl and GetSamplingData (mmsel=0 swapped)") {
    dream::maple::Microphone mic;
    mic.set_word_swapped(true);

    bool cb_enabled = false;
    unsigned cb_rate = 0, cb_bits = 0;
    std::uint8_t cb_gain = 0;
    mic.on_config_change = [&](bool en, unsigned r, unsigned b, std::uint8_t g) {
        cb_enabled = en;
        cb_rate = r;
        cb_bits = b;
        cb_gain = g;
    };

    // BasicControl: subcmd 0x02, param 0x80 (start, 11025 Hz, 16-bit signed PCM).
    // After Bus::start_dma() bswap32 on LE {0x02, 0x80, 0x00, 0x00}: args[1] = 0x02800000.
    const std::uint32_t start_args[2] = {dream::maple::kMicrophone, 0x02800000u};
    dream::maple::Payload out;
    CHECK(mic.handle(dream::maple::kMicControl, start_args, 2, out) == dream::maple::kDeviceReply);
    CHECK(mic.sampling_enabled());
    CHECK(mic.sample_rate_hz() == 11025u);
    CHECK(mic.bits_per_sample() == 16u);
    CHECK(cb_enabled);
    CHECK(cb_rate == 11025u);
    CHECK(cb_bits == 16u);

    // Push 4 known LE int16_t samples and poll via GetSamplingData (subcmd 0x01, gain 0x0F).
    const std::int16_t samples[4] = {0x1234, -0x5678, 0x0001, -1};
    mic.push_samples(samples, 4);
    CHECK(mic.buffered_samples() == 4);

    const std::uint32_t poll_args[2] = {dream::maple::kMicrophone, 0x010F0000u};
    dream::maple::Payload poll_out;
    CHECK(mic.handle(dream::maple::kMicControl, poll_args, 2, poll_out) ==
          dream::maple::kDataTransfer);
    CHECK(mic.buffered_samples() == 0);
    CHECK(mic.polls == 1);
    CHECK(mic.samples_sent == 4);
    CHECK(poll_out.bytes().size() == 16);  // 4B func + 4B hdr + 8B (4x int16)

    // Simulate Bus::start_dma() bswap32 into SH-4 RAM and verify syWssip's exact reads!
    std::uint8_t sh4_ram[16]{};
    for (std::size_t i = 0; i < 16; i += 4) {
        std::uint32_t w = 0;
        std::memcpy(&w, poll_out.bytes().data() + i, 4);
        w = bswap32(w);
        std::memcpy(sh4_ram + i, &w, 4);
    }
    // syWssip reads r13[11] as sample count (here r13+4 maps to sh4_ram+0 -> count at sh4_ram[7]).
    CHECK(sh4_ram[7] == 4);
    // syWssip memcpys straight LE int16_t samples from r13+12 (sh4_ram+8).
    std::int16_t got[4]{};
    std::memcpy(got, sh4_ram + 8, 8);
    CHECK(got[0] == samples[0]);
    CHECK(got[1] == samples[1]);
    CHECK(got[2] == samples[2]);
    CHECK(got[3] == samples[3]);

    // ExControl / SetGain (0x03, gain 0x1A).
    const std::uint32_t gain_args[2] = {dream::maple::kMicrophone, 0x031A0000u};
    dream::maple::Payload gain_out;
    CHECK(mic.handle(dream::maple::kMicControl, gain_args, 2, gain_out) ==
          dream::maple::kDeviceReply);
    CHECK(mic.gain_reg() == 0x1Au);
    CHECK(cb_gain == 0x1Au);

    // Flush / Abort (0xFC).
    mic.push_samples(samples, 4);
    const std::uint32_t flush_args[2] = {dream::maple::kMicrophone, 0xFC000000u};
    dream::maple::Payload flush_out;
    CHECK(mic.handle(dream::maple::kMicControl, flush_args, 2, flush_out) ==
          dream::maple::kDeviceReply);
    CHECK(!mic.sampling_enabled());
    CHECK(mic.buffered_samples() == 0);
}

TEST_CASE("maple microphone: 8 kHz 8-bit mode and ring buffer overflow drop-oldest") {
    dream::maple::Microphone mic;
    mic.set_word_swapped(true);
    // param 0x85: start (0x80) | 8 kHz (0x04) | 8-bit (0x01)
    const std::uint32_t start_args[2] = {dream::maple::kMicrophone, 0x02850000u};
    dream::maple::Payload out;
    CHECK(mic.handle(dream::maple::kMicControl, start_args, 2, out) == dream::maple::kDeviceReply);
    CHECK(mic.sample_rate_hz() == 8000u);
    CHECK(mic.bits_per_sample() == 8u);

    std::vector<std::int16_t> big(dream::maple::Microphone::kRingCapacity + 100, 1234);
    big.back() = 7777;
    mic.push_samples(big.data(), big.size());
    CHECK(mic.buffered_samples() == dream::maple::Microphone::kRingCapacity);

    // Wrong function returns kUnknownFunction.
    const std::uint32_t bad_args[2] = {dream::maple::kInput, 0x010F0000u};
    dream::maple::Payload bad_out;
    CHECK(mic.handle(dream::maple::kMicControl, bad_args, 2, bad_out) ==
          dream::maple::kUnknownFunction);
}

TEST_CASE("aica rtc: set_seconds updates live clock") {
    dream::aica::Rtc rtc(1000u);
    CHECK(rtc.seconds() == 1000u);
    rtc.set_seconds(1000u + 86400u);
    CHECK(rtc.seconds() == 87400u);
    rtc.tick();
    CHECK(rtc.seconds() == 87401u);
}

TEST_CASE("aica rtc: host_local_seconds encodes local wall-clock calendar") {
    const std::time_t now = std::time(nullptr);
    const std::int64_t dc_local = dream::aica::Rtc::host_local_seconds();
    const std::time_t unix_local =
        static_cast<std::time_t>(dc_local - static_cast<std::int64_t>(dream::aica::Rtc::kUnixEpochOffset));
    std::tm lt{};
    std::tm gt{};
#ifdef _WIN32
    localtime_s(&lt, &now);
    gmtime_s(&gt, &unix_local);
#else
    localtime_r(&now, &lt);
    gmtime_r(&unix_local, &gt);
#endif
    // Compare calendar fields (allow 1 s roll between the two calls).
    lt.tm_isdst = 0;
#ifdef _WIN32
    const std::int64_t expected_local_unix = static_cast<std::int64_t>(_mkgmtime(&lt));
#else
    const std::int64_t expected_local_unix = static_cast<std::int64_t>(timegm(&lt));
#endif
    const std::int64_t diff = static_cast<std::int64_t>(unix_local) - expected_local_unix;
    CHECK(diff >= -1);
    CHECK(diff <= 2);
    CHECK(gt.tm_year == lt.tm_year);
    CHECK(gt.tm_mon == lt.tm_mon);
    CHECK(gt.tm_mday == lt.tm_mday);
}

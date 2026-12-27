// Unit checks for dreamcomp RetroAchievements hashing, Dreamcast RAM mapping bounds, disabled
// fast path, and credential hygiene. No network traffic required.
// Build: target dreamcomp_ra_tests.  Run: dreamcomp_ra_tests <scratch dir> [disc_path expected_md5]
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "dream/runtime/memory.h"
#include "dreamcomp/retroachievements.h"
#include "dreamcomp/settings.h"

static int g_fail = 0;
#define CHECK(x)                                                               \
    do {                                                                       \
        if (!(x)) {                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <scratch dir> [disc_path expected_md5]\n", argv[0]);
        return 2;
    }
    const auto dir = std::filesystem::path(argv[1]) / "ra_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // 1. RAM bounds mapping check (0x00000000..0x00FFFFFF -> 16 MB Dreamcast main RAM).
    {
        dream::BareMemory mem;
        mem.fast_ram = mem.ram();
        mem.ram()[0] = 0x11;
        mem.ram()[1] = 0x22;
        mem.ram()[0x00FFFFFFu] = 0xEE;
        std::uint8_t buf[8]{};

        CHECK(dreamcomp::ra::read_dc_ram_bytes(&mem, 0, buf, 2) == 2);
        CHECK(buf[0] == 0x11 && buf[1] == 0x22);

        // Straddling end of 16 MB RAM clamps cleanly to remaining bytes.
        std::memset(buf, 0, sizeof buf);
        CHECK(dreamcomp::ra::read_dc_ram_bytes(&mem, 0x00FFFFFEu, buf, 4) == 2);
        CHECK(buf[0] == 0x00 && buf[1] == 0xEE);

        // Past end of RAM returns 0.
        CHECK(dreamcomp::ra::read_dc_ram_bytes(&mem, 0x01000000u, buf, 4) == 0);
        CHECK(dreamcomp::ra::read_dc_ram_bytes(&mem, 0x10000000u, buf, 4) == 0);
        CHECK(dreamcomp::ra::read_dc_ram_bytes(nullptr, 0, buf, 4) == 0);

        // Slow-path fallback (fast_ram == nullptr) uses virtual read8 at 0x0C000000 + addr.
        mem.fast_ram = nullptr;
        std::memset(buf, 0, sizeof buf);
        CHECK(dreamcomp::ra::read_dc_ram_bytes(&mem, 0x00FFFFFEu, buf, 4) == 2);
        CHECK(buf[1] == 0xEE);
    }

    // 2. Disabled fast-path & zero-network invariant.
    {
        dreamcomp::ra::configure("spawn-recomp", "0.1.0", dir, {});
        dreamcomp::ra::set_enabled(false);
        dreamcomp::ra::on_idle();
        for (int i = 0; i < 10; ++i)
            dreamcomp::ra::on_vblank();
        const auto snap = dreamcomp::ra::snapshot();
        CHECK(!snap.enabled);
        CHECK(snap.status == dreamcomp::ra::Status::Off);
        CHECK(dreamcomp::ra::achievements().empty());
        CHECK(dreamcomp::ra::pop_toasts().empty());
    }

    // 3. No plaintext password persisted in settings.ini.
    {
        dreamcomp::Settings s;
        s.load(dir / "settings.ini");
        s.set_bool("retroachievements", false);
        CHECK(s.save());
        std::ifstream in(dir / "settings.ini");
        std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(all.find("password") == std::string::npos);
        CHECK(all.find("token") == std::string::npos);
    }

    // 4. Real Dreamcast disc hash check (if disc path & expected MD5 supplied).
    if (argc >= 4) {
        std::string md5, err;
        const bool ok = dreamcomp::ra::compute_dreamcast_hash_file(
            std::filesystem::u8path(argv[2]), md5, &err);
        if (!ok) {
            std::fprintf(stderr, "FAIL disc hash failed: %s\n", err.c_str());
            ++g_fail;
        } else {
            std::printf("disc hash: %s (expected %s)\n", md5.c_str(), argv[3]);
            CHECK(md5 == argv[3]);
        }
    }

    dreamcomp::ra::shutdown();
    if (g_fail)
        std::fprintf(stderr, "%d check(s) failed\n", g_fail);
    else
        std::printf("ra tests: all passed\n");
    return g_fail ? 1 : 0;
}

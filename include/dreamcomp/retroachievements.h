// Shared casual-mode RetroAchievements integration for dreamcomp ports.
// Uses RecompAchievements (elripalda/RecompAchievements) + rcheevos (MIT) when DREAMCOMP_WITH_RA is
// defined. Strictly casual (softcore) only; zero network traffic and zero per-frame overhead when
// disabled. Passwords are never persisted to settings.ini or logged.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dream {
class Memory;
namespace gdrom {
class Disc;
}
}  // namespace dream

namespace dreamcomp::ra {

struct AchievementItem {
    std::string group;
    std::uint32_t id = 0;
    std::string title;
    std::string description;
    std::uint32_t points = 0;
    bool unlocked = false;
    std::string progress;
};

struct Toast {
    std::string kicker;       // e.g. "RetroAchievements · Casual"
    std::string title;
    std::string text;
    std::uint32_t points = 0;
    std::uint32_t duration_ms = 4500;
};

enum class Status {
    Off = 0,
    SignedOut,
    SigningIn,
    SignedIn,
    Loading,
    Active,
    NoGame,
};

struct Snapshot {
    bool available = false;
    bool enabled = false;
    bool held = false;
    Status status = Status::Off;
    std::string user;
    std::string game_title;
    std::string disc_hash;    // 32-char lowercase hex MD5, empty if pending/unavailable
    std::string last_error;
    std::uint32_t unlocked_count = 0;
    std::uint32_t total_count = 0;
    std::uint32_t points_earned = 0;
    std::uint32_t points_total = 0;
};

// Computes the RetroAchievements Dreamcast MD5 hash matching rcheevos's rc_hash_dreamcast():
// Track 3 sector 0 (fallback first data track), verify "SEGA SEGAKATANA ", hash the first 256
// bytes of IP.BIN, read boot filename at 0x60..0x6F up to whitespace, read via read_root_file()
// capped at 64 MB, and output 32-char lowercase hex MD5. Works for .cue, .gdi, and .chd.
bool compute_dreamcast_hash(dream::gdrom::Disc& disc, std::string& out_md5,
                            std::string* err = nullptr);
bool compute_dreamcast_hash_file(const std::filesystem::path& disc_path, std::string& out_md5,
                                 std::string* err = nullptr);

// Test helper: exposed so dreamcomp_ra_tests can verify the exact memory mapping bounds against a
// synthetic 16 MB Dreamcast RAM buffer.
std::uint32_t read_dc_ram_bytes(dream::Memory* mem, std::uint32_t address, std::uint8_t* buffer,
                                std::uint32_t num_bytes);

// Configuration and lifecycle. All rl_ra_* / rl_ach_* calls are serialized on whichever thread
// drives on_vblank() / on_idle() (never called concurrently from UI or hash threads).
void configure(const std::string& product_name, const std::string& version,
               const std::filesystem::path& data_dir, const std::filesystem::path& disc_path);
void set_disc_path(const std::filesystem::path& disc_path);
void attach_memory(dream::Memory* mem);
void set_enabled(bool enabled);
void set_hold(bool held);
void request_login(const std::string& user, std::string password);
void request_logout();
void on_vblank();     // fast early-return when disabled
void on_idle();       // drives async HTTP/login/list updates while in launcher or paused
void shutdown();

bool available();
Snapshot snapshot();
std::vector<AchievementItem> achievements();
std::vector<Toast> pop_toasts();

}  // namespace dreamcomp::ra

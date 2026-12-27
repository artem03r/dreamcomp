#include "dreamcomp/retroachievements.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "dream/runtime/gdrom/disc.h"
#include "dream/runtime/memory.h"

#ifdef DREAMCOMP_WITH_RA
#include "rl_achievements.h"
#include "rl_retroachievements.h"
#endif

namespace dreamcomp::ra {

namespace {

constexpr std::uint32_t kDcRamSize = 0x01000000u;        // 16 MB main RAM
constexpr std::uint32_t kDcRamPhysBase = 0x0C000000u;    // SH-4 area 3 physical RAM
constexpr std::size_t kMaxBootBytes = 64u * 1024 * 1024; // 64 MB safety cap

void secure_wipe(std::string& s) {
    volatile char* p = s.data();
    for (std::size_t i = 0; i < s.size(); ++i) p[i] = 0;
    s.clear();
}

// ---- RFC 1321 MD5 ------------------------------------------------------------------------------

struct Md5 {
    std::uint32_t h[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    std::uint64_t total = 0;
    std::uint8_t buf[64]{};
    std::size_t filled = 0;

    static constexpr std::uint32_t rotl(std::uint32_t x, unsigned n) noexcept {
        return (x << n) | (x >> (32u - n));
    }

    void block(const std::uint8_t in[64]) noexcept {
        static constexpr std::uint32_t k[64] = {
            0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au,
            0xa8304613u, 0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
            0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u,
            0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
            0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u,
            0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
            0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
            0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
            0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u,
            0xffeff47du, 0x85845dd1u, 0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
            0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
        };
        static constexpr unsigned s[64] = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
            5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
            6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
        };
        std::uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = static_cast<std::uint32_t>(in[i * 4]) |
                   (static_cast<std::uint32_t>(in[i * 4 + 1]) << 8) |
                   (static_cast<std::uint32_t>(in[i * 4 + 2]) << 16) |
                   (static_cast<std::uint32_t>(in[i * 4 + 3]) << 24);
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (unsigned i = 0; i < 64; ++i) {
            std::uint32_t f = 0, g = 0;
            if (i < 16) {
                f = (b & c) | ((~b) & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | ((~d) & c);
                g = (5u * i + 1u) % 16u;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3u * i + 5u) % 16u;
            } else {
                f = c ^ (b | (~d));
                g = (7u * i) % 16u;
            }
            const std::uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rotl(a + f + k[i] + m[g], s[i]);
            a = tmp;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }

    void update(const std::uint8_t* data, std::size_t len) noexcept {
        total += len;
        while (len > 0) {
            const std::size_t take = std::min(len, 64 - filled);
            std::memcpy(buf + filled, data, take);
            filled += take;
            data += take;
            len -= take;
            if (filled == 64) {
                block(buf);
                filled = 0;
            }
        }
    }

    std::string final_hex() noexcept {
        const std::uint64_t bits = total * 8u;
        const std::uint8_t pad = 0x80;
        update(&pad, 1);
        const std::uint8_t zero = 0;
        while (filled != 56) update(&zero, 1);
        std::uint8_t len_bytes[8];
        for (int i = 0; i < 8; ++i)
            len_bytes[i] = static_cast<std::uint8_t>((bits >> (i * 8)) & 0xFFu);
        update(len_bytes, 8);
        char hex[33];
        for (int i = 0; i < 4; ++i) {
            std::snprintf(hex + i * 8, 9, "%02x%02x%02x%02x",
                          h[i] & 0xFFu, (h[i] >> 8) & 0xFFu,
                          (h[i] >> 16) & 0xFFu, (h[i] >> 24) & 0xFFu);
        }
        hex[32] = '\0';
        return std::string(hex, 32);
    }
};

// ---- serialization state -----------------------------------------------------------------------

enum class CmdKind {
    SetEnabled,
    SetHold,
    Login,
    Logout,
    LoadHash,
    Shutdown,
};

struct Command {
    CmdKind kind;
    bool flag = false;
    std::string a;  // user or hash
    std::string b;  // password (wiped immediately after rl_ra_login)
};

struct State {
    std::mutex mutex;
    std::atomic<bool> fast_enabled{false};
    std::atomic<bool> fast_has_toasts{false};
    std::atomic<dream::Memory*> memory{nullptr};

    // Configuration
    std::string product_name;
    std::string version;
    std::filesystem::path data_dir;
    std::filesystem::path disc_path;

    // Disc hash worker
    std::uint64_t hash_gen = 0;
    std::string hashed_path;
    std::string disc_hash;
    bool hashing = false;
    std::thread hash_thread;

    // Command queue drained strictly on the owning thread inside on_vblank() / on_idle()
    std::deque<Command> cmds;

    // Cached snapshot & list for UI threads (read under mutex)
    bool sdk_active = false;
    bool want_enabled = false;
    bool held = false;
    Status status = Status::Off;
    std::string user;
    std::string game_title;
    std::string last_error;
    std::uint32_t unlocked_count = 0;
    std::uint32_t total_count = 0;
    std::uint32_t points_earned = 0;
    std::uint32_t points_total = 0;
    std::vector<AchievementItem> list;
    std::vector<Toast> toasts;

    // Vblank counters
    std::uint64_t vblanks = 0;
    std::uint64_t list_refresh_tick = 0;
    bool list_dirty = false;
    bool test_toast_checked = false;
    bool test_toast_enabled = false;
    std::uint64_t test_toast_frame = 60;
    bool test_toast_fired = false;
};

State& state() {
    static State s;
    return s;
}

std::string u8_str(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

void push_toast_locked(State& st, Toast t) {
    st.toasts.push_back(std::move(t));
    st.fast_has_toasts.store(true, std::memory_order_release);
}

void join_hash_thread() {
    std::thread t;
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        ++st.hash_gen;
        st.hashing = false;
        t = std::move(st.hash_thread);
    }
    if (t.joinable())
        t.join();
}

void start_hash_if_needed() {
    std::filesystem::path path;
    std::uint64_t gen = 0;
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (!st.want_enabled || st.disc_path.empty())
            return;
        const std::string pstr = u8_str(st.disc_path);
        if (pstr == st.hashed_path && !st.disc_hash.empty()) {
            st.cmds.push_back({CmdKind::LoadHash, false, st.disc_hash, {}});
            return;
        }
        if (st.hashing && pstr == st.hashed_path)
            return;
        if (st.hash_thread.joinable())
            st.hash_thread.detach();
        st.hashed_path = pstr;
        st.disc_hash.clear();
        st.hashing = true;
        gen = ++st.hash_gen;
        path = st.disc_path;
    }

    std::thread worker([path, gen] {
        std::string md5;
        std::string err;
        const bool ok = compute_dreamcast_hash_file(path, md5, &err);
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.hash_gen != gen)
            return;
        st.hashing = false;
        if (ok) {
            st.disc_hash = md5;
            if (st.want_enabled)
                st.cmds.push_back({CmdKind::LoadHash, false, md5, {}});
        } else {
            st.disc_hash.clear();
            st.last_error = err.empty() ? "Could not compute disc MD5 hash." : err;
        }
    });

    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (st.hash_gen == gen)
        st.hash_thread = std::move(worker);
    else
        worker.detach();
}

#ifdef DREAMCOMP_WITH_RA

Status map_status(int s) {
    switch (s) {
    case RL_RA_SIGNED_OUT: return Status::SignedOut;
    case RL_RA_SIGNING_IN: return Status::SigningIn;
    case RL_RA_SIGNED_IN: return Status::SignedIn;
    case RL_RA_LOADING: return Status::Loading;
    case RL_RA_ACTIVE: return Status::Active;
    case RL_RA_NO_GAME: return Status::NoGame;
    default: return Status::Off;
    }
}

std::uint32_t cb_read_ram(std::uint32_t address, std::uint8_t* buffer, std::uint32_t num_bytes,
                          void* /*ud*/) {
    dream::Memory* mem = state().memory.load(std::memory_order_acquire);
    return read_dc_ram_bytes(mem, address, buffer, num_bytes);
}

void cb_notice(const rl_ra_notice_t* n, void* /*ud*/) {
    if (!n)
        return;
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    switch (n->kind) {
    case RL_RA_NOTICE_SIGNED_IN:
        st.last_error.clear();
        break;
    case RL_RA_NOTICE_SIGN_IN_FAILED:
    case RL_RA_NOTICE_SIGN_IN_AGAIN:
        st.last_error = n->text ? n->text : "Sign-in failed.";
        break;
    case RL_RA_NOTICE_GAME_READY:
        st.last_error.clear();
        st.list_dirty = true;
        break;
    case RL_RA_NOTICE_GAME_NOT_FOUND:
        st.last_error = n->text ? n->text : "Game not recognized on RetroAchievements.";
        st.list_dirty = true;
        break;
    case RL_RA_NOTICE_UNLOCK: {
        Toast t;
        t.kicker = "RetroAchievements \xC2\xB7 Casual";
        t.title = n->title ? n->title : "Achievement Unlocked";
        t.text = n->text ? n->text : "";
        t.points = n->points;
        t.duration_ms = 4500;
        push_toast_locked(st, std::move(t));
        st.list_dirty = true;
        break;
    }
    case RL_RA_NOTICE_COMPLETED: {
        Toast t;
        t.kicker = "RetroAchievements \xC2\xB7 Casual";
        t.title = n->title ? n->title : "Game Completed";
        t.text = n->text ? n->text : "";
        t.points = n->points;
        t.duration_ms = 5500;
        push_toast_locked(st, std::move(t));
        st.list_dirty = true;
        break;
    }
    case RL_RA_NOTICE_SERVER_ERROR:
        st.last_error = n->text ? n->text : "Server error.";
        break;
    default:
        break;
    }
}

void cb_list_item(const rl_ra_achievement_t* a, void* ud) {
    if (!a || !ud)
        return;
    auto* out = static_cast<std::vector<AchievementItem>*>(ud);
    AchievementItem item;
    item.group = a->group ? a->group : "";
    item.id = a->id;
    item.title = a->title ? a->title : "";
    item.description = a->description ? a->description : "";
    item.points = a->points;
    item.unlocked = a->unlocked != 0;
    item.progress = a->progress ? a->progress : "";
    out->push_back(std::move(item));
}

void sync_snapshot_from_sdk() {
    auto& st = state();
    if (!st.sdk_active) {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.status = Status::Off;
        st.user.clear();
        st.game_title.clear();
        st.list.clear();
        st.unlocked_count = 0;
        st.total_count = 0;
        st.points_earned = 0;
        st.points_total = 0;
        return;
    }

    const Status s = map_status(rl_ra_status());
    const char* u = rl_ra_user();
    const char* g = rl_ra_game_title();
    bool refresh_list = false;
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.status = s;
        st.user = u ? u : "";
        st.game_title = g ? g : "";
        if (s == Status::Active && (st.list_dirty || st.list.empty())) {
            refresh_list = true;
            st.list_dirty = false;
        } else if (s != Status::Active && !st.list.empty()) {
            st.list.clear();
            st.unlocked_count = 0;
            st.total_count = 0;
            st.points_earned = 0;
            st.points_total = 0;
        }
    }
    if (refresh_list) {
        std::vector<AchievementItem> items;
        rl_ra_list(cb_list_item, &items);
        std::uint32_t unlocked = 0, pts_earned = 0, pts_total = 0;
        for (const auto& it : items) {
            pts_total += it.points;
            if (it.unlocked) {
                ++unlocked;
                pts_earned += it.points;
            }
        }
        std::lock_guard<std::mutex> lock(st.mutex);
        st.unlocked_count = unlocked;
        st.total_count = static_cast<std::uint32_t>(items.size());
        st.points_earned = pts_earned;
        st.points_total = pts_total;
        st.list = std::move(items);
    }
}

void sdk_enable_locked_read() {
    auto& st = state();
    std::string product, version, data_dir, disc_hash;
    bool held = false;
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.sdk_active)
            return;
        product = st.product_name;
        version = st.version;
        data_dir = u8_str(st.data_dir);
        disc_hash = st.disc_hash;
        held = st.held;
    }
    rl_ach_init("dc", cb_read_ram, nullptr);
    rl_ra_on_notice(cb_notice, nullptr);
    if (!data_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(st.data_dir, ec);
        rl_ra_set_data_dir(data_dir.c_str());
    }
    const int ok = rl_ra_enable(product.c_str(), version.c_str());
    if (!ok) {
        rl_ach_shutdown();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.sdk_active = false;
        st.fast_enabled.store(false, std::memory_order_release);
        st.last_error = "RetroAchievements failed to initialize.";
        return;
    }
    rl_ra_hold(held ? 1 : 0);
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.sdk_active = true;
        st.fast_enabled.store(true, std::memory_order_release);
        st.last_error.clear();
        st.list_dirty = true;
    }
    if (!disc_hash.empty())
        rl_ra_load_game_hash(disc_hash.c_str());
    else
        start_hash_if_needed();
    sync_snapshot_from_sdk();
}

void sdk_disable() {
    auto& st = state();
    if (!st.sdk_active) {
        st.fast_enabled.store(false, std::memory_order_release);
        return;
    }
    rl_ra_shutdown();
    rl_ach_shutdown();
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.sdk_active = false;
        st.fast_enabled.store(false, std::memory_order_release);
        st.status = Status::Off;
        st.user.clear();
        st.game_title.clear();
        st.list.clear();
        st.unlocked_count = 0;
        st.total_count = 0;
        st.points_earned = 0;
        st.points_total = 0;
    }
}

void drain_commands() {
    std::deque<Command> todo;
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.cmds.empty())
            return;
        todo.swap(st.cmds);
    }
    auto& st = state();
    for (auto& c : todo) {
        switch (c.kind) {
        case CmdKind::SetEnabled:
            if (c.flag)
                sdk_enable_locked_read();
            else
                sdk_disable();
            break;
        case CmdKind::SetHold:
            if (st.sdk_active)
                rl_ra_hold(c.flag ? 1 : 0);
            break;
        case CmdKind::Login:
            if (!st.sdk_active)
                sdk_enable_locked_read();
            if (st.sdk_active) {
                rl_ra_login(c.a.c_str(), c.b.c_str());
            }
            secure_wipe(c.b);
            break;
        case CmdKind::Logout:
            if (st.sdk_active)
                rl_ra_logout();
            {
                std::lock_guard<std::mutex> lock(st.mutex);
                st.last_error.clear();
                st.list.clear();
                st.unlocked_count = 0;
                st.total_count = 0;
                st.points_earned = 0;
                st.points_total = 0;
            }
            break;
        case CmdKind::LoadHash:
            if (st.sdk_active && !c.a.empty())
                rl_ra_load_game_hash(c.a.c_str());
            break;
        case CmdKind::Shutdown:
            sdk_disable();
            break;
        }
        if (!c.b.empty())
            secure_wipe(c.b);
    }
    sync_snapshot_from_sdk();
}

#else

void drain_commands() {
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    for (auto& c : st.cmds)
        secure_wipe(c.b);
    st.cmds.clear();
}

#endif

void maybe_fire_test_toast(State& st) {
    if (!st.test_toast_checked) {
        st.test_toast_checked = true;
        const char* env = std::getenv("DREAMCOMP_RA_TEST_TOAST");
        st.test_toast_enabled = (env && *env && *env != '0');
        if (st.test_toast_enabled) {
            char* end = nullptr;
            const unsigned long long f = std::strtoull(env, &end, 10);
            st.test_toast_frame = (end && end != env && f > 1) ? static_cast<std::uint64_t>(f) : 60u;
        }
    }
    if (st.test_toast_enabled && !st.test_toast_fired && st.vblanks >= st.test_toast_frame) {
        st.test_toast_fired = true;
        Toast t;
        t.kicker = "RetroAchievements \xC2\xB7 Casual";
        t.title = "Hellspawn Awakened";
        t.text = "Defeated the first boss in Arcade Mode";
        t.points = 10;
        t.duration_ms = 4500;
        std::lock_guard<std::mutex> lock(st.mutex);
        push_toast_locked(st, std::move(t));
    }
}

}  // namespace

std::uint32_t read_dc_ram_bytes(dream::Memory* mem, std::uint32_t address, std::uint8_t* buffer,
                                std::uint32_t num_bytes) {
    if (!mem || !buffer || num_bytes == 0 || address >= kDcRamSize)
        return 0;
    const std::uint32_t avail = kDcRamSize - address;
    const std::uint32_t n = std::min(num_bytes, avail);
    if (mem->fast_ram) {
        std::memcpy(buffer, mem->fast_ram + address, n);
        return n;
    }
    for (std::uint32_t i = 0; i < n; ++i)
        buffer[i] = mem->read8(kDcRamPhysBase + address + i);
    return n;
}

bool compute_dreamcast_hash(dream::gdrom::Disc& disc, std::string& out_md5, std::string* err) {
    out_md5.clear();
    const dream::gdrom::Track* track = nullptr;
    for (const auto& t : disc.tracks()) {
        if (t.number == 3 && t.data) {
            track = &t;
            break;
        }
    }
    if (!track) {
        for (const auto& t : disc.tracks()) {
            if (t.data) {
                track = &t;
                break;
            }
        }
    }
    if (!track) {
        if (err)
            *err = "No data track found on disc";
        return false;
    }
    std::uint8_t sector[dream::gdrom::kUserBytes]{};
    if (!disc.read_user(track->lba, sector)) {
        if (err)
            *err = "Could not read IP.BIN sector";
        return false;
    }
    if (std::memcmp(sector, "SEGA SEGAKATANA ", 16) != 0) {
        if (err)
            *err = "Not a Dreamcast disc (missing SEGA SEGAKATANA header)";
        return false;
    }

    Md5 md5;
    md5.update(sector, 256);

    // Boot executable filename lives at IP.BIN 0x60..0x6F up to whitespace.
    std::size_t name_len = 0;
    while (name_len < 16 && !std::isspace(static_cast<unsigned char>(sector[0x60 + name_len])))
        ++name_len;
    if (name_len == 0) {
        if (err)
            *err = "Boot executable not specified in IP.BIN";
        return false;
    }
    const std::string boot_name(reinterpret_cast<const char*>(sector + 0x60), name_len);

    std::vector<std::uint8_t> boot_data;
    if (!dream::gdrom::read_root_file(disc, boot_name, boot_data)) {
        if (err)
            *err = "Could not locate boot executable " + boot_name;
        return false;
    }
    const std::size_t hash_len = std::min(boot_data.size(), kMaxBootBytes);
    md5.update(boot_data.data(), hash_len);
    out_md5 = md5.final_hex();
    return true;
}

bool compute_dreamcast_hash_file(const std::filesystem::path& disc_path, std::string& out_md5,
                                 std::string* err) {
    out_md5.clear();
    if (disc_path.empty()) {
        if (err)
            *err = "No disc image selected";
        return false;
    }
    std::string open_err;
    auto disc = dream::gdrom::open_disc(disc_path, open_err);
    if (!disc) {
        if (err)
            *err = open_err.empty() ? "Could not open disc image" : open_err;
        return false;
    }
    return compute_dreamcast_hash(*disc, out_md5, err);
}

bool available() {
#ifdef DREAMCOMP_WITH_RA
    return rl_ra_available() != 0;
#else
    return false;
#endif
}

void configure(const std::string& product_name, const std::string& version,
               const std::filesystem::path& data_dir, const std::filesystem::path& disc_path) {
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.product_name = product_name;
    st.version = version;
    st.data_dir = data_dir;
    if (st.disc_path != disc_path) {
        st.disc_path = disc_path;
        st.hashed_path.clear();
        st.disc_hash.clear();
        ++st.hash_gen;
        st.hashing = false;
    }
}

void set_disc_path(const std::filesystem::path& disc_path) {
    bool should_hash = false;
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.disc_path == disc_path)
            return;
        st.disc_path = disc_path;
        st.hashed_path.clear();
        st.disc_hash.clear();
        ++st.hash_gen;
        st.hashing = false;
        should_hash = st.want_enabled && !disc_path.empty();
    }
    if (should_hash)
        start_hash_if_needed();
}

void attach_memory(dream::Memory* mem) {
    state().memory.store(mem, std::memory_order_release);
}

void set_enabled(bool enabled) {
    bool need_hash = false;
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.want_enabled = enabled;
        st.cmds.push_back({CmdKind::SetEnabled, enabled, {}, {}});
        need_hash = enabled && !st.disc_path.empty();
    }
    if (need_hash)
        start_hash_if_needed();
}

void set_hold(bool held) {
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.held = held;
    st.cmds.push_back({CmdKind::SetHold, held, {}, {}});
}

void request_login(const std::string& user, std::string password) {
    auto& st = state();
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.last_error.clear();
        Command cmd;
        cmd.kind = CmdKind::Login;
        cmd.a = user;
        cmd.b = std::move(password);
        st.cmds.push_back(std::move(cmd));
    }
    secure_wipe(password);
}

void request_logout() {
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.cmds.push_back({CmdKind::Logout, false, {}, {}});
}

void on_vblank() {
    auto& st = state();
    ++st.vblanks;
    maybe_fire_test_toast(st);
    // Fast early return when disabled and no pending command to process.
    if (!st.fast_enabled.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.cmds.empty())
            return;
    }
    drain_commands();
#ifdef DREAMCOMP_WITH_RA
    if (st.sdk_active) {
        rl_ach_frame();
        if (++st.list_refresh_tick >= 60) {
            st.list_refresh_tick = 0;
            sync_snapshot_from_sdk();
        }
    }
#endif
}

void on_idle() {
    drain_commands();
#ifdef DREAMCOMP_WITH_RA
    auto& st = state();
    if (st.sdk_active) {
        rl_ra_idle();
        sync_snapshot_from_sdk();
    }
#endif
}

void shutdown() {
    join_hash_thread();
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.want_enabled = false;
        for (auto& c : st.cmds)
            secure_wipe(c.b);
        st.cmds.clear();
        st.memory.store(nullptr, std::memory_order_release);
    }
#ifdef DREAMCOMP_WITH_RA
    sdk_disable();
#endif
}

Snapshot snapshot() {
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    Snapshot snap;
    snap.available = available();
    snap.enabled = st.want_enabled;
    snap.held = st.held;
    snap.status = st.status;
    snap.user = st.user;
    snap.game_title = st.game_title;
    snap.disc_hash = st.disc_hash;
    snap.last_error = st.last_error;
    snap.unlocked_count = st.unlocked_count;
    snap.total_count = st.total_count;
    snap.points_earned = st.points_earned;
    snap.points_total = st.points_total;
    return snap;
}

std::vector<AchievementItem> achievements() {
    auto& st = state();
    std::lock_guard<std::mutex> lock(st.mutex);
    return st.list;
}

std::vector<Toast> pop_toasts() {
    auto& st = state();
    if (!st.fast_has_toasts.load(std::memory_order_acquire))
        return {};
    std::lock_guard<std::mutex> lock(st.mutex);
    std::vector<Toast> out;
    out.swap(st.toasts);
    st.fast_has_toasts.store(false, std::memory_order_release);
    return out;
}

}  // namespace dreamcomp::ra

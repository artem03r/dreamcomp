#include "menu_ui.h"

#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "RmlUi_Platform_SDL.h"
#include "dream/render/vk/window.h"
#include "dream/runtime/aica/rtc.h"
#include "dream/runtime/host_ext.h"
#include "dreamcomp/port.h"
#include "dreamcomp/retroachievements.h"
#include "dreamcomp/settings.h"

namespace dreamcomp::frontend {

namespace {

constexpr const char* kTabs[][2] = {{"presets", "PRESETS"},
                                    {"display", "DISPLAY"},
                                    {"graphics", "GRAPHICS"},
                                    {"interface", "INTERFACE"},
                                    {"gameplay", "GAMEPLAY"},
                                    {"sound", "SOUND"},
                                    {"controls", "CONTROLS"},
                                    {"mods", "MODS"},
                                    {"achievements", "ACHIEVEMENTS"}};
constexpr int kTabCount = 9;
constexpr int kTabPresets = 0;
constexpr int kTabDisplay = 1;
constexpr int kTabGraphics = 2;
constexpr int kTabInterface = 3;
constexpr int kTabGameplay = 4;
constexpr int kTabSound = 5;
constexpr int kTabControls = 6;
constexpr int kTabMods = 7;
constexpr int kTabAchievements = 8;

// PromptFont code points, the same table RecompFrontend uses (recompinput/src/input_types.cpp):
// Xbox-style face buttons, whatever the pad.
constexpr const char* kGlyphA = "\xE2\x86\xA7";      // U+21A7
constexpr const char* kGlyphB = "\xE2\x86\xA6";      // U+21A6
constexpr const char* kGlyphLB = "\xE2\x86\x98";     // U+2198
constexpr const char* kGlyphRB = "\xE2\x86\x99";     // U+2199
constexpr const char* kGlyphEnter = "\xE2\x90\xAE";  // U+242E
constexpr const char* kGlyphEsc = "\xE2\x90\xAF";    // U+242F
constexpr const char* kCheck = "\xE2\x9C\x93";
constexpr const char* kCross = "\xE2\x9C\x97";
constexpr const char* kEllipsis = "\xE2\x80\xA6";
constexpr const char* kDot = "  \xC2\xB7  ";

std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

std::string id_safe(const std::string& s) {
    std::string out;
    for (unsigned char c : s) out += std::isalnum(c) ? static_cast<char>(c) : '_';
    return out;
}

std::string u8(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::string url_path(const std::filesystem::path& p) {
    const auto s = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::string file_url(const std::filesystem::path& p) {
    std::string s = url_path(p);
    std::string out = "file:///";
    if (!s.empty() && s[0] == '/')
        s.erase(0, 1);
    for (unsigned char c : s) {
        if (std::isalnum(c) || std::strchr("/-_.~:", c))
            out += static_cast<char>(c);
        else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::string utf8(char32_t c) {
    std::string o;
    if (c < 0x80) {
        o += static_cast<char>(c);
    } else if (c < 0x800) {
        o += static_cast<char>(0xC0 | (c >> 6));
        o += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        o += static_cast<char>(0xE0 | (c >> 12));
        o += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (c >> 18));
        o += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (c & 0x3F));
    }
    return o;
}

constexpr char32_t kDeviceGamepad = 0x243C;   // PF_DEVICE_GAMEPAD
constexpr char32_t kDeviceKeyboard = 0x243D;  // PF_DEVICE_KEYBOARD
constexpr char32_t kIconCross = 0x2717;       // PF_ICON_CROSS

// A binding as PromptFont glyphs (RecompFrontend's table), or "" when PromptFont has no glyph
// for it; the caller then shows the name as text.
std::string binding_glyph(const dream::render::Binding& b) {
    using dream::render::BindSource;
    const std::string& n = b.code;
    if (b.source == BindSource::Key) {
        if (n.size() == 1) {
            const char c = n[0];
            if (c >= 'A' && c <= 'Z')
                return utf8(0xFF21 + static_cast<char32_t>(c - 'A'));
            if (c >= 'a' && c <= 'z')
                return utf8(0xFF21 + static_cast<char32_t>(c - 'a'));
            if (c >= '0' && c <= '9')
                return utf8(0xFF10 + static_cast<char32_t>(c - '0'));
        }
        if (n.size() >= 2 && n.size() <= 3 && n[0] == 'F' &&
            std::all_of(n.begin() + 1, n.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            const int k = std::atoi(n.c_str() + 1);
            if (k >= 1 && k <= 12)
                return utf8(0x2460 + static_cast<char32_t>(k - 1));
        }
        // PromptFont's up and right keyboard arrows are swapped (RecompFrontend's note).
        static const std::pair<const char*, char32_t> keys[] = {
            {"Left", 0x23F4},      {"Up", 0x23F6},         {"Right", 0x23F5},
            {"Down", 0x23F7},      {"Escape", 0x242F},     {"PrintScreen", 0x2430},
            {"ScrollLock", 0x2431}, {"Pause", 0x2432},     {"Insert", 0x2434},
            {"Home", 0x2435},      {"PageUp", 0x2436},     {"Delete", 0x2437},
            {"End", 0x2438},       {"PageDown", 0x2439},   {"Space", 0x243A},
            {"Backspace", 0x242D}, {"Tab", 0x242B},        {"Return", 0x242E},
            {"CapsLock", 0x242C},  {"Numlock", 0x2433}};
        for (const auto& [name, cp] : keys)
            if (n == name)
                return utf8(cp);
        if (n == "Left Shift")
            return "L" + utf8(0x2429);
        if (n == "Right Shift")
            return "R" + utf8(0x2429);
        return {};
    }
    if (b.source == BindSource::Button) {
        static const std::pair<const char*, char32_t> buttons[] = {
            {"a", 0x21A7},           {"b", 0x21A6},          {"x", 0x21A4},
            {"y", 0x21A5},           {"back", 0x21FA},       {"guide", 0x21F9},
            {"start", 0x21FB},       {"leftstick", 0x21BA},  {"rightstick", 0x21BB},
            {"leftshoulder", 0x2198}, {"rightshoulder", 0x2199}, {"dpup", 0x219F},
            {"dpdown", 0x21A1},      {"dpleft", 0x219E},     {"dpright", 0x21A0},
            {"misc1", 0x21E5},       {"paddle1", 0x2276},    {"paddle2", 0x2277},
            {"paddle3", 0x2278},     {"paddle4", 0x2279},    {"touchpad", 0x21E7}};
        for (const auto& [name, cp] : buttons)
            if (n == name)
                return utf8(cp);
        return {};
    }
    if (b.source == BindSource::Axis) {
        const bool pos = b.sign >= 0;
        static const struct {
            const char* name;
            char32_t plus, minus;
        } axes[] = {{"leftx", 0x21C0, 0x21BC},       {"lefty", 0x21C2, 0x21BE},
                    {"rightx", 0x21C1, 0x21BD},      {"righty", 0x21C3, 0x21BF},
                    {"lefttrigger", 0x2196, 0x21DC}, {"righttrigger", 0x2197, 0x21DD}};
        for (const auto& a : axes)
            if (n == a.name)
                return utf8(pos ? a.plus : a.minus);
    }
    return {};
}

// The Dreamcast pad's inputs, in the order the Controls tab lists them.
struct CtlRow {
    dream::render::PadControl c;
    const char* label;
};
constexpr CtlRow kCtlRows[] = {
    {dream::render::PadControl::StickUp, "Analog Up"},
    {dream::render::PadControl::StickDown, "Analog Down"},
    {dream::render::PadControl::StickLeft, "Analog Left"},
    {dream::render::PadControl::StickRight, "Analog Right"},
    {dream::render::PadControl::A, "A"},
    {dream::render::PadControl::B, "B"},
    {dream::render::PadControl::X, "X"},
    {dream::render::PadControl::Y, "Y"},
    {dream::render::PadControl::LeftTrigger, "L Trigger"},
    {dream::render::PadControl::RightTrigger, "R Trigger"},
    {dream::render::PadControl::Start, "Start"},
    {dream::render::PadControl::Up, "D-Pad Up"},
    {dream::render::PadControl::Down, "D-Pad Down"},
    {dream::render::PadControl::Left, "D-Pad Left"},
    {dream::render::PadControl::Right, "D-Pad Right"},
};

const char* ctl_label(unsigned control) {
    for (const auto& r : kCtlRows)
        if (static_cast<unsigned>(r.c) == control)
            return r.label;
    return "";
}

std::string glyph(const char* g) { return std::string("<span class=\"glyph\">") + g + "</span>"; }
std::string keycap(const char* k) { return std::string("<span class=\"key\">") + k + "</span>"; }
std::string hint(const std::string& what) { return "<span class=\"hint-text\">" + what + "</span>"; }

// ---- navigation helpers ----
Rml::Element* region_of(Rml::Element* e) {
    for (; e; e = e->GetParentNode()) {
        const auto& id = e->GetId();
        if (id == "lmenu" || id == "ptabs" || id == "prows" || id == "pfoot" || id == "modal")
            return e;
    }
    return nullptr;
}

Rml::Rectanglef box_of(Rml::Element* e) {
    const Rml::Vector2f pos = e->GetAbsoluteOffset(Rml::BoxArea::Border);
    return Rml::Rectanglef::FromPositionSize(pos, e->GetBox().GetSize(Rml::BoxArea::Border));
}

long nav_score(const Rml::Rectanglef& from, const Rml::Rectanglef& to,
               Rml::Input::KeyIdentifier key) {
    // Distance along the direction, plus a heavy penalty for lying outside the strip the source
    // projects in that direction (the heuristic RmlUi's own `nav: auto` uses).
    const bool vertical = key == Rml::Input::KI_UP || key == Rml::Input::KI_DOWN;
    const int ax = vertical ? 1 : 0, cx = vertical ? 0 : 1;
    const float main = (key == Rml::Input::KI_DOWN || key == Rml::Input::KI_RIGHT)
                           ? to.p0[ax] - from.p1[ax]
                           : from.p0[ax] - to.p1[ax];
    if (main < -1.0f)
        return -1;
    const float cross =
        std::max(0.0f, to.p0[cx] - from.p1[cx]) + std::max(0.0f, from.p0[cx] - to.p1[cx]);
    return static_cast<long>(std::max(main, 0.0f)) + 10000L * static_cast<long>(cross);
}

Rml::Element* nav_search(Rml::Element* region, Rml::Element* from, Rml::Input::KeyIdentifier key) {
    if (!region)
        return nullptr;
    Rml::ElementList list;
    region->QuerySelectorAll(list, ".focusable");
    const Rml::Rectanglef src = box_of(from);
    Rml::Element* best = nullptr;
    long best_score = -1;
    for (Rml::Element* e : list) {
        if (e == from)
            continue;
        const long sc = nav_score(src, box_of(e), key);
        if (sc >= 0 && (!best || sc < best_score)) {
            best = e;
            best_score = sc;
        }
    }
    return best;
}

const char* kAboutText =
    "A native PC port built with dreamcomp, a framework for Dreamcast recompilation ports: the "
    "game's SH-4 code is translated ahead of time into C++, and the console's graphics and sound "
    "hardware are emulated by the dream-recomp engine.<br/><br/><b>You need your own disc.</b> No "
    "game data is included; the port reads your disc image and checks it is the exact release it "
    "was built from.<br/><br/>dreamcomp by Daniel Gomes Vieira. dream-recomp engine by phobos665, "
    "with portions of Flycast (flyinghead and contributors). Licensed under the GNU General Public "
    "License v2.0.<br/><br/>Interface: RmlUi (MIT), FreeType (FTL / GPL-2.0), SDL3 (zlib). Fonts: "
    "Inter and PromptFont (SIL Open Font License 1.1).<br/><br/>Powered by RetroAchievements "
    "(retroachievements.org) — optional casual-mode achievements via RecompAchievements / "
    "rcheevos.<br/><br/>Press Select to open the read-me.";

}  // namespace

// ---- construction -------------------------------------------------------------------------------

MenuUi::MenuUi(const UiConfig& cfg, Mode mode, UiHost host)
    : cfg_(cfg), mode_(mode), host_(std::move(host)), draft_(*cfg.settings) {
    config_dir_ = cfg.settings->file().parent_path();
    if (!cfg.config.empty()) {
        std::string err;
        game_ok_ = dream::translator::load_game_config(cfg.config, game_, err);
        if (!game_ok_)
            game_error_ = err;
    } else {
        game_error_ = "the game's configuration file was not found next to the executable";
    }
    panel_ = mode_ == Mode::InGame;
    rl_info_ = detect_recomplauncher_env();
}

MenuUi::~MenuUi() {
    clear_ra_password();
    if (verifying_ && verify_.valid())
        verify_.wait();
    // The document outlives this listener (RmlUi frees it at Shutdown): detach first.
    if (doc_) {
        doc_->RemoveEventListener(Rml::EventId::Click, this);
        doc_->RemoveEventListener(Rml::EventId::Keydown, this);
        doc_->RemoveEventListener(Rml::EventId::Focus, this, true);
        doc_->RemoveEventListener(Rml::EventId::Mouseover, this, true);
    }
}

std::string MenuUi::title() const {
    if (cfg_.port && cfg_.port->title)
        return cfg_.port->title;
    if (game_ok_ && !game_.title.empty())
        return game_.title;
    return "dreamcomp";
}

bool MenuUi::load(Rml::Context* ctx, std::string* error) {
    ctx_ = ctx;
    const auto fe = cfg_.exe_dir / "frontend";
    std::string rml;
    {
        std::ifstream in(fe / "launcher.rml", std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        rml = ss.str();
    }
    if (rml.empty()) {
        *error = "cannot read " + u8(fe / "launcher.rml");
        return false;
    }
    std::error_code ec;
    if (std::filesystem::exists(fe / "port.rcss", ec)) {
        const auto at = rml.find("</head>");
        if (at != std::string::npos)
            rml.insert(at, "<link type=\"text/rcss\" href=\"port.rcss\"/>\n");
    }
    // RmlUi parses a document's source as a URL, where "C:" would be a protocol; it spells drive
    // letters "C|" itself and turns them back when resolving relative links.
    std::string source = url_path(fe / "launcher.rml");
    std::replace(source.begin(), source.end(), ':', '|');
    doc_ = ctx_->LoadDocumentFromMemory(rml, source);
    if (!doc_) {
        *error = "cannot load " + u8(fe / "launcher.rml");
        return false;
    }
    doc_->SetClass("ingame", mode_ == Mode::InGame);
    doc_->AddEventListener(Rml::EventId::Click, this);
    doc_->AddEventListener(Rml::EventId::Keydown, this);
    doc_->AddEventListener(Rml::EventId::Focus, this, true);
    doc_->AddEventListener(Rml::EventId::Mouseover, this, true);
    doc_->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    if (mode_ == Mode::Pregame)
        start_verify(false);
    refresh_pads();
    dirty_ = true;
    return true;
}

std::vector<std::string> MenuUi::all_screens() {
    std::vector<std::string> out{"launcher"};
    for (const auto& t : kTabs) out.push_back(std::string("settings/") + t[0]);
    return out;
}

std::string MenuUi::screen_name() const {
    return panel_ ? std::string("settings/") + kTabs[tab_][0] : std::string("launcher");
}

bool MenuUi::show_mods() const { return !cfg_.port || cfg_.port->show_mods; }

std::vector<int> MenuUi::visible_tabs() const {
    std::vector<int> out;
    out.reserve(kTabCount);
    for (int i = 0; i < kTabCount; ++i) {
        if (i == kTabMods && !show_mods())
            continue;
        out.push_back(i);
    }
    return out;
}

void MenuUi::step_tab(int delta) {
    const auto tabs = visible_tabs();
    if (tabs.empty())
        return;
    std::size_t pos = 0;
    for (std::size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i] == tab_) {
            pos = i;
            break;
        }
    }
    const long n = static_cast<long>(tabs.size());
    const long next = ((static_cast<long>(pos) + delta) % n + n) % n;
    set_tab(tabs[static_cast<std::size_t>(next)]);
}

void MenuUi::show(const std::string& screen) {
    modal_open_ = false;
    if (screen.rfind("settings", 0) == 0) {
        const auto slash = screen.find('/');
        open_panel(slash == std::string::npos ? std::string("presets") : screen.substr(slash + 1));
    } else if (mode_ == Mode::Pregame) {
        panel_ = false;
        focus_first_ = true;
        dirty_ = true;
    }
}

void MenuUi::open_panel(const std::string& tab) {
    quit_only_ = false;
    modal_open_ = false;
    const std::string mapped = (tab == "general") ? std::string("gameplay") : tab;
    const auto tabs = visible_tabs();
    bool found = false;
    for (int idx : tabs) {
        if (mapped == kTabs[idx][0]) {
            tab_ = idx;
            found = true;
            break;
        }
    }
    if (!found && std::find(tabs.begin(), tabs.end(), tab_) == tabs.end())
        tab_ = tabs.empty() ? 0 : tabs.front();
    if (!panel_ && mode_ == Mode::Pregame)
        panel_from_ = focus_id();
    if (!panel_ || mode_ == Mode::InGame) {
        if (mode_ == Mode::InGame)
            draft_.revert();
        ctl_view_ = 0;
        bindings_loaded_ = false;
        capture_.active = false;
    }
    panel_ = true;
    focus_first_ = true;
    dirty_ = true;
}

void MenuUi::open_quit_modal() {
    panel_ = false;
    quit_only_ = true;
    modal_open_ = true;
    modal_ = {"QUIT GAME?", "Any unsaved progress will be lost.", "", true, false};
    want_focus_ = "modal-cancel";
    dirty_ = true;
}

void MenuUi::close_panel() {
    clear_ra_password();
    if (modal_open_ && modal_.confirm_quit) {
        modal_open_ = false;
        dirty_ = true;
    }
    if (mode_ == Mode::InGame) {
        if (host_.close_panel)
            host_.close_panel();
        return;
    }
    panel_ = false;
    want_focus_ = panel_from_.empty() ? std::string("l-start") : panel_from_;
    dirty_ = true;
}

// ---- disc -----------------------------------------------------------------------------------------

void MenuUi::start_verify(bool sync) {
    const std::string path = cfg_.settings->get("disc");
    if (path.empty()) {
        disc_ = DiscCheck{};
        verifying_ = false;
        return;
    }
    const std::string expected = game_ok_ ? game_.sha1_1st_read : std::string();
    const auto p = std::filesystem::u8path(path);
    if (sync) {
        disc_ = verify_disc(p, expected);
        verifying_ = false;
        return;
    }
    verifying_ = true;
    verify_ = std::async(std::launch::async, [p, expected] { return verify_disc(p, expected); });
}

void MenuUi::verify_now() {
    if (verifying_ && verify_.valid())
        verify_.wait();
    verifying_ = false;
    start_verify(true);
    dirty_ = true;
}

void MenuUi::disc_picked(const std::string& path) {
    dialog_open_ = false;
    dirty_ = true;
    if (path.empty())
        return;
    // Loading a disc is an action, not a setting: it is checked at once and, when it is the right
    // one, remembered at once. A wrong one is explained in a message and not kept.
    const std::string expected = game_ok_ ? game_.sha1_1st_read : std::string();
    const DiscCheck c = verify_disc(std::filesystem::u8path(path), expected);
    const std::string file = u8(std::filesystem::u8path(path).filename());
    if (disc_playable(c)) {
        disc_ = c;
        cfg_.settings->set("disc", path);
        if (!cfg_.settings->save())
            std::fprintf(stderr, "launcher: could not write %s\n",
                         u8(cfg_.settings->file()).c_str());
        std::printf("launcher: disc loaded: %s\n", path.c_str());
        want_focus_ = "l-start";
        return;
    }
    modal_open_ = true;
    if (c.status == DiscStatus::WrongRevision) {
        modal_ = {"Wrong release or revision",
                  file + " is a different release or revision of " + title() +
                      ". This port is built for one exact version and cannot run another.",
                  "disc&#160;&#160;" + esc(c.found_sha1) + "<br/>expected&#160;&#160;" +
                      esc(c.expected_sha1)};
    } else {
        modal_ = {"Cannot read this image",
                  file + ": " + (c.detail.empty() ? std::string("not a readable disc image") : c.detail) +
                      ". Choose a .cue, .gdi or .chd dump of your own disc.",
                  ""};
    }
    want_focus_ = "modal-ok";
    std::printf("launcher: disc refused: %s\n", modal_.title.c_str());
}

bool MenuUi::playable() const { return !verifying_ && disc_playable(disc_) && game_ok_; }

// ---- rows -------------------------------------------------------------------------------------------

std::string MenuUi::name_html(const std::string& key, const std::string& name, bool live) const {
    std::string s = esc(name);
    if (mode_ == Mode::InGame)
        s += live ? "<span class=\"badge badge-live\">LIVE</span>"
                  : "<span class=\"badge badge-restart\">RESTART</span>";
    (void)key;
    return s;
}

std::string MenuUi::row_cycle(const std::string& key, const std::string& name,
                              const std::string& value, const std::string& help, bool live) {
    const std::string id = "r-" + key;
    descs_[id] = {name, help, live};
    return "<div id=\"" + id + "\" class=\"prow focusable" + (draft_.pending(key) ? " pending" : "") +
           "\" act=\"cycle:" + key + "\"><div class=\"plabel\">" + name_html(key, name, live) +
           "</div><div class=\"pvalue\"><span class=\"chev\" act=\"prev:" + key +
           "\">\xE2\x80\xB9</span><span class=\"val\">" + esc(value) +
           "</span><span class=\"chev\" act=\"next:" + key +
           "\">\xE2\x80\xBA</span></div><span class=\"pend\"></span></div>";
}

std::string MenuUi::row_toggle(const std::string& key, const std::string& name, bool on,
                               const std::string& help, bool live) {
    const std::string id = "r-" + key;
    descs_[id] = {name, help, live};
    return "<div id=\"" + id + "\" class=\"prow focusable" + (draft_.pending(key) ? " pending" : "") +
           "\" act=\"toggle:" + key + "\"><div class=\"plabel\">" + name_html(key, name, live) +
           "</div><div class=\"pvalue\"><span class=\"switch-label\">" + (on ? "On" : "Off") +
           "</span><span class=\"switch" + (on ? " on" : "") +
           "\"><span class=\"knob\"></span></span></div><span class=\"pend\"></span></div>";
}

std::string MenuUi::row_radio(const std::string& key, const std::string& name,
                              const std::vector<Choice>& choices, const std::string& current,
                              const std::string& help, bool live,
                              const std::vector<bool>& enabled) {
    const std::string id = "r-" + key;
    descs_[id] = {name, help, live};
    std::string r = "<div id=\"" + id + "\" class=\"orow" +
                    (draft_.pending(key) ? " pending" : "") + "\"><div class=\"oname\">" +
                    name_html(key, name, live) + "<span class=\"pend\"></span></div><div "
                    "class=\"oopts\">";
    for (std::size_t i = 0; i < choices.size(); ++i) {
        const bool on = i >= enabled.size() || enabled[i];
        const bool sel = choices[i].value == current;
        r += "<div id=\"o-" + key + "-" + id_safe(choices[i].value) + "\" class=\"opt" +
             (sel ? " sel" : "") + (on ? " focusable" : " off") + "\" act=\"" +
             (on ? "set:" + key + "=" + choices[i].value : std::string()) + "\">" +
             esc(choices[i].label) + "</div>";
    }
    return r + "</div></div>";
}

std::string MenuUi::row_onoff(const std::string& key, const std::string& name, bool on,
                              const std::string& help, bool live) {
    return row_radio(key, name, {{"false", "Off"}, {"true", "On"}}, on ? "true" : "false", help,
                     live);
}

void MenuUi::select(const std::string& key, const std::string& value) {
    if (key == "texture_pack")
        toggle(key, value == "true" ? 1 : -1);
    else
        draft_.set(key, value);
    want_focus_ = "o-" + key + "-" + id_safe(value);
    dirty_ = true;
}

std::string MenuUi::row_slider(const std::string& key, const std::string& name, int percent,
                               const std::string& help, bool live) {
    const std::string id = "r-" + key;
    descs_[id] = {name, help, live};
    return "<div id=\"" + id + "\" class=\"prow focusable" + (draft_.pending(key) ? " pending" : "") +
           "\" act=\"slider:" + key + "\"><div class=\"plabel\">" + name_html(key, name, live) +
           "</div><div class=\"pvalue\"><div class=\"slider\" id=\"" + key +
           "-slider\"><div class=\"track\"><div class=\"fill\" style=\"width: " +
           std::to_string(percent) + "%;\"></div></div></div><span class=\"slider-val\">" +
           (percent == 0 ? std::string("Off") : std::to_string(percent) + " %") +
           "</span></div><span class=\"pend\"></span></div>";
}

std::string MenuUi::row_button(const std::string& id, const std::string& act,
                               const std::string& name, const std::string& button,
                               const std::string& help, bool enabled) {
    descs_[id] = {name, help, true};
    std::string r = "<div id=\"" + id + "\" class=\"prow" + (enabled ? " focusable" : " dim") +
                    "\" act=\"" + (enabled ? act : std::string()) + "\"><div class=\"plabel\">" +
                    esc(name) + "</div>";
    if (!button.empty())
        r += "<div class=\"pvalue\"><span class=\"inline-button\">" + esc(button) + "</span></div>";
    r += "<span class=\"pend\"></span></div>";
    return r;
}

bool MenuUi::draft_expanded() const {
    if (!cfg_.port || !cfg_.port->widescreen)
        return false;
    const std::string a = draft_.get("aspect", "expanded");
    return a != "original" && a != "4:3";
}

float MenuUi::draft_aspect() const {
    // Expanded follows the window; 16:9 stands for it in the resolution's description.
    return draft_expanded() ? std::min(16.0f / 9.0f, cfg_.port->max_aspect) : 4.0f / 3.0f;
}

bool MenuUi::tab_has_settings(int tab) const { return tab != kTabControls && tab != kTabPresets; }

// ---- pages ------------------------------------------------------------------------------------------

std::string MenuUi::page_launcher() const {
    std::string s = "<div id=\"backdrop\"><div class=\"band b0\"></div><div class=\"band "
                    "b1\"></div><div class=\"band b2\"></div><div class=\"band b3\"></div><div "
                    "class=\"band b4\"></div><div class=\"band b5\"></div><div class=\"band "
                    "b6\"></div><div class=\"band b7\"></div></div>";
    std::error_code ec;
    if (std::filesystem::exists(cfg_.exe_dir / "frontend" / "art.png", ec))
        s += "<img id=\"art\" src=\"art.png\"/>";
    std::string sub;
    if (game_ok_) {
        sub = game_.product;
        if (!game_.region.empty())
            sub += (sub.empty() ? "" : kDot) + game_.region;
    }
    const char* card_title = (cfg_.port && cfg_.port->theme.landing_card_title)
                                 ? cfg_.port->theme.landing_card_title
                                 : "FIELD LEDGER";
    const char* build_title = (cfg_.port && cfg_.port->theme.build_card_title)
                                  ? cfg_.port->theme.build_card_title
                                  : "BUILD LEDGER";
    const bool ready = playable();
    const bool skip_on = draft_.get_bool("skip_launcher", false);

    // The disc status line.
    std::string cls, text;
    const std::string shown = disc_.path.empty() ? cfg_.settings->get("disc") : disc_.path;
    const std::string file =
        shown.empty() ? std::string() : u8(std::filesystem::u8path(shown).filename());
    if (!game_ok_) {
        cls = "bad";
        text = std::string(kCross) + "  " + game_error_;
    } else if (verifying_) {
        text = "Checking disc" + std::string(kEllipsis);
    } else if (dialog_open_) {
        text = "Choose disc image" + std::string(kEllipsis);
    } else if (disc_playable(disc_)) {
        cls = "ok";
        text = (game_ok_ && !game_.product.empty() ? game_.product + " Verified" : file + " Verified");
    } else if (disc_.status == DiscStatus::None) {
        text = "Drop or select disc (.cue / .gdi / .chd)";
    } else {
        cls = "bad";
        text = std::string(kCross) + "  " +
               (disc_.status == DiscStatus::WrongRevision ? "Wrong release / revision"
                                                          : "Unreadable image");
    }

    // Top title banner.
    s += "<div id=\"l-hero-header\"><div id=\"l-title\">" + esc(title()) +
         "</div><div id=\"l-sub\">" + esc(sub) + "</div></div>";

    // Left diegetic menu card.
    s += "<div id=\"launcher\"><div id=\"l-card-title\">" + esc(card_title) +
         "</div><div id=\"l-disc\" class=\"" + cls + "\">" + esc(text) +
         "</div><div id=\"lmenu\">";
    s += std::string("<div id=\"l-start\" class=\"litem focusable\" act=\"") +
         (ready ? "start" : "load") + "\">" + (ready ? "Play" : "Install Disc") + "</div>";
    s += "<div id=\"l-options\" class=\"litem focusable\" act=\"panel:presets\">Options</div>";
    s += "<div id=\"l-quit\" class=\"litem focusable\" act=\"exit\">Quit</div></div>";
    s += std::string("<div id=\"l-skip-row\" class=\"lskip focusable\" act=\"toggle-skip-launcher\">"
                     "<span class=\"lskip-label\">Skip Launcher (hold Shift to open)</span>"
                     "<span class=\"lcheck") +
         (skip_on ? " on" : "") + "\">" + (skip_on ? kCheck : "") + "</span></div>";
    if (ready)
        s += "<div id=\"l-change\" class=\"focusable\" act=\"load\">Change disc" +
             std::string(kEllipsis) + "</div>";
    s += "<div id=\"l-disclaimer\">Clean-room PC recompilation. Supply your own legal " +
         esc(game_ok_ && !game_.product.empty() ? game_.product : std::string("Dreamcast")) +
         " disc dump. Zero copyrighted assets are bundled.</div></div>";

    // Bottom-right Build Ledger card.
    const int scale = std::clamp(draft_.get_int("scale", 2), 1, 8);
    const std::string aspect = draft_expanded() ? "16:9" : "4:3";
    int active_mods = 0;
    if (show_mods()) {
        for (const auto& m : list_mods(config_dir_ / "mods", draft_.get("mods")))
            if (m.enabled)
                ++active_mods;
    }
    s += "<div id=\"build-card\"><div id=\"bc-title\">" + esc(build_title) +
         "</div><div id=\"bc-line1\">" + esc(cfg_.version) + "  \xE2\x80\xA2  " +
         std::to_string(scale) + "x " + aspect + "  \xE2\x80\xA2  Vulkan</div>"
         "<div id=\"bc-line2\">Disc: " +
         (ready ? std::string("Ready") : std::string("Required")) +
         (show_mods() ? "  \xE2\x80\xA2  Mods Active: " + std::to_string(active_mods)
                      : std::string()) +
         "</div><div id=\"bc-line3\">Drop disc to re-verify  \xE2\x80\xA2  F1 in-game</div></div>";
    return s;
}

std::string MenuUi::tab_presets() {
    const bool ws = cfg_.port && cfg_.port->widescreen;
    const std::string active = detect_active_preset(draft_, ws);
    const char* in_use = (cfg_.port && cfg_.port->theme.stamp_in_use)
                             ? cfg_.port->theme.stamp_in_use
                             : "IN USE";
    const char* use_this = (cfg_.port && cfg_.port->theme.stamp_use_this)
                               ? cfg_.port->theme.stamp_use_this
                               : "USE THIS";
    std::string s = "<div class=\"psection\">VISUAL PRESETS</div>";
    for (const auto& p : visual_presets()) {
        const bool is_active = (active == p.id);
        const std::string id = std::string("preset-") + p.id;
        descs_[id] = {p.label, p.description, true};
        s += "<div id=\"" + id + "\" class=\"preset-row focusable" +
             (is_active ? " active" : "") + "\" act=\"apply-preset:" + p.id +
             "\"><div class=\"preset-info\"><div class=\"preset-title\">" + esc(p.label) +
             "</div><div class=\"preset-sub\">" + esc(p.summary) + "</div></div>" +
             "<span class=\"stamp" + (is_active ? " in-use" : "") + "\">" +
             esc(is_active ? in_use : use_this) + "</span></div>";
    }
    if (active.empty())
        s += "<div class=\"pnote\">Current configuration is Custom (modified manually).</div>";
    return s;
}

std::string MenuUi::tab_display() {
    const bool ws = cfg_.port && cfg_.port->widescreen;
    const bool anam = cfg_.port && cfg_.port->widescreen_anamorphic;
    const std::string def_lat =
        (cfg_.port && cfg_.port->default_latency) ? cfg_.port->default_latency : "standard";
    std::string s;
    const int scale = std::clamp(draft_.get_int("scale", 2), 1, 8);
    std::vector<Choice> scales;
    for (int i = 1; i <= 8; ++i)
        scales.push_back({std::to_string(i), i == 1 ? std::string("1x (480p)") : std::to_string(i) + "x"});
    s += row_radio("scale", "Internal Resolution", scales, std::to_string(scale),
                   "Draws the 3D scene at a multiple of the console's 640\xC3\x97" "480. Higher is "
                   "sharper and needs a faster GPU.<br/><br/>Now: " +
                       esc(scale_label(scale, draft_aspect(), anam)) +
                       (draft_expanded() ? " at 16:9; width follows the window" : ""),
                   true);
    s += row_radio("aspect", "Aspect Ratio", {{"original", "Original (4:3)"}, {"expanded", "Expanded"}},
                   ws && draft_expanded() ? "expanded" : "original",
                   ws ? "<b>Original (4:3)</b> preserves console framing with pillarbox bars.<br/><br/>"
                        "<b>Expanded</b> widens the 3D view to fill the window without stretching."
                      : "This port renders at the original 4:3 aspect ratio.",
                   true, {true, ws});
    s += row_radio("fullscreen", "Window Mode", {{"false", "Windowed"}, {"true", "Fullscreen"}},
                   draft_.get_bool("fullscreen", false) ? "true" : "false",
                   "Borderless fullscreen on the active display. Alt+Enter toggles anytime.",
                   true);
#ifdef _WIN32
    s += row_radio("latency", "Presentation Latency", {{"standard", "Standard"}, {"low", "Low (DXGI)"}},
                   draft_.get("latency", def_lat) == "low" ? "low" : "standard",
                   "<b>Standard</b> presents through the Vulkan swapchain queue.<br/><br/>"
                   "<b>Low (DXGI)</b> presents via DXGI flip-model on Windows (~13 ms lower latency, "
                   "also eliminates windowed DWM choppiness).",
                   false);
#endif
    return s;
}

std::string MenuUi::tab_interface() {
    std::string s;
    s += row_onoff("show_fps", "Minimal FPS Badge", draft_.get_bool("show_fps", false),
                   "Displays a sleek top-left <b>60 FPS</b> pill with zero CPU readback and "
                   "zero color shifting. Toggle anytime with <b>F10</b>.",
                   true);
    if (cfg_.port && cfg_.port->hud.enabled && cfg_.port->hud.allow_edges) {
        const bool wide = draft_expanded();
        s += row_radio("hud_layout", "HUD Layout",
                       {{"center", "Original (4:3)"}, {"edges", "Expanded"}},
                       draft_.get("hud_layout", "edges") == "center" ? "center" : "edges",
                       "<b>Original (4:3)</b> keeps HUD inside the centered 4:3 safe area.<br/><br/>"
                       "<b>Expanded</b> anchors elements to widescreen edges without stretching.",
                       true, {wide, wide});
    }
    if (cfg_.port && cfg_.port->language_option) {
        const std::string cur = draft_.get("language", "en");
        const std::string norm =
            (cur == "jp" || cur == "ja" || cur == "japanese") ? "jp" : "en";
        s += row_radio("language", "Language",
                       {{"en", "English"}, {"jp", "Japanese (Original)"}},
                       norm,
                       "<b>English</b> applies the built-in clean-room English translation.<br/><br/>"
                       "<b>Japanese (Original)</b> uses original disc text and UI.",
                       false);
    }
    s += row_button("r-about", "readme", "About", "Read me", kAboutText);
    return s;
}

std::string MenuUi::tab_general() {
    std::string s;
    if (!cfg_.port || cfg_.port->has_rumble) {
        s += row_slider("rumble", "Rumble strength", std::clamp(draft_.get_int("rumble", 100), 0, 100),
                        "How strongly controllers with motors vibrate when the game asks for it. 0 % "
                        "turns rumble off.",
                        true);
    }
    if (cfg_.port && cfg_.port->independent_aim) {
        if (cfg_.port->vertical_camera_option) {
            s += row_onoff("vertical_camera", "Vertical camera",
                           draft_.get_bool("vertical_camera", false),
                           "Allows vertical look with the right analogue stick and mouse. Off "
                           "locks the view to horizontal turning only.",
                           true);
        }
        if (!cfg_.port->vertical_camera_option || draft_.get_bool("vertical_camera", false)) {
            s += row_onoff("invert_y", "Invert Y-axis", draft_.get_bool("invert_y", false),
                           "Reverses vertical camera look for the right analogue stick and mouse "
                           "view (pushing up looks down, pulling down looks up).",
                           true);
        }
    }
    if (cfg_.port && cfg_.port->camera_zoom) {
        const std::string cur = draft_.get("camera_zoom", "default");
        const std::string norm = (cur == "close" || cur == "far" || cur == "wide") ? cur : "default";
        s += row_radio("camera_zoom", "Camera zoom",
                       {{"close", "Close"}, {"default", "Default"}, {"far", "Far"}, {"wide", "Wide"}},
                       norm,
                       "Scales third-person camera distance around your character "
                       "(<b>Close</b> 0.80&times;, <b>Default</b> 1.00&times;, <b>Far</b> 1.25&times;, "
                       "<b>Wide</b> 1.50&times;). Applied before arena wall collision so zooming out "
                       "stays inside tight stages.<br/><br/>Press <b>V</b> or <b>R3</b> (Right Stick "
                       "click) in game to cycle presets live.",
                       true);
    }
    if (cfg_.port && cfg_.port->unlock_all_characters) {
        s += row_onoff("unlock_all_characters", "Unlock all characters",
                       draft_.get_bool("unlock_all_characters", false),
                       "Unlocks the full playable roster in live RAM immediately without "
                       "modifying your VMU save file. Turning this back <b>Off</b> restores your "
                       "real VMU progression.",
                       true);
    }
    if (cfg_.port && cfg_.port->language_option) {
        const std::string cur = draft_.get("language", "en");
        const std::string norm =
            (cur == "jp" || cur == "ja" || cur == "japanese") ? "jp" : "en";
        s += row_radio("language", "Language",
                       {{"en", "English"}, {"jp", "Japanese (Original)"}},
                       norm,
                       "<b>English</b> applies the built-in clean-room English translation "
                       "(menus, UI plates, and text).<br/><br/>"
                       "<b>Japanese (Original)</b> uses the untouched original Japanese text and "
                       "UI from your disc.<br/><br/>Custom packs in <b>mods/</b> or "
                       "<b>textures/</b> always take priority. Takes effect on next start.",
                       false);
    }
    if (cfg_.port && cfg_.port->allow_interpolation) {
        s += row_radio("fps", "Frame Rate", fps_choices(true),
                       clamp_fps(draft_.get("fps", (cfg_.port && cfg_.port->default_fps)
                                                       ? cfg_.port->default_fps
                                                       : "60"),
                                 true),
                       "<b>Native (Recommended)</b> keeps the console's own frames with zero "
                       "strip flicker.<br/><b>Auto / 120 FPS (Experimental, may flicker)</b> "
                       "blends intermediate frames on high-Hz panels.",
                       false);
    } else {
        s += row_radio("fps", "Frame Rate", fps_choices(false), "60",
                       "Runs at the game's native frame pacing with zero forced interpolation "
                       "artifacts.",
                       false);
    }
    const std::string def_ft =
        (cfg_.port && cfg_.port->default_frame_timing) ? cfg_.port->default_frame_timing : "display";
    s += row_radio("frame_timing", "Frame Timing",
                   {{"display", "Match display"}, {"exact", "Exact 59.94 Hz"}},
                   draft_.get("frame_timing", def_ft) == "exact" ? "exact" : "display",
                   "<b>Match display</b> paces at your monitor's refresh when within 0.5% of "
                   "59.94 Hz.<br/><br/><b>Exact 59.94 Hz</b> keeps strict console timing "
                   "(recommended if high-Hz or VRR monitors cause audio crackle).",
                   false);
    if (cfg_.port && cfg_.port->has_rtc_controls) {
        const auto& hc = dream::host::host_controls();
        const bool seeded = (mode_ == Mode::InGame && hc.rtc_is_seeded && hc.rtc_is_seeded());
        descs_["r-rtc-now"] = {
            "Dreamcast clock",
            seeded ? "Locked by <b>--rtc-seed</b> for this run. Remove <b>--rtc-seed</b> to sync "
                     "with your PC clock and advance time."
                   : "The live date and time Seaman reads from the Dreamcast AICA RTC. Changes are "
                     "saved to <b>settings.ini</b> as <b>rtc_offset_seconds</b>.",
            true};
        s += "<div class=\"psection\">Clock &amp; Time</div>";
        s += "<div id=\"r-rtc-now\" class=\"prow rtc-row\"><div class=\"plabel\">Dreamcast time"
             "</div><div class=\"pvalue\"><span class=\"rtc-clock\" id=\"rtc-clock-val\">" +
             esc(rtc_clock_text()) + "</span><span class=\"rtc-off\" id=\"rtc-off-val\">" +
             esc(rtc_offset_text()) + "</span></div><span class=\"pend\"></span></div>";
        descs_["r-rtc-jumps"] = {
            "Advance time",
            "Jumps the Dreamcast clock forward immediately (and persists the offset). Rolling the "
            "clock <b>backwards</b> with Reset can trigger Seaman's time-tampering reaction.",
            true};
        s += "<div id=\"r-rtc-jumps\" class=\"orow\"><div class=\"oname\">Time advance</div>"
             "<div class=\"oopts\">";
        const std::pair<const char*, const char*> jumps[] = {
            {"3600", "+1h"}, {"21600", "+6h"}, {"43200", "+12h"}, {"86400", "+24h"}};
        for (const auto& [sec, lbl] : jumps) {
            s += std::string("<div id=\"rtc-j-") + sec + "\" class=\"opt" +
                 (seeded ? " off" : " focusable") + "\" act=\"" +
                 (seeded ? std::string() : std::string("rtc-add:") + sec) + "\">" + lbl + "</div>";
        }
        s += std::string("<div id=\"rtc-reset\" class=\"opt rtc-reset") +
             (seeded ? " off" : " focusable") + "\" act=\"" +
             (seeded ? std::string() : std::string("rtc-ask-reset")) +
             "\">Real Time</div></div></div>";
    }
    return s;
}

std::string MenuUi::tab_controls() {
    if (!bindings_loaded_)
        load_bindings();
    return ctl_view_ == 0 ? controls_cards() : controls_mappings();
}

std::string MenuUi::controls_cards() {
    const unsigned players =
        std::clamp(cfg_.port ? cfg_.port->players : 4u, 1u, 4u);
    std::string s = "<div id=\"ccards\">";
    for (unsigned p = 0; p < players; ++p) {
        const bool pad = p < pads_.size();
        const bool usable = p == 0 || pad;
        std::string icon = utf8(pad || p > 0 ? kDeviceGamepad : kDeviceKeyboard);
        std::string dev = pad ? pads_[p] : (p == 0 ? std::string("Keyboard") : "No controller");
        std::string dev2 = p == 0 && pad ? "+ Keyboard" : (p == 0 ? "Connect a controller at any time" : "");
        s += "<div class=\"ccard-wrap\"><div class=\"ccard-label\">Player " + std::to_string(p + 1) +
             "</div><div class=\"ccard" + std::string(usable ? "" : " empty") +
             "\"><div class=\"cicon\">" + icon + "</div><div class=\"cdev\">" + esc(dev) +
             "</div><div class=\"cdev2\">" + esc(dev2) + "</div></div>";
        const std::string id = "c-edit-" + std::to_string(p);
        s += "<div id=\"" + id + "\" class=\"button secondary" +
             std::string(usable ? " focusable" : " off") + "\" act=\"" +
             (usable ? "ctl-edit:" + std::to_string(p) : std::string()) +
             "\">Edit Profile</div></div>";
    }
    s += "</div><div class=\"cnote\">Controllers play in the order they are connected; the "
         "keyboard plays as player 1. Every controller uses the controller profile.</div>";
    return s;
}

std::string MenuUi::controls_mappings() {
    const bool kb = ctl_device_ == 0;
    std::string s = "<div class=\"chead\">";
    if (capture_.active)
        s += std::string("<div class=\"ctitle rec\">") +
             (kb ? "Press a key or mouse button for " : "Press a button or move a stick for ") +
             ctl_label(capture_.control) + "</div><div class=\"pspacer\"></div><div "
             "class=\"chint\">" + (kb ? "Esc cancels" : "Select or Esc cancels") + "</div>";
    else
        s += std::string("<div class=\"ctitle\">Editing: ") +
             (kb ? "Keyboard &amp; Mouse profile" : "Controller profile") +
             "</div><div class=\"pspacer\"></div><div id=\"c-back\" class=\"button "
             "focusable\" act=\"ctl-back\">Go back</div>";
    s += "</div>";
    if (kb) {
        const bool indep = cfg_.port && cfg_.port->independent_aim;
        const bool custom_wasd = cfg_.port && cfg_.port->wasd_mouse_preset != nullptr;
        const bool turret_aim = indep && !custom_wasd;
        descs_["r-mouse-aim"] = {
            "Mouse aim",
            turret_aim
                ? "When <b>On</b>, moving the mouse rotates the turret independently of chassis "
                  "steering (Right Stick also aims the turret on a controller). Press <b>Alt+M</b> "
                  "in game to toggle mouse capture (menus release it automatically)."
                : indep
                      ? "When <b>On</b>, moving the mouse smoothly rotates the camera and aim "
                        "independently of movement (Right Stick also aims on a controller). Press "
                        "<b>Alt+M</b> in game to toggle mouse capture (menus release it "
                        "automatically)."
                      : "When <b>On</b>, moving the mouse steers the Dreamcast analogue stick. Press "
                        "<b>Alt+M</b> in game to toggle mouse capture on or off (menus release it "
                        "automatically).",
            true};
        s += "<div id=\"r-mouse-aim\" class=\"orow\"><div class=\"oname\">Mouse aim</div>"
             "<div class=\"oopts\">";
        s += std::string("<div id=\"o-mouse-aim-0\" class=\"opt") +
             (!bindings_.mouse_aim ? " sel" : "") +
             " focusable\" act=\"ctl-mouse-aim:0\">Off</div>";
        s += std::string("<div id=\"o-mouse-aim-1\" class=\"opt") +
             (bindings_.mouse_aim ? " sel" : "") +
             " focusable\" act=\"ctl-mouse-aim:1\">On</div>";
        s += "</div></div>";

        const int sens = std::clamp(bindings_.mouse_sensitivity, 1, 100);
        const int nearest = sens <= 37 ? 25 : sens <= 62 ? 50 : sens <= 87 ? 75 : 100;
        descs_["r-mouse-sens"] = {
            "Mouse sensitivity",
            turret_aim ? "How quickly mouse movement rotates the turret when <b>Mouse aim</b> is enabled."
                       : indep ? "How quickly mouse movement rotates aim when <b>Mouse aim</b> is enabled."
                               : "How quickly mouse movement turns or steers when <b>Mouse aim</b> is enabled.",
            true};
        s += "<div id=\"r-mouse-sens\" class=\"orow\"><div class=\"oname\">Mouse sensitivity</div>"
             "<div class=\"oopts\">";
        for (int pct : {25, 50, 75, 100}) {
            const std::string p = std::to_string(pct);
            s += "<div id=\"o-mouse-sens-" + p + "\" class=\"opt" +
                 (nearest == pct ? " sel" : "") + " focusable\" act=\"ctl-mouse-sens:" + p +
                 "\">" + p + "%</div>";
        }
        s += "</div></div>";
    }
    if (cfg_.port && cfg_.port->independent_aim) {
        const bool vert_on =
            !cfg_.port->vertical_camera_option || cfg_.settings->get_bool("vertical_camera", false);
        if (cfg_.port->vertical_camera_option) {
            descs_["r-vertical-cam"] = {
                "Vertical camera",
                "Allows vertical look with the right analogue stick and mouse. Off locks the view "
                "to horizontal turning only.",
                true};
            s += "<div id=\"r-vertical-cam\" class=\"orow\"><div class=\"oname\">Vertical camera"
                 "</div><div class=\"oopts\">";
            s += std::string("<div id=\"o-vertical-cam-0\" class=\"opt") +
                 (!vert_on ? " sel" : "") +
                 " focusable\" act=\"ctl-vertical-cam:0\">Off</div>";
            s += std::string("<div id=\"o-vertical-cam-1\" class=\"opt") +
                 (vert_on ? " sel" : "") +
                 " focusable\" act=\"ctl-vertical-cam:1\">On</div>";
            s += "</div></div>";
        }
        if (vert_on) {
            const bool inv_y = cfg_.settings->get_bool("invert_y", false);
            descs_["r-invert-y"] = {
                "Invert Y-axis",
                "Reverses vertical camera look for the right analogue stick and mouse view "
                "(pushing up looks down, pulling down looks up).",
                true};
            s += "<div id=\"r-invert-y\" class=\"orow\"><div class=\"oname\">Invert Y-axis</div>"
                 "<div class=\"oopts\">";
            s += std::string("<div id=\"o-invert-y-0\" class=\"opt") +
                 (!inv_y ? " sel" : "") +
                 " focusable\" act=\"ctl-invert-y:0\">Off</div>";
            s += std::string("<div id=\"o-invert-y-1\" class=\"opt") +
                 (inv_y ? " sel" : "") +
                 " focusable\" act=\"ctl-invert-y:1\">On</div>";
            s += "</div></div>";
        }
    }
    const auto& dev = editing();
    const std::string how =
        kb ? "Click a box, or press Enter on it, then press the key or mouse button to use. Escape cancels."
           : "Click a box, or press " + glyph(kGlyphA) +
                 " on it, then press the button or move the stick to use. Select or Escape "
                 "cancels.";
    const std::string who = kb ? "The keyboard &amp; mouse play as player 1, together with the first "
                                 "controller."
                               : "Every controller uses this profile; controller 1 plays as "
                                 "player 1, controller 2 as player 2.";
    for (const auto& r : kCtlRows) {
        const unsigned i = static_cast<unsigned>(r.c);
        const std::string key = id_safe(dream::render::pad_control_key(r.c));
        const std::string row = "b-" + key;
        descs_[row] = {r.label,
                       std::string("Two boxes: either binding works.<br/><br/>") + how +
                           "<br/><br/>" + glyph(utf8(kIconCross).c_str()) +
                           " clears both.<br/><br/>" + who,
                       true};
        s += "<div id=\"" + row + "\" class=\"crow\"><div class=\"clabel\">" + r.label +
             "</div><div class=\"cslots\">";
        for (unsigned slot = 0; slot < dream::render::kBindingSlots; ++slot) {
            const auto& b = dev.slot(r.c, slot);
            const bool rec = capture_.active && capture_.control == i && capture_.slot == slot;
            std::string inner;
            if (rec)
                inner = "<span class=\"brec\"></span>";
            else if (b.bound()) {
                const std::string g = binding_glyph(b);
                inner = g.empty() ? "<span class=\"btext\">" + esc(b.label()) + "</span>"
                                  : "<span class=\"bglyph\">" + g + "</span>";
            }
            s += "<div id=\"s-" + key + "-" + std::to_string(slot) + "\" class=\"cslot focusable" +
                 (rec ? " rec" : "") + "\" act=\"bind:" + std::to_string(i) + ":" +
                 std::to_string(slot) + "\">" + inner + "</div>";
        }
        s += "<div id=\"t-" + key + "\" class=\"ctrash focusable\" act=\"ctl-clear:" +
             std::to_string(i) + "\">" + utf8(kIconCross) + "</div></div></div>";
    }
    return s;
}

std::string MenuUi::controls_footer() {
    const bool kb = ctl_device_ == 0;
    descs_["c-dev"] = {"Controller / keyboard",
                       "Which profile you are editing. Both are live at once: the keyboard "
                       "still works with a controller plugged in.",
                       true};
    const bool indep = cfg_.port && cfg_.port->independent_aim;
    const bool custom_wasd = cfg_.port && cfg_.port->wasd_mouse_preset != nullptr;
    descs_["c-wasd-mouse"] = {
        "WASD + Mouse preset",
        custom_wasd
            ? "Sets WASD movement, independent mouse aim, Left Click to attack/fire (X), "
              "Space to jump (A), Right Click camera/lock-off (L), Shift (B), Q (Y), and E (R)."
            : indep
                  ? "Sets WASD movement, Arrows D-Pad, LMB (A) / RMB (B), Space / Shift alt, Z / C "
                    "triggers, E (X), Q (Y), and independent mouse turret aim."
                  : "Sets WASD movement, Arrows D-Pad, LMB (A) / RMB (B), Space / Shift alt, Z / C "
                    "triggers, E (X), Q (Y), and mouse aim on.",
        true};
    descs_["c-reset"] = {"Reset to defaults",
                         std::string("Puts every binding in the ") +
                             (kb ? "keyboard &amp; mouse" : "controller") +
                             " profile back to the original layout.",
                         true};
    std::string out =
        std::string("<div id=\"c-dev\" class=\"ctoggle focusable\" act=\"ctl-device\"><span "
                    "class=\"tg") +
        (kb ? "" : " on") + "\">" + utf8(kDeviceGamepad) + "</span><span class=\"tg" +
        (kb ? " on" : "") + "\">" + utf8(kDeviceKeyboard) + "</span></div>";
    if (kb)
        out += "<div id=\"c-wasd-mouse\" class=\"button secondary focusable\" "
               "act=\"ctl-wasd-mouse\">WASD + Mouse</div>";
    out += "<div id=\"c-reset\" class=\"button warning focusable\" "
           "act=\"ctl-reset\">Reset to defaults</div>";
    return out;
}

dream::render::DeviceBindings& MenuUi::editing() {
    return ctl_device_ == 0 ? bindings_.keyboard : bindings_.gamepad;
}

void MenuUi::load_bindings() {
    std::string path = host_.bindings_path ? host_.bindings_path() : std::string();
    if (path.empty())
        path = dream::render::vk::default_bindings_path();
    bindings_ = dream::render::Bindings::defaults();
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (in) {
        std::stringstream ss;
        ss << in.rdbuf();
        bindings_ = dream::render::Bindings::from_text(ss.str());
    }
    bindings_loaded_ = true;
}

void MenuUi::save_bindings() {
    std::string path = host_.bindings_path ? host_.bindings_path() : std::string();
    if (path.empty())
        path = dream::render::vk::default_bindings_path();
    const std::string text = bindings_.to_text();
    std::ofstream out(std::filesystem::u8path(path), std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        std::fprintf(stderr, "controls: cannot write %s\n", path.c_str());
        return;
    }
    out.close();
    std::printf("controls: saved %s\n", path.c_str());
    if (host_.bindings_changed)
        host_.bindings_changed();
}

void MenuUi::finish_capture(const dream::render::Binding* b) {
    const unsigned control = capture_.control, slot = capture_.slot;
    capture_.active = false;
    dirty_ = true;
    want_focus_ = "s-" + id_safe(dream::render::pad_control_key(
                             static_cast<dream::render::PadControl>(control))) +
                  "-" + std::to_string(slot);
    if (!b) {
        std::printf("controls: capture cancelled\n");
        return;
    }
    editing().slot(static_cast<dream::render::PadControl>(control), slot) = *b;
    std::printf("controls: %s %s slot %u = %s\n", ctl_device_ == 0 ? "keyboard" : "controller",
                ctl_label(control), slot + 1, b->text().c_str());
    save_bindings();
}

// While a slot waits for input: the next key (keyboard profile) or button / stick direction
// (controller profile) becomes the binding. Escape, or a pad's Select, cancels. True: consumed.
bool MenuUi::capture_event(const SDL_Event& ev) {
    using dream::render::BindSource;
    const bool kb = ctl_device_ == 0;
    switch (ev.type) {
    case SDL_EVENT_KEY_DOWN: {
        if (ev.key.repeat)
            return true;
        if (ev.key.key == SDLK_ESCAPE) {
            finish_capture(nullptr);
            return true;
        }
        if (!kb)
            return true;
        const char* n = SDL_GetScancodeName(ev.key.scancode);
        if (!n || !*n)
            return true;
        const dream::render::Binding b{BindSource::Key, n, 1};
        finish_capture(&b);
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
            finish_capture(nullptr);
            return true;
        }
        if (kb)
            return true;
        const char* n =
            SDL_GetGamepadStringForButton(static_cast<SDL_GamepadButton>(ev.gbutton.button));
        if (!n || !*n)
            return true;
        const dream::render::Binding b{BindSource::Button, n, 1};
        finish_capture(&b);
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (kb || std::abs(static_cast<int>(ev.gaxis.value)) < 16384)
            return true;
        const char* n = SDL_GetGamepadStringForAxis(static_cast<SDL_GamepadAxis>(ev.gaxis.axis));
        if (!n || !*n)
            return true;
        const dream::render::Binding b{BindSource::Axis, n, ev.gaxis.value < 0 ? -1 : 1};
        finish_capture(&b);
        return true;
    }
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (kb) {
            const char* btn = nullptr;
            switch (ev.button.button) {
            case SDL_BUTTON_LEFT: btn = "left"; break;
            case SDL_BUTTON_RIGHT: btn = "right"; break;
            case SDL_BUTTON_MIDDLE: btn = "middle"; break;
            case SDL_BUTTON_X1: btn = "x1"; break;
            case SDL_BUTTON_X2: btn = "x2"; break;
            default: break;
            }
            if (!btn)
                return true;
            swallow_mouse_up_ = ev.button.button;
            const dream::render::Binding b{BindSource::MouseButton, btn, 1};
            finish_capture(&b);
            return true;
        }
        // On controller profile, a click elsewhere cancels; on another box it then starts that one.
        finish_capture(nullptr);
        return false;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return true;
    default:
        return false;
    }
}

std::string MenuUi::tab_graphics() {
    std::string s;
    if (cfg_.port && cfg_.port->outline_thickness_option) {
        const std::string raw = draft_.get("outline_thickness", "1");
        const std::string val = (raw == "2" || raw == "3") ? raw : "1";
        s += row_radio("outline_thickness", "Outline Thickness",
                       {{"1", "1x (Stock)"}, {"2", "2x"}, {"3", "3x"}}, val,
                       "Adjusts cel-shaded character ink outline extrusion.<br/><br/>"
                       "<b>1x (Stock)</b> keeps the console's original outline width.<br/>"
                       "<b>2x</b> / <b>3x</b> thicken outlines for high internal resolutions.",
                       true);
    }
    s += row_onoff("smaa", "SMAA Anti-Aliasing", draft_.get_bool("smaa", false),
                   "Post-process subpixel morphological anti-aliasing applied to the rendered "
                   "image. Smooths jagged edges with minimal blur and low GPU cost.",
                   true);
    s += row_radio("ssao", "Ambient Occlusion (SSAO)", ssao_choices(),
                   normalize_ssao(draft_.get("ssao", "off")),
                   "Screen-space ambient occlusion from the depth buffer. Adds contact shading in "
                   "creases and corners.<br/><br/><b>Off</b>: zero cost.<br/><b>Light</b>: subtle "
                   "baseline.<br/><b>Medium</b>: richer depth.<br/><b>High</b>: strong cinematic "
                   "shading.",
                   true);
    s += row_onoff("hd_ui_upscale", "HD UI Texture Upscaling",
                   draft_.get_bool("hd_ui_upscale", false),
                   "Upscales crisp 2D UI and HUD textures at runtime so menus and overlays stay "
                   "sharp at high internal resolutions. Increases VRAM usage and initial load "
                   "work.",
                   true);
    return s;
}

std::string MenuUi::tab_sound() {
    std::string s = row_slider("volume", "Master volume",
                               std::clamp(draft_.get_int("volume", 100), 0, 100),
                               "The level of everything the game plays.", true);
    s += row_radio("clip", "Loud sounds", {{"hard", "Original"}, {"soft", "Softened"}},
                   draft_.get("clip", "hard"),
                   "<b>Original</b> is the console's own output: its mix is loud, and the loudest "
                   "hits clip, which you hear as crackle.<br/><br/><b>Softened</b> rounds those "
                   "peaks off smoothly instead. Everything below them is unchanged.",
                   true);
    if (cfg_.port && cfg_.port->has_microphone) {
        if (!mic_devices_loaded_)
            refresh_mic_devices();
        s += "<div class=\"psection\">Microphone</div>";
        const std::string cur_dev = draft_.get("mic_device");
        const std::string shown_dev = cur_dev.empty() ? std::string("System default") : cur_dev;
        s += row_cycle("mic_device", "Input device", shown_dev,
                       "PC recording device mapped to the Dreamcast microphone in Port A, Socket 2.",
                       true);
        const int gain = std::clamp(draft_.get_int("mic_gain", 100), 0, 200);
        const std::string gid = "r-mic_gain";
        descs_[gid] = {"Input gain",
                       "Microphone sensitivity multiplier (0 % to 200 %). Default is 100 %.", true};
        s += "<div id=\"" + gid + "\" class=\"prow focusable" +
             (draft_.pending("mic_gain") ? " pending" : "") +
             "\" act=\"slider200:mic_gain\"><div class=\"plabel\">" +
             name_html("mic_gain", "Input gain", true) +
             "</div><div class=\"pvalue\"><div class=\"slider\" id=\"mic_gain-slider\">"
             "<div class=\"track\"><div class=\"fill\" style=\"width: " +
             std::to_string(gain / 2) + "%;\"></div></div></div><span class=\"slider-val\">" +
             (gain == 0 ? std::string("Off") : std::to_string(gain) + " %") +
             "</span></div><span class=\"pend\"></span></div>";
        s += row_radio("mic_mode", "Capture mode",
                       {{"always_on", "Always On"}, {"ptt", "Push-to-Talk"}},
                       draft_.get("mic_mode", "always_on") == "ptt" ? "ptt" : "always_on",
                       "<b>Always On</b> streams your mic continuously when the game listens.<br/>"
                       "<b>Push-to-Talk</b> only sends audio while holding the PTT key.",
                       true);
        s += row_toggle("mic_muted", "Mute microphone", draft_.get_bool("mic_muted", false),
                        "Silences the microphone input sent to the game.", true);
        const std::string ptt = draft_.get("mic_ptt_key", "V");
        s += row_button("r-mic-ptt", "mic-ptt-bind", "Push-to-talk key",
                        ptt_capture_ ? "Press a key..." : (ptt.empty() ? "V" : ptt),
                        "Key held to talk when Capture mode is <b>Push-to-Talk</b>. Click or "
                        "press Enter, then press any key (Escape cancels).",
                        true);
        if (mode_ == Mode::InGame) {
            const auto& hc = dream::host::host_controls();
            const float lvl = hc.mic_level ? std::clamp(hc.mic_level(), 0.0f, 1.0f) : 0.0f;
            const int pct = static_cast<int>(lvl * 100.0f + 0.5f);
            descs_["r-mic-meter"] = {
                "Live input level",
                "Real-time microphone RMS level after gain and mute/PTT gating.", true};
            s += "<div id=\"r-mic-meter\" class=\"prow rtc-row\"><div class=\"plabel\">Input level"
                 "</div><div class=\"pvalue\"><div class=\"mic-meter\"><div class=\"mic-meter-fill\""
                 " id=\"mic-meter-fill\" style=\"width: " +
                 std::to_string(pct) + "%;\"></div></div><span class=\"slider-val\" "
                 "id=\"mic-meter-val\">" +
                 std::to_string(pct) + " %</span></div><span class=\"pend\"></span></div>";
        }
    }
    return s;
}

std::string MenuUi::tab_mods() {
    std::string s;
    const std::string pack = draft_.get("texture_pack");
    const auto dir = texture_pack_dir(pack, config_dir_);
    s += row_onoff("texture_pack", "Texture pack", texture_pack_on(pack),
                    "Replaces the game's textures with the PNG files in<br/>" + esc(u8(dir)), false);
    s += row_button("r-opentex", "open-textures", "Open texture folder", "Open",
                    "Opens " + esc(u8(dir)) + " (created if missing). Put a pack's files there.");
    s += row_onoff("dump_textures", "Dump textures", draft_.get_bool("dump_textures", false),
                    "For pack authors: writes every new texture the game uses to<br/>" +
                        esc(u8(config_dir_ / "texture_dump")),
                    false);
    s += "<div class=\"psection\">Mods</div>";
    const auto mods_dir = config_dir_ / "mods";
    const auto mods = list_mods(mods_dir, draft_.get("mods"));
    const std::string mod_help =
        "Each folder in the mods folder mirrors the disc's files and replaces the files it "
        "contains. Enabled mods load top to bottom; the first one providing a file wins. Use "
        "\xE2\x96\xB2 \xE2\x96\xBC to change the order.";
    int order = 0;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        const auto& m = mods[i];
        const std::string id = id_safe(m.name);
        const bool can_up = m.enabled && i > 0;
        const bool can_down = m.enabled && i + 1 < mods.size() && mods[i + 1].enabled;
        descs_["m-" + id] = {m.name, mod_help, false};
        s += "<div class=\"mod-row\"><span class=\"mod-order\">" +
             (m.enabled ? std::to_string(++order) : std::string()) + "</span>";
        s += "<div id=\"m-" + id + "\" class=\"prow focusable" +
             std::string(draft_.pending("mods") ? " pending" : "") + "\" act=\"mod:" + esc(m.name) +
             "\"><div class=\"plabel\">" + name_html("mods", m.name, false) +
             "</div><div class=\"pvalue\"><span class=\"switch-label\">" +
             (m.enabled ? "On" : "Off") + "</span><span class=\"switch" + (m.enabled ? " on" : "") +
             "\"><span class=\"knob\"></span></span></div></div>";
        s += "<div id=\"mu-" + id + "\" class=\"mini" + std::string(can_up ? " focusable" : " off") +
             "\" act=\"" + (can_up ? "modup:" + esc(m.name) : std::string()) +
             "\">\xE2\x96\xB2</div>";
        s += "<div id=\"md-" + id + "\" class=\"mini" +
             std::string(can_down ? " focusable" : " off") + "\" act=\"" +
             (can_down ? "moddown:" + esc(m.name) : std::string()) + "\">\xE2\x96\xBC</div></div>";
    }
    if (mods.empty())
        s += "<div class=\"pnote\">No mods installed.</div>";
    if (mode_ == Mode::Pregame)
        s += row_button("r-installzip", "install-mod-zip", "Install from ZIP", "Choose ZIP",
                        "Extracts a mod archive (*.zip) safely into<br/>" + esc(u8(mods_dir)) +
                            " and enables it in your load order.");
    s += row_button("r-openmods", "open-mods", "Open mods folder", "Open",
                    "Opens " + esc(u8(mods_dir)) + " (created if missing). Add each mod as a "
                    "folder there.<br/><br/>" + mod_help);
    return s;
}

void MenuUi::clear_ra_password() {
    volatile char* p = ra_pass_.data();
    for (std::size_t i = 0; i < ra_pass_.size(); ++i) p[i] = 0;
    ra_pass_.clear();
}

void MenuUi::sync_ra_inputs_from_dom() {
    if (!doc_)
        return;
    if (auto* el = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ra-user")))
        ra_user_ = el->GetValue();
    if (auto* el = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ra-pass")))
        ra_pass_ = el->GetValue();
}

std::string MenuUi::ra_status_digest() const {
    const auto snap = ra::snapshot();
    return std::to_string(static_cast<int>(snap.status)) + "|" + snap.user + "|" +
           snap.game_title + "|" + snap.disc_hash + "|" + snap.last_error + "|" +
           std::to_string(snap.unlocked_count) + "/" + std::to_string(snap.total_count) + "|" +
           std::to_string(snap.points_earned) + "/" + std::to_string(snap.points_total);
}

std::string MenuUi::tab_achievements() {
    const auto snap = ra::snapshot();
    const bool enabled_ui = draft_.get_bool("retroachievements", false);
    std::string s = row_onoff(
        "retroachievements", "RetroAchievements (Casual)", enabled_ui,
        "Optional casual-mode (softcore) achievements via <b>RetroAchievements.org</b>.<br/><br/>"
        "<b>Off</b> performs zero network activity and adds zero frame overhead.<br/><br/>"
        "Hardcore mode is permanently disabled on recomp ports. Your password is never saved to "
        "<b>settings.ini</b>.",
        true);

    if (!snap.available) {
        s += "<div class=\"ra-card ra-error\">RetroAchievements support was not compiled into "
             "this build.</div>";
        s += "<div class=\"ra-credit\">Powered by RetroAchievements (retroachievements.org)</div>";
        return s;
    }

    std::string dot_cls;
    std::string status_text;
    std::string status_meta;
    if (!enabled_ui) {
        status_text = "Disabled";
        status_meta = "No network traffic or memory scanning while off.";
    } else {
        switch (snap.status) {
        case ra::Status::Off:
            status_text = "Ready to sign in (Casual / Softcore)";
            status_meta = "Click Apply or Sign In to connect to retroachievements.org.";
            break;
        case ra::Status::SignedOut:
            status_text = "Signed out";
            status_meta = "Sign in with your RetroAchievements account to load this game's set.";
            break;
        case ra::Status::SigningIn:
            dot_cls = "ok";
            status_text = "Signing in" + std::string(kEllipsis);
            break;
        case ra::Status::SignedIn:
            dot_cls = "ok";
            status_text = "Signed in as " + snap.user;
            status_meta = snap.disc_hash.empty() ? "Hashing disc image" + std::string(kEllipsis)
                                                 : "Waiting for game set lookup" + std::string(kEllipsis);
            break;
        case ra::Status::Loading:
            dot_cls = "ok";
            status_text = "Loading achievements" + std::string(kEllipsis);
            status_meta = "Signed in as " + snap.user;
            break;
        case ra::Status::Active:
            dot_cls = "ok";
            status_text = snap.game_title.empty() ? "Active (Casual)" : snap.game_title;
            status_meta = "Signed in as " + snap.user + kDot +
                          std::to_string(snap.unlocked_count) + " / " +
                          std::to_string(snap.total_count) + " unlocked" + kDot +
                          std::to_string(snap.points_earned) + " / " +
                          std::to_string(snap.points_total) + " pts";
            if (snap.held)
                status_meta += kDot + std::string("Paused (roster unlock active)");
            break;
        case ra::Status::NoGame:
            dot_cls = "warn";
            status_text = "No achievement set found";
            status_meta = "Signed in as " + snap.user + " — this disc copy is not matched on RA.";
            break;
        }
    }

    s += "<div class=\"ra-card\"><div class=\"ra-status-row\"><span class=\"ra-status-dot " +
         dot_cls + "\"></span><span class=\"ra-status-label\">" + esc(status_text) + "</span></div>";
    if (!status_meta.empty())
        s += "<div class=\"ra-status-meta\">" + esc(status_meta) + "</div>";
    if (enabled_ui) {
        s += "<div class=\"ra-hash\">Disc MD5: " +
             esc(snap.disc_hash.empty() ? std::string("pending") : snap.disc_hash) + "</div>";
    }
    s += "</div>";

    if (!snap.last_error.empty() && enabled_ui)
        s += "<div class=\"ra-card ra-error\">" + esc(snap.last_error) + "</div>";

    const bool signed_in = (snap.status == ra::Status::SignedIn ||
                            snap.status == ra::Status::Loading ||
                            snap.status == ra::Status::Active ||
                            snap.status == ra::Status::NoGame);

    if (enabled_ui && !signed_in) {
        descs_["ra-user"] = {
            "RetroAchievements Username",
            "Your username on <b>retroachievements.org</b>. Only the session token returned by "
            "RetroAchievements is stored locally (in <b>retroachievements.json</b>).",
            true};
        descs_["ra-pass"] = {
            "RetroAchievements Password",
            "Used once to obtain a session token and immediately wiped from memory. Never written "
            "to <b>settings.ini</b> or logged.",
            true};
        descs_["ra-signin"] = {
            "Sign In",
            "Authenticates with <b>retroachievements.org</b> in casual (softcore) mode and loads "
            "achievements matching this disc's MD5 hash.",
            true};
        s += "<div class=\"ra-card\">"
             "<div class=\"ra-form-row\"><span class=\"ra-form-label\">Username</span>"
             "<input id=\"ra-user\" class=\"ra-input focusable\" type=\"text\" value=\"" +
             esc(ra_user_) + "\"/></div>"
             "<div class=\"ra-form-row\"><span class=\"ra-form-label\">Password</span>"
             "<input id=\"ra-pass\" class=\"ra-input focusable\" type=\"password\" value=\"" +
             esc(ra_pass_) + "\"/></div>"
             "<div class=\"ra-form-actions\">"
             "<div id=\"ra-signin\" class=\"button secondary focusable\" act=\"ra-login\">" +
             (snap.status == ra::Status::SigningIn ? "Signing in..." : "Sign In") +
             "</div></div></div>";
        s += "<div class=\"ra-privacy\">Only your session token is saved in "
             "retroachievements.json. Passwords are never saved to settings.ini.</div>";
    } else if (enabled_ui && signed_in) {
        descs_["ra-signout"] = {
            "Sign Out",
            "Signs out and deletes the saved session token (<b>retroachievements.json</b>).",
            true};
        s += "<div class=\"ra-card\"><div class=\"ra-form-actions\">"
             "<div class=\"ra-status-label\">Signed in as " +
             esc(snap.user) +
             "</div><div id=\"ra-signout\" class=\"button danger focusable\" act=\"ra-logout\">"
             "Sign Out</div></div></div>";

        const auto list = ra::achievements();
        if (!list.empty()) {
            s += "<div class=\"psection\">Achievements</div><div class=\"ra-list\">";
            for (const auto& it : list) {
                s += std::string("<div class=\"ra-ach-item") + (it.unlocked ? " unlocked" : "") +
                     "\"><div class=\"ra-ach-body\"><div class=\"ra-ach-title\">" +
                     esc(it.title) +
                     (it.unlocked ? " &#10003;" : "") +
                     "</div><div class=\"ra-ach-desc\">" + esc(it.description) +
                     (it.progress.empty() ? std::string() : "  [" + esc(it.progress) + "]") +
                     "</div></div><div class=\"ra-ach-pts\">" + std::to_string(it.points) +
                     " PTS</div></div>";
            }
            s += "</div>";
        }
    }

    s += "<div class=\"ra-credit\">Powered by RetroAchievements (retroachievements.org)</div>";
    return s;
}

std::string MenuUi::page_panel() {
    descs_.clear();
    std::string s = "<div id=\"shade\"></div><div id=\"panel\">";
    std::error_code ec;
    if (std::filesystem::exists(cfg_.exe_dir / "frontend" / "options_panel.png", ec))
        s += "<img id=\"panel-bg\" src=\"options_panel.png\"/>";
    s += "<div id=\"ptabs\">";
    const auto tabs = visible_tabs();
    if (std::find(tabs.begin(), tabs.end(), tab_) == tabs.end())
        tab_ = tabs.empty() ? 0 : tabs.front();
    for (int idx : tabs)
        s += std::string("<div id=\"tab-") + kTabs[idx][0] + "\" class=\"ptab focusable" +
             (idx == tab_ ? " active" : "") + "\" act=\"tab:" + std::to_string(idx) + "\">" +
             kTabs[idx][1] + "</div>";
    s += "<div class=\"pspacer\"></div></div><div id=\"pbody\"" +
         std::string(tab_ == kTabControls && ctl_view_ == 0 ? " class=\"wide\"" : "") +
         "><div id=\"prows\"" + std::string(tab_ == kTabGraphics || tab_ == kTabDisplay ? " class=\"compact\"" : "") + ">";
    switch (tab_) {
    case kTabPresets: s += tab_presets(); break;
    case kTabDisplay: s += tab_display(); break;
    case kTabGraphics: s += tab_graphics(); break;
    case kTabInterface: s += tab_interface(); break;
    case kTabGameplay: s += tab_general(); break;
    case kTabSound: s += tab_sound(); break;
    case kTabControls: s += tab_controls(); break;
    case kTabMods: s += tab_mods(); break;
    default: s += tab_achievements(); break;
    }
    s += "</div><div id=\"pdesc\"><div id=\"pdesc-title\"></div><div id=\"pdesc-rule\"></div>"
         "<div id=\"pdesc-text\"></div><div id=\"pdesc-note\"></div>"
         "<div id=\"pdesc-stamp\"></div></div>";
    if (tab_ == kTabControls) {
        s += "<div id=\"ctl-subtabs\">"
             "<div id=\"csub-pad\" class=\"csub" + std::string(ctl_device_ == 1 ? " active" : "") +
             " focusable\" act=\"ctl-subtab:1\">PAD</div>"
             "<div id=\"csub-kb\" class=\"csub" + std::string(ctl_device_ == 0 ? " active" : "") +
             " focusable\" act=\"ctl-subtab:0\">KEY</div></div>";
    }
    s += "</div><div id=\"pfoot\"><div id=\"phints\">";
    if (!pads_.empty())
        s += glyph(kGlyphA) + hint("Select") + glyph(kGlyphLB) + glyph(kGlyphRB) + hint("Tabs");
    else
        s += glyph(kGlyphEnter) + hint("Select") + keycap("Q") + keycap("E") + hint("Tabs");
    s += "</div>";
    if (tab_ == kTabControls && ctl_view_ == 1)
        s += controls_footer();
    s += "<div id=\"pending\">";
    if (!toast_.empty())
        s += esc(toast_);
    else if (draft_.any_pending())
        s += "\xE2\x97\x8F  Unsaved changes";
    s += "</div>";
    if (tab_has_settings(tab_))
        s += std::string("<div id=\"btn-apply\" class=\"button focusable") +
             (draft_.any_pending() ? " attention" : "") + "\" act=\"save-close\">Save &amp; Close (Enter)</div>";
    s += "<div id=\"btn-back\" class=\"button secondary focusable\" act=\"close\">"
         "Back (F1/Esc)</div></div></div>";
    return s;
}

std::string MenuUi::page_modal() const {
    std::string s = std::string("<div id=\"mshade\"></div><div id=\"modal\"") +
                    (modal_.confirm_quit ? " class=\"confirm\"" : "") +
                    "><div class=\"mtitle\">" + esc(modal_.title) + "</div><div class=\"mtext\">" +
                    esc(modal_.text) + "</div>" +
                    (modal_.extra.empty() ? std::string()
                                          : "<div class=\"hashes\">" + modal_.extra + "</div>") +
                    "<div class=\"mbuttons\">";
    if (modal_.confirm_quit)
        s += "<div id=\"modal-quit\" class=\"button danger focusable\" act=\"exit\">Quit Game</div>"
             "<div id=\"modal-cancel\" class=\"button focusable\" act=\"modal-ok\">Return</div>";
    else if (modal_.confirm_rtc_reset)
        s += "<div id=\"modal-rtc-yes\" class=\"button danger focusable\" act=\"rtc-reset-ok\">"
             "Reset Clock</div>"
             "<div id=\"modal-cancel\" class=\"button focusable\" act=\"modal-ok\">Cancel</div>";
    else
        s += "<div id=\"modal-ok\" class=\"button focusable\" act=\"modal-ok\">OK</div>";
    return s + "</div></div>";
}

void MenuUi::describe(Rml::Element* e) {
    if (!doc_ || !panel_)
        return;
    for (; e; e = e->GetParentNode()) {
        auto it = descs_.find(e->GetId());
        if (it == descs_.end())
            continue;
        if (desc_shown_ == it->first)
            return;
        desc_shown_ = it->first;
        if (auto* t = doc_->GetElementById("pdesc-title"))
            t->SetInnerRML(esc(it->second.title));
        if (auto* t = doc_->GetElementById("pdesc-text"))
            t->SetInnerRML(it->second.text);
        if (auto* t = doc_->GetElementById("pdesc-note"))
            t->SetInnerRML(mode_ == Mode::InGame && !it->second.live
                               ? "RESTART: Takes effect the next time the game starts."
                               : "");
        if (auto* st = doc_->GetElementById("pdesc-stamp")) {
            if (tab_ == kTabPresets && it->first.rfind("preset-", 0) == 0) {
                const std::string pid = it->first.substr(7);
                const bool ws = cfg_.port && cfg_.port->widescreen;
                const bool is_active = detect_active_preset(draft_, ws) == pid;
                const char* in_use = (cfg_.port && cfg_.port->theme.stamp_in_use)
                                         ? cfg_.port->theme.stamp_in_use
                                         : "IN USE";
                const char* use_this = (cfg_.port && cfg_.port->theme.stamp_use_this)
                                           ? cfg_.port->theme.stamp_use_this
                                           : "USE THIS";
                st->SetInnerRML(std::string("<div class=\"stamp big") +
                                (is_active ? " in-use" : "") + "\">" +
                                esc(is_active ? in_use : use_this) + "</div><div class=\"stamp-note\">" +
                                (is_active ? "This preset is currently active."
                                           : "Press Enter or click to apply this preset.") +
                                "</div>");
            } else {
                st->SetInnerRML("");
            }
        }
        redraw_ = true;
        return;
    }
}

void MenuUi::rebuild() {
    if (panel_ && tab_ == kTabAchievements)
        sync_ra_inputs_from_dom();
    dirty_ = false;
    redraw_ = true;
    Rml::Element* focused_el = ctx_->GetFocusElement();
    std::string focus_id = focused_el && focused_el != doc_ ? focused_el->GetId() : std::string();
    if (focus_id.empty())
        focus_id = last_focus_;
    std::string body;
    if (mode_ == Mode::Pregame)
        body = page_launcher();
    if (panel_)
        body += page_panel();
    if (modal_open_)
        body += page_modal();
    doc_->SetClass("panel-open", panel_);
    desc_shown_.clear();
    if (auto* page = doc_->GetElementById("page"))
        page->SetInnerRML(body);
    ctx_->Update();
    Rml::Element* target = nullptr;
    if (!want_focus_.empty()) {
        target = doc_->GetElementById(want_focus_);
        want_focus_.clear();
    }
    if (!target && focus_first_) {
        if (panel_) {
            if (auto* rows = doc_->GetElementById("prows"))
                target = rows->QuerySelector(".focusable");
            if (!target)
                target = doc_->GetElementById(std::string("tab-") + kTabs[tab_][0]);
        } else {
            target = doc_->GetElementById("l-start");
        }
    }
    focus_first_ = false;
    if (!target && !focus_id.empty())
        target = doc_->GetElementById(focus_id);
    if (!target)
        target = doc_->QuerySelector(".focusable");
    if (target) {
        target->Focus(true);
        target->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
        last_focus_ = target->GetId();
        describe(target);
    }
    ctx_->Update();
}

// ---- actions ------------------------------------------------------------------------------------

void MenuUi::set_tab(int t) {
    if (!panel_)
        return;
    const auto tabs = visible_tabs();
    if (std::find(tabs.begin(), tabs.end(), t) == tabs.end())
        return;
    tab_ = t;
    Rml::Element* f = focused();
    if (f && f->GetId().rfind("tab-", 0) == 0)
        want_focus_ = std::string("tab-") + kTabs[tab_][0];
    else
        focus_first_ = true;
    dirty_ = true;
}

void MenuUi::adjust(const std::string& key, int step) {
    if (key == "scale") {
        const int v = std::clamp(draft_.get_int("scale", 2), 1, 8) + step;
        draft_.set("scale", std::to_string(((v - 1) % 8 + 8) % 8 + 1));
    } else if (key == "aspect" && cfg_.port && cfg_.port->widescreen) {
        draft_.set("aspect", cycle(aspect_choices(true, cfg_.port->max_aspect),
                                   draft_.get("aspect", "16:9"), step));
    } else if (key == "fit") {
        draft_.set("fit", cycle(fit_choices(), draft_.get("fit", "crop"), step));
    } else if (key == "fps") {
        if (!(cfg_.port && cfg_.port->allow_interpolation)) {
            draft_.set("fps", "60");
        } else {
            const std::string def =
                (cfg_.port && cfg_.port->default_fps) ? cfg_.port->default_fps : "60";
            draft_.set("fps",
                       cycle(fps_choices(true), clamp_fps(draft_.get("fps", def), true), step));
        }
    } else if (key == "frame_timing") {
        draft_.set("frame_timing", cycle({{"display", ""}, {"exact", ""}},
                                         draft_.get("frame_timing", "display"), step));
    } else if (key == "latency") {
        draft_.set("latency", cycle({{"standard", ""}, {"low", ""}}, draft_.get("latency", "standard"), step));
    } else if (key == "hud_layout") {
        draft_.set("hud_layout",
                   cycle({{"edges", ""}, {"center", ""}}, draft_.get("hud_layout", "edges"), step));
    } else if (key == "rumble" || key == "volume") {
        const int v = std::clamp(draft_.get_int(key, 100) + step * 10, 0, 100);
        draft_.set(key, std::to_string(v));
    } else if (key == "camera_zoom") {
        draft_.set("camera_zoom",
                   cycle({{"close", ""}, {"default", ""}, {"far", ""}, {"wide", ""}},
                         draft_.get("camera_zoom", "default"), step));
    } else if (key == "outline_thickness") {
        draft_.set("outline_thickness",
                   cycle({{"1", ""}, {"2", ""}, {"3", ""}},
                         draft_.get("outline_thickness", "1"), step));
    } else if (key == "ssao") {
        draft_.set("ssao", cycle(ssao_choices(), normalize_ssao(draft_.get("ssao", "off")), step));
    } else if (key == "language") {
        const std::string cur = draft_.get("language", "en");
        const std::string norm =
            (cur == "jp" || cur == "ja" || cur == "japanese") ? "jp" : "en";
        draft_.set("language", cycle({{"en", ""}, {"jp", ""}}, norm, step));
    } else if (key == "mic_gain") {
        const int v = std::clamp(draft_.get_int(key, 100) + step * 10, 0, 200);
        draft_.set(key, std::to_string(v));
    } else if (key == "mic_device") {
        if (!mic_devices_loaded_)
            refresh_mic_devices();
        std::vector<Choice> list{{"", "System default"}};
        for (const auto& d : mic_devices_) list.push_back({d, d});
        draft_.set("mic_device", cycle(list, draft_.get("mic_device"), step));
    } else if (key == "mic_mode") {
        draft_.set("mic_mode",
                   cycle({{"always_on", ""}, {"ptt", ""}}, draft_.get("mic_mode", "always_on"), step));
    }
    dirty_ = true;
}

void MenuUi::toggle(const std::string& key, int dir) {  // dir: 0 flip, -1 off, +1 on
    if (key == "texture_pack") {
        const bool on = texture_pack_on(draft_.get("texture_pack"));
        const bool want = dir == 0 ? !on : dir > 0;
        if (want != on) {
            const std::string saved = cfg_.settings->get("texture_pack");
            draft_.set("texture_pack", want ? (texture_pack_on(saved) ? saved : "") : "off");
        }
    } else {
        const bool def = key == "hud_fix";
        const bool on = draft_.get_bool(key, def);
        const bool want = dir == 0 ? !on : dir > 0;
        draft_.set(key, want ? "true" : "false");
    }
    dirty_ = true;
}

void MenuUi::mod_action(const std::string& kind, const std::string& name) {
    auto mods = list_mods(config_dir_ / "mods", draft_.get("mods"));
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (mods[i].name != name)
            continue;
        if (kind == "mod")
            mods[i].enabled = !mods[i].enabled;
        else if (kind == "modup" && i > 0)
            std::swap(mods[i], mods[i - 1]);
        else if (kind == "moddown" && i + 1 < mods.size())
            std::swap(mods[i], mods[i + 1]);
        break;
    }
    draft_.set("mods", mods_setting(mods));
    dirty_ = true;
}

void MenuUi::open_folder(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
#if defined(__linux__)
    const pid_t pid = fork();
    if (pid == 0) {
        const std::string p = u8(dir);
        execlp("xdg-open", "xdg-open", p.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid < 0)
        std::fprintf(stderr, "launcher: cannot fork xdg-open for %s\n", u8(dir).c_str());
#else
    if (!SDL_OpenURL(file_url(dir).c_str()))
        std::fprintf(stderr, "launcher: cannot open %s: %s\n", u8(dir).c_str(), SDL_GetError());
#endif
}

void MenuUi::mod_zip_picked(const std::string& path) {
    dialog_open_ = false;
    dirty_ = true;
    if (path.empty())
        return;
    const std::filesystem::path zp = std::filesystem::u8path(path);
    std::string stem = u8(zp.stem());
    std::string safe;
    for (unsigned char c : stem)
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.')
            safe += static_cast<char>(c);
    if (safe.empty() || safe == "." || safe == "..")
        safe = "mod_pack";
    const auto dest = config_dir_ / "mods" / safe;
    std::error_code ec;
    std::filesystem::create_directories(dest, ec);
    bool ok = false;
#ifdef _WIN32
    wchar_t sysdir[MAX_PATH] = {};
    GetSystemDirectoryW(sysdir, MAX_PATH);
    std::wstring tar = std::wstring(sysdir) + L"\\tar.exe";
    std::wstring cmd = L"\"" + tar + L"\" -xf \"" + zp.wstring() + L"\" -C \"" + dest.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(tar.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 30000);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        ok = (code == 0);
    }
#else
    const pid_t pid = fork();
    if (pid == 0) {
        const std::string zs = u8(zp);
        const std::string ds = u8(dest);
        execlp("unzip", "unzip", "-o", zs.c_str(), "-d", ds.c_str(), static_cast<char*>(nullptr));
        execlp("tar", "tar", "-xf", zs.c_str(), "-C", ds.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
        ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
#endif
    if (ok) {
        auto mods = list_mods(config_dir_ / "mods", draft_.get("mods"));
        for (auto& m : mods)
            if (m.name == safe)
                m.enabled = true;
        draft_.set("mods", mods_setting(mods));
        toast_ = "Installed mod: " + safe;
    } else {
        toast_ = "Failed to extract mod zip";
    }
    toast_until_ = SDL_GetTicks() + 3000;
}

void MenuUi::apply() {
    if (!draft_.any_pending())
        return;
    toast_ = draft_.apply() ? "Applied" : "Could not write the settings file";
    toast_until_ = SDL_GetTicks() + 2500;
    std::printf("launcher: apply: %s (%s)\n", toast_.c_str(), u8(cfg_.settings->file()).c_str());
    if (host_.applied)
        host_.applied();
    dirty_ = true;
}

void MenuUi::back() {
    if (modal_open_) {  // OK on a message, Return on the quit question
        const bool was_quit_only = quit_only_;
        modal_open_ = false;
        quit_only_ = false;
        if (was_quit_only && mode_ == Mode::InGame) {
            if (host_.close_panel)
                host_.close_panel();
            return;
        }
        want_focus_ = modal_.confirm_quit && panel_ ? "btn-back" : "l-start";
        dirty_ = true;
        return;
    }
    if (panel_ && tab_ == kTabControls && ctl_view_ == 1) {
        ctl_view_ = 0;
        want_focus_ = "c-edit-0";
        dirty_ = true;
        return;
    }
    if (panel_) {
        close_panel();
        return;
    }
    if (auto* e = doc_->GetElementById("l-quit")) {
        e->Focus(true);
        redraw_ = true;
    }
}

void MenuUi::run_act(const std::string& act, Rml::Event* ev) {
    const auto colon = act.find(':');
    const std::string kind = act.substr(0, colon);
    const std::string arg = colon == std::string::npos ? std::string() : act.substr(colon + 1);
    if (kind == "start") {
        if (playable() && host_.start)
            host_.start();
    } else if (kind == "load") {
        if (!dialog_open_ && host_.pick_disc) {
            dialog_open_ = true;
            dirty_ = true;
            host_.pick_disc();
        }
    } else if (kind == "install-mod-zip") {
        if (!dialog_open_ && host_.pick_mod_zip) {
            dialog_open_ = true;
            dirty_ = true;
            host_.pick_mod_zip();
        }
    } else if (kind == "toggle-skip-launcher") {
        const bool next = !draft_.get_bool("skip_launcher", false);
        draft_.set("skip_launcher", next ? "true" : "false");
        cfg_.settings->set_bool("skip_launcher", next);
        cfg_.settings->save();
        want_focus_ = "l-skip-row";
        dirty_ = true;
    } else if (kind == "apply-preset") {
        const bool ws = cfg_.port && cfg_.port->widescreen;
        apply_visual_preset(draft_, arg, ws);
        draft_.apply();
        if (host_.applied)
            host_.applied();
        toast_ = "Preset applied";
        toast_until_ = SDL_GetTicks() + 2500;
        want_focus_ = "preset-" + arg;
        dirty_ = true;
    } else if (kind == "save-close") {
        if (draft_.any_pending())
            apply();
        close_panel();
    } else if (kind == "ctl-subtab") {
        ctl_device_ = (arg == "0") ? 0 : 1;
        ctl_view_ = 1;
        if (!bindings_loaded_)
            load_bindings();
        want_focus_ = ctl_device_ == 0 ? "csub-kb" : "csub-pad";
        dirty_ = true;
    } else if (modal_open_ && kind != "exit" && kind != "modal-ok") {
        return;  // a dialog is up: only its own buttons act
    } else if (kind == "panel") {
        open_panel(arg);
    } else if (kind == "close") {
        close_panel();
    } else if (kind == "exit") {
        if (host_.exit_game)
            host_.exit_game();
    } else if (kind == "modal-ok") {
        back();
    } else if (kind == "ask-quit") {
        modal_open_ = true;
        modal_ = {"Quit " + title() + "?",
                  mode_ == Mode::InGame
                      ? "The game closes. Your memory card is saved as you play; settings you have "
                        "not applied are not kept."
                      : "The launcher closes.",
                  "", true};
        want_focus_ = "modal-cancel";
        dirty_ = true;
    } else if (kind == "tab") {
        const int want = std::atoi(arg.c_str());
        const auto tabs = visible_tabs();
        if (std::find(tabs.begin(), tabs.end(), want) != tabs.end())
            tab_ = want;
        want_focus_ = std::string("tab-") + kTabs[tab_][0];
        dirty_ = true;
    } else if (kind == "ra-login") {
        sync_ra_inputs_from_dom();
        std::string user = ra_user_;
        std::string pass = std::move(ra_pass_);
        clear_ra_password();
        if (auto* el = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("ra-pass")))
            el->SetValue("");
        if (!draft_.get_bool("retroachievements", false))
            draft_.set("retroachievements", "true");
        if (draft_.pending("retroachievements")) {
            cfg_.settings->set_bool("retroachievements", true);
            cfg_.settings->save();
            draft_.revert();
            if (host_.applied)
                host_.applied();
        }
        ra::set_enabled(true);
        ra::request_login(user, std::move(pass));
        ra_digest_.clear();
        dirty_ = true;
    } else if (kind == "ra-logout") {
        clear_ra_password();
        ra::request_logout();
        ra_digest_.clear();
        dirty_ = true;
    } else if (kind == "set") {
        const auto eq = arg.find('=');
        if (eq != std::string::npos)
            select(arg.substr(0, eq), arg.substr(eq + 1));
    } else if (kind == "cycle" || kind == "next") {
        adjust(arg, +1);
    } else if (kind == "prev") {
        adjust(arg, -1);
    } else if (kind == "toggle") {
        toggle(arg, 0);
    } else if (kind == "slider") {
        // A click on the bar sets the value there; Enter steps by 10 and wraps.
        const float mx = ev ? ev->GetParameter<float>("mouse_x", -1.0f) : -1.0f;
        Rml::Element* bar = doc_->GetElementById(arg + "-slider");
        if (mx >= 0.0f && bar) {
            const float x0 = bar->GetAbsoluteLeft() + bar->GetClientLeft();
            const float w = bar->GetClientWidth();
            if (w > 0.0f && mx >= x0 - 20.0f && mx <= x0 + w + 20.0f) {
                const int v =
                    static_cast<int>(std::clamp((mx - x0) / w, 0.0f, 1.0f) * 10.0f + 0.5f) * 10;
                draft_.set(arg, std::to_string(v));
                dirty_ = true;
            }
        } else {
            const int v = draft_.get_int(arg, 100);
            draft_.set(arg, std::to_string(v >= 100 ? 0 : v + 10));
            dirty_ = true;
        }
    } else if (kind == "slider200") {
        const float mx = ev ? ev->GetParameter<float>("mouse_x", -1.0f) : -1.0f;
        Rml::Element* bar = doc_->GetElementById(arg + "-slider");
        if (mx >= 0.0f && bar) {
            const float x0 = bar->GetAbsoluteLeft() + bar->GetClientLeft();
            const float w = bar->GetClientWidth();
            if (w > 0.0f && mx >= x0 - 20.0f && mx <= x0 + w + 20.0f) {
                const int v =
                    static_cast<int>(std::clamp((mx - x0) / w, 0.0f, 1.0f) * 20.0f + 0.5f) * 10;
                draft_.set(arg, std::to_string(v));
                dirty_ = true;
            }
        } else {
            const int v = draft_.get_int(arg, 100);
            draft_.set(arg, std::to_string(v >= 200 ? 0 : v + 10));
            dirty_ = true;
        }
    } else if (kind == "mic-ptt-bind") {
        ptt_capture_ = true;
        want_focus_ = "r-mic-ptt";
        dirty_ = true;
    } else if (kind == "rtc-add") {
        rtc_jump(std::strtoll(arg.c_str(), nullptr, 10));
    } else if (kind == "rtc-ask-reset") {
        const auto& hc = dream::host::host_controls();
        const std::int64_t off = (mode_ == Mode::InGame && hc.rtc_offset)
                                     ? hc.rtc_offset()
                                     : std::strtoll(cfg_.settings->get("rtc_offset_seconds", "0").c_str(),
                                                    nullptr, 10);
        if (off > 0) {
            modal_open_ = true;
            modal_ = {"Reset clock backwards?",
                      "Your Dreamcast clock is ahead of real time (" + rtc_offset_text() +
                          "). Rolling it back to real time may trigger Seaman's time-tampering "
                          "warning or affect your save.",
                      "", false, true};
            want_focus_ = "modal-cancel";
            dirty_ = true;
        } else {
            rtc_reset_apply();
        }
    } else if (kind == "rtc-reset-ok") {
        modal_open_ = false;
        rtc_reset_apply();
    } else if (kind == "mod" || kind == "modup" || kind == "moddown") {
        mod_action(kind, arg);
    } else if (kind == "open-textures") {
        open_folder(texture_pack_dir(draft_.get("texture_pack"), config_dir_));
    } else if (kind == "open-mods") {
        open_folder(config_dir_ / "mods");
    } else if (kind == "readme") {
        std::error_code ec;
        const auto local = cfg_.exe_dir / "README.md";
        const std::string url = std::filesystem::exists(local, ec)
                                    ? file_url(local)
                                    : "https://github.com/danielgomesvieira2000/dreamcomp#readme";
        SDL_OpenURL(url.c_str());
    } else if (kind == "ctl-edit") {
        const unsigned p = static_cast<unsigned>(std::atoi(arg.c_str()));
        ctl_view_ = 1;
        ctl_device_ = p < pads_.size() ? 1 : 0;
        want_focus_ = "s-" + id_safe(dream::render::pad_control_key(kCtlRows[0].c)) + "-0";
        dirty_ = true;
    } else if (kind == "ctl-back") {
        back();
    } else if (kind == "ctl-device") {
        ctl_device_ = 1 - ctl_device_;
        capture_.active = false;
        want_focus_ = "c-dev";
        dirty_ = true;
    } else if (kind == "bind") {
        const auto c2 = arg.find(':');
        capture_.active = true;
        capture_.control = static_cast<unsigned>(std::atoi(arg.substr(0, c2).c_str()));
        capture_.slot = c2 == std::string::npos
                            ? 0u
                            : std::min(1u, static_cast<unsigned>(std::atoi(arg.c_str() + c2 + 1)));
        want_focus_ = focus_id();
        dirty_ = true;
    } else if (kind == "ctl-clear") {
        const auto c = static_cast<dream::render::PadControl>(std::atoi(arg.c_str()));
        for (unsigned slot = 0; slot < dream::render::kBindingSlots; ++slot)
            editing().slot(c, slot) = dream::render::Binding{};
        save_bindings();
        dirty_ = true;
    } else if (kind == "ctl-mouse-aim") {
        bindings_.mouse_aim = (arg == "1" || arg == "true");
        save_bindings();
        want_focus_ = std::string("o-mouse-aim-") + (bindings_.mouse_aim ? "1" : "0");
        dirty_ = true;
    } else if (kind == "ctl-mouse-sens") {
        const int sens = std::clamp(std::atoi(arg.c_str()), 1, 100);
        bindings_.mouse_sensitivity = sens;
        save_bindings();
        want_focus_ = "o-mouse-sens-" + std::to_string(sens);
        dirty_ = true;
    } else if (kind == "ctl-vertical-cam") {
        const bool on = (arg == "1" || arg == "true");
        cfg_.settings->set_bool("vertical_camera", on);
        cfg_.settings->save();
        draft_.set("vertical_camera", on ? "true" : "false");
        want_focus_ = std::string("o-vertical-cam-") + (on ? "1" : "0");
        dirty_ = true;
    } else if (kind == "ctl-invert-y") {
        const bool on = (arg == "1" || arg == "true");
        cfg_.settings->set_bool("invert_y", on);
        cfg_.settings->save();
        draft_.set("invert_y", on ? "true" : "false");
        want_focus_ = std::string("o-invert-y-") + (on ? "1" : "0");
        dirty_ = true;
    } else if (kind == "ctl-wasd-mouse") {
        bindings_.keyboard =
            (cfg_.port && cfg_.port->wasd_mouse_preset)
                ? cfg_.port->wasd_mouse_preset()
                : dream::render::Bindings::wasd_mouse_preset();
        bindings_.mouse_aim = true;
        save_bindings();
        want_focus_ = "c-wasd-mouse";
        dirty_ = true;
    } else if (kind == "ctl-reset") {
        const auto d = dream::render::Bindings::defaults();
        editing() = ctl_device_ == 0 ? d.keyboard : d.gamepad;
        if (ctl_device_ == 0) {
            bindings_.mouse_aim = d.mouse_aim;
            bindings_.mouse_sensitivity = d.mouse_sensitivity;
        }
        save_bindings();
        dirty_ = true;
    } else if (kind == "rebind") {
        if (host_.open_bindings)
            host_.open_bindings();
    } else if (kind == "apply") {
        apply();
    }
    redraw_ = true;
}

Rml::Element* MenuUi::focused() const { return ctx_ ? ctx_->GetFocusElement() : nullptr; }

std::string MenuUi::focus_id() const {
    Rml::Element* f = focused();
    return f ? f->GetId() : std::string();
}

Rml::Element* MenuUi::element(const std::string& id) const {
    return doc_ ? doc_->GetElementById(id) : nullptr;
}

void MenuUi::ProcessEvent(Rml::Event& ev) {
    if (ev == Rml::EventId::Focus) {
        Rml::Element* t = ev.GetTargetElement();
        if (t && !t->GetId().empty() && t != doc_)
            last_focus_ = t->GetId();
        describe(t);
        redraw_ = true;
        return;
    }
    if (ev == Rml::EventId::Mouseover) {
        describe(ev.GetTargetElement());
        return;
    }
    if (ev == Rml::EventId::Click) {
        for (Rml::Element* e = ev.GetTargetElement(); e; e = e->GetParentNode()) {
            const std::string act = e->GetAttribute<Rml::String>("act", "");
            if (!act.empty()) {
                run_act(act, &ev);
                ev.StopPropagation();
                break;
            }
        }
        return;
    }
    if (ev == Rml::EventId::Keydown) {
        const auto k =
            static_cast<Rml::Input::KeyIdentifier>(ev.GetParameter<int>("key_identifier", 0));
        const bool arrow = k == Rml::Input::KI_UP || k == Rml::Input::KI_DOWN ||
                           k == Rml::Input::KI_LEFT || k == Rml::Input::KI_RIGHT;
        Rml::Element* focus = focused();
        if (!focus || focus == doc_ || focus->GetTagName() == "body") {
            if (arrow) {
                Rml::Element* to = last_focus_.empty() ? nullptr : doc_->GetElementById(last_focus_);
                if (!to)
                    to = doc_->QuerySelector(panel_ ? "#panel .focusable" : ".focusable");
                if (to)
                    to->Focus(true);
                ev.StopPropagation();
            }
            return;
        }
        if (!text_input_focused() && (k == Rml::Input::KI_LEFT || k == Rml::Input::KI_RIGHT)) {
            const int step = k == Rml::Input::KI_LEFT ? -1 : +1;
            const std::string act = focus->GetAttribute<Rml::String>("act", "");
            const auto colon = act.find(':');
            const std::string kind = act.substr(0, colon);
            const std::string arg =
                colon == std::string::npos ? std::string() : act.substr(colon + 1);
            if (kind == "cycle" || kind == "slider" || kind == "slider200") {
                adjust(arg, step);
                ev.StopPropagation();
                return;
            }
            if (kind == "toggle") {
                toggle(arg, step);
                ev.StopPropagation();
                return;
            }
        }
        if (arrow && (!text_input_focused() ||
                      k == Rml::Input::KI_UP || k == Rml::Input::KI_DOWN)) {
            navigate(focus, k);
            ev.StopPropagation();
        }
    }
}

// Focus moves by the launcher's own spatial search (RmlUi's `nav: auto` does not enter or leave a
// scroll container), in regions: the launcher list, and in the panel the tab bar, the rows and the
// footer. Left/right stay in a region; up/down cross into the neighbouring one.
void MenuUi::navigate(Rml::Element* focus, Rml::Input::KeyIdentifier key) {
    Rml::Element* region = region_of(focus);
    if (modal_open_) {
        // Only the dialog's buttons, left and right.
        if (key == Rml::Input::KI_LEFT || key == Rml::Input::KI_RIGHT)
            if (Rml::Element* t = nav_search(doc_->GetElementById("modal"), focus, key)) {
                t->Focus(true);
                redraw_ = true;
            }
        return;
    }
    if (!region && focus && focus->GetId() == "l-change")
        region = doc_->GetElementById("lmenu");
    Rml::Element* tabs = doc_->GetElementById("ptabs");
    Rml::Element* rows = doc_->GetElementById("prows");
    Rml::Element* foot = doc_->GetElementById("pfoot");
    Rml::Element* target = nullptr;
    if (region && region->GetId() == "lmenu") {
        // The launcher list, plus "Change disc" under it.
        Rml::ElementList items;
        doc_->QuerySelectorAll(items, "#lmenu .focusable, #l-change");
        auto it = std::find(items.begin(), items.end(), focus);
        if (it != items.end()) {
            if (key == Rml::Input::KI_DOWN && it + 1 != items.end())
                target = *(it + 1);
            else if (key == Rml::Input::KI_UP && it != items.begin())
                target = *(it - 1);
        }
    } else if (focus->IsClassSet("opt") &&
               (key == Rml::Input::KI_LEFT || key == Rml::Input::KI_RIGHT)) {
        target = nav_search(focus->GetParentNode(), focus, key);
    } else if (region == rows && (key == Rml::Input::KI_UP || key == Rml::Input::KI_DOWN)) {
        // Up/down: the nearest row in that direction, on its selected choice (else the one
        // closest horizontally). Then out to the tabs or the footer as below.
        Rml::ElementList list;
        rows->QuerySelectorAll(list, ".focusable");
        const Rml::Rectanglef src = box_of(focus);
        const bool down = key == Rml::Input::KI_DOWN;
        float best_gap = 1e9f;
        for (Rml::Element* e : list) {
            const Rml::Rectanglef r = box_of(e);
            const float gap = down ? r.p0.y - src.p1.y : src.p0.y - r.p1.y;
            if (e != focus && gap >= -1.0f && gap < best_gap)
                best_gap = gap;
        }
        float best_x = 1e9f;
        bool best_sel = false;
        for (Rml::Element* e : list) {
            const Rml::Rectanglef r = box_of(e);
            const float gap = down ? r.p0.y - src.p1.y : src.p0.y - r.p1.y;
            if (e == focus || gap < -1.0f || gap > best_gap + 6.0f)
                continue;
            const bool sel = e->IsClassSet("sel");
            const float dx = std::fabs((r.p0.x + r.p1.x) * 0.5f - (src.p0.x + src.p1.x) * 0.5f);
            if (!target || (sel && !best_sel) || (sel == best_sel && dx < best_x)) {
                target = e;
                best_x = dx;
                best_sel = sel;
            }
        }
        if (!target && down && foot)
            target = foot->QuerySelector(".focusable");
        if (!target && !down)
            target = doc_->GetElementById(std::string("tab-") + kTabs[tab_][0]);
    } else {
        target = nav_search(region, focus, key);
        if (!target && key == Rml::Input::KI_DOWN) {
            if (region == tabs)
                target = rows ? rows->QuerySelector(".focusable") : nullptr;
            if (!target && region != foot && foot)
                target = foot->QuerySelector(".focusable");
        } else if (!target && key == Rml::Input::KI_UP) {
            if (region == foot)
                target = nav_search(rows, focus, key);
            if (!target && region != tabs)
                target = doc_->GetElementById(std::string("tab-") + kTabs[tab_][0]);
        }
    }
    if (!target)
        return;
    target->Focus(true);
    target->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
    redraw_ = true;
}

// ---- input --------------------------------------------------------------------------------------

void MenuUi::refresh_pads() {
    std::vector<std::string> names;
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) {
            const char* n = SDL_GetGamepadNameForID(ids[i]);
            names.push_back(n && *n ? n : "Controller");
        }
        SDL_free(ids);
    }
    set_pads(std::move(names));
}

void MenuUi::refresh_mic_devices() {
    mic_devices_.clear();
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        int count = 0;
        if (SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&count)) {
            for (int i = 0; i < count; ++i) {
                const char* n = SDL_GetAudioDeviceName(ids[i]);
                if (n && *n)
                    mic_devices_.emplace_back(n);
            }
            SDL_free(ids);
        }
    }
    mic_devices_loaded_ = true;
}

std::string MenuUi::rtc_clock_text() const {
    const auto& hc = dream::host::host_controls();
    std::int64_t dc_s = dream::aica::Rtc::host_local_seconds() +
                        std::strtoll(cfg_.settings->get("rtc_offset_seconds", "0").c_str(),
                                     nullptr, 10);
    if (mode_ == Mode::InGame && hc.rtc_seconds)
        dc_s = static_cast<std::int64_t>(hc.rtc_seconds());
    // Dreamcast RTC seconds already encode local wall-clock time (no timezone register), so format
    // with gmtime to avoid applying the host timezone offset a second time.
    const std::time_t tt = static_cast<std::time_t>(
        dc_s - static_cast<std::int64_t>(dream::aica::Rtc::kUnixEpochOffset));
    std::tm tm_buf{};
#ifdef _WIN32
    gmtime_s(&tm_buf, &tt);
#else
    gmtime_r(&tt, &tm_buf);
#endif
    char out[64];
    std::snprintf(out, sizeof out, "%04d-%02d-%02d  %02d:%02d:%02d", tm_buf.tm_year + 1900,
                  tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return out;
}

std::string MenuUi::rtc_offset_text() const {
    const auto& hc = dream::host::host_controls();
    if (mode_ == Mode::InGame && hc.rtc_is_seeded && hc.rtc_is_seeded())
        return "Seeded";
    const std::int64_t off = (mode_ == Mode::InGame && hc.rtc_offset)
                                 ? hc.rtc_offset()
                                 : std::strtoll(cfg_.settings->get("rtc_offset_seconds", "0").c_str(),
                                                nullptr, 10);
    if (off == 0)
        return "Real time";
    const char sign = off >= 0 ? '+' : '-';
    const std::uint64_t abs_s = static_cast<std::uint64_t>(off >= 0 ? off : -off);
    const std::uint64_t days = abs_s / 86400;
    const std::uint64_t hrs = (abs_s % 86400) / 3600;
    const std::uint64_t mins = (abs_s % 3600) / 60;
    char out[64];
    if (days > 0)
        std::snprintf(out, sizeof out, "%c%llud %lluh", sign,
                      static_cast<unsigned long long>(days), static_cast<unsigned long long>(hrs));
    else if (hrs > 0)
        std::snprintf(out, sizeof out, "%c%lluh %llum", sign,
                      static_cast<unsigned long long>(hrs), static_cast<unsigned long long>(mins));
    else
        std::snprintf(out, sizeof out, "%c%llum", sign, static_cast<unsigned long long>(mins));
    return out;
}

void MenuUi::rtc_jump(std::int64_t delta_s) {
    const auto& hc = dream::host::host_controls();
    if (mode_ == Mode::InGame && hc.rtc_advance) {
        if (hc.rtc_is_seeded && hc.rtc_is_seeded())
            return;
        hc.rtc_advance(delta_s);
        const std::int64_t off = hc.rtc_offset ? hc.rtc_offset() : delta_s;
        cfg_.settings->set("rtc_offset_seconds", std::to_string(off));
        cfg_.settings->save();
    } else {
        const std::int64_t off =
            std::strtoll(cfg_.settings->get("rtc_offset_seconds", "0").c_str(), nullptr, 10) +
            delta_s;
        cfg_.settings->set("rtc_offset_seconds", std::to_string(off));
        cfg_.settings->save();
    }
    toast_ = "Clock updated (" + rtc_offset_text() + ")";
    toast_until_ = SDL_GetTicks() + 2500;
    dirty_ = true;
}

void MenuUi::rtc_reset_apply() {
    const auto& hc = dream::host::host_controls();
    if (mode_ == Mode::InGame && hc.rtc_reset_realtime)
        hc.rtc_reset_realtime();
    cfg_.settings->set("rtc_offset_seconds", "0");
    cfg_.settings->save();
    toast_ = "Clock reset to real time";
    toast_until_ = SDL_GetTicks() + 2500;
    want_focus_ = "rtc-reset";
    dirty_ = true;
}

void MenuUi::set_pads(std::vector<std::string> names) {
    pads_ = std::move(names);
    dirty_ = true;
}

void MenuUi::key(Rml::Input::KeyIdentifier k) {
    ctx_->ProcessKeyDown(k, 0);
    ctx_->ProcessKeyUp(k, 0);
    redraw_ = true;
}

void MenuUi::pad_dir(Rml::Input::KeyIdentifier k) {
    held_ = k;
    repeat_at_ = SDL_GetTicks() + 380;
    key(k);
}

bool MenuUi::text_input_focused() const {
    Rml::Element* f = focused();
    return f && f->GetTagName() == "input";
}

bool MenuUi::handle(const SDL_Event& ev, const MouseMap& map) {
    if (!ctx_)
        return false;
    if (swallow_mouse_up_ != 0 && ev.type == SDL_EVENT_MOUSE_BUTTON_UP &&
        ev.button.button == swallow_mouse_up_) {
        swallow_mouse_up_ = 0;
        return true;
    }
    if (ptt_capture_) {
        if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
            ptt_capture_ = false;
            if (ev.key.key != SDLK_ESCAPE) {
                const char* n = SDL_GetScancodeName(ev.key.scancode);
                if (n && *n)
                    draft_.set("mic_ptt_key", n);
            }
            want_focus_ = "r-mic-ptt";
            dirty_ = true;
            return true;
        }
        if (ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_TEXT_INPUT)
            return true;
    }
    if (capture_.active && capture_event(ev))
        return true;
    const bool typing = text_input_focused();
    switch (ev.type) {
    case SDL_EVENT_KEY_DOWN: {
        const SDL_Keycode k = ev.key.key;
        if (k == SDLK_ESCAPE) {
            if (!ev.key.repeat)
                back();
            return true;
        }
        if (typing) {
            if (k == SDLK_V && (ev.key.mod & SDL_KMOD_CTRL)) {
                if (char* clip = SDL_GetClipboardText()) {
                    std::string clean;
                    for (const char* p = clip; *p; ++p)
                        if (*p != '\r' && *p != '\n')
                            clean += *p;
                    if (!clean.empty())
                        ctx_->ProcessTextInput(clean);
                    SDL_free(clip);
                    redraw_ = true;
                }
                return true;
            }
            if ((k == SDLK_RETURN || k == SDLK_KP_ENTER) && !ev.key.repeat) {
                run_act("ra-login", nullptr);
                return true;
            }
            if (k == SDLK_RETURN && (ev.key.mod & SDL_KMOD_ALT))
                return false;
            ctx_->ProcessKeyDown(RmlSDL::ConvertKey(static_cast<int>(k)),
                                 RmlSDL::GetKeyModifierState());
            redraw_ = true;
            return true;
        }
        if (k == SDLK_BACKSPACE) {
            if (!ev.key.repeat)
                back();
            return true;
        }
        if (k == SDLK_Q || k == SDLK_E) {
            step_tab(k == SDLK_Q ? -1 : 1);
            return true;
        }
        if (k == SDLK_RETURN && (ev.key.mod & SDL_KMOD_ALT))
            return false;  // Alt+Enter: the window's fullscreen toggle
        ctx_->ProcessKeyDown(RmlSDL::ConvertKey(static_cast<int>(k)), RmlSDL::GetKeyModifierState());
        redraw_ = true;
        return true;
    }
    case SDL_EVENT_KEY_UP:
        ctx_->ProcessKeyUp(RmlSDL::ConvertKey(static_cast<int>(ev.key.key)),
                           RmlSDL::GetKeyModifierState());
        return true;
    case SDL_EVENT_TEXT_INPUT:
        if (typing && ev.text.text && *ev.text.text) {
            ctx_->ProcessTextInput(ev.text.text);
            redraw_ = true;
        }
        return true;
    case SDL_EVENT_MOUSE_MOTION: {
        float cx = 0, cy = 0;
        if (map(ev.motion.x, ev.motion.y, cx, cy)) {
            ctx_->ProcessMouseMove(static_cast<int>(cx), static_cast<int>(cy),
                                   RmlSDL::GetKeyModifierState());
            redraw_ = true;
        }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        ctx_->ProcessMouseButtonDown(RmlSDL::ConvertMouseButton(ev.button.button),
                                     RmlSDL::GetKeyModifierState());
        redraw_ = true;
        return true;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        ctx_->ProcessMouseButtonUp(RmlSDL::ConvertMouseButton(ev.button.button),
                                   RmlSDL::GetKeyModifierState());
        redraw_ = true;
        return true;
    case SDL_EVENT_MOUSE_WHEEL:
        ctx_->ProcessMouseWheel(-ev.wheel.y, RmlSDL::GetKeyModifierState());
        redraw_ = true;
        return true;
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_REMOVED:
        refresh_pads();
        return false;  // the window keeps its own device list too
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        switch (ev.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: pad_dir(Rml::Input::KI_UP); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: pad_dir(Rml::Input::KI_DOWN); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: pad_dir(Rml::Input::KI_LEFT); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: pad_dir(Rml::Input::KI_RIGHT); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: key(Rml::Input::KI_RETURN); break;
        case SDL_GAMEPAD_BUTTON_EAST: back(); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: step_tab(-1); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: step_tab(1); break;
        case SDL_GAMEPAD_BUTTON_START:
            // Before the game Start starts it; in game Start belongs to the game.
            if (mode_ == Mode::Pregame && !panel_ && playable() && host_.start)
                host_.start();
            break;
        case SDL_GAMEPAD_BUTTON_BACK:
            if (mode_ == Mode::InGame)
                close_panel();
            break;
        default: break;
        }
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        held_ = Rml::Input::KI_UNKNOWN;
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (ev.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && ev.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY)
            return true;
        const float v = static_cast<float>(ev.gaxis.value) / 32767.0f;
        const bool x = ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
        int& state = x ? stick_x_ : stick_y_;
        const int now = v > 0.6f ? 1 : v < -0.6f ? -1 : (std::fabs(v) < 0.3f ? 0 : state);
        if (now != state) {
            state = now;
            if (now == 0)
                held_ = Rml::Input::KI_UNKNOWN;
            else if (x)
                pad_dir(now > 0 ? Rml::Input::KI_RIGHT : Rml::Input::KI_LEFT);
            else
                pad_dir(now > 0 ? Rml::Input::KI_DOWN : Rml::Input::KI_UP);
        }
        return true;
    }
    default:
        return false;
    }
}

void MenuUi::tick() {
    if (verifying_ && verify_.valid() &&
        verify_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        disc_ = verify_.get();
        verifying_ = false;
        dirty_ = true;
    }
    if (held_ != Rml::Input::KI_UNKNOWN && SDL_GetTicks() >= repeat_at_) {
        repeat_at_ = SDL_GetTicks() + 95;
        key(held_);
    }
    if (!toast_.empty() && SDL_GetTicks() >= toast_until_) {
        toast_.clear();
        dirty_ = true;
    }
    if (panel_ && tab_ == kTabAchievements) {
        const std::uint64_t now = SDL_GetTicks();
        if (now - last_ra_poll_ms_ >= 200) {
            last_ra_poll_ms_ = now;
            const std::string digest = ra_status_digest();
            if (digest != ra_digest_) {
                ra_digest_ = digest;
                dirty_ = true;
            }
        }
    }
    // Live RTC readout & Microphone RMS meter updates while panel is open.
    if (panel_ && doc_ && mode_ == Mode::InGame) {
        const std::uint64_t now = SDL_GetTicks();
        if (now - last_live_poll_ms_ >= 50) {
            last_live_poll_ms_ = now;
            const auto& hc = dream::host::host_controls();
            if (tab_ == kTabGameplay && cfg_.port && cfg_.port->has_rtc_controls && hc.rtc_seconds) {
                const std::uint32_t sec = hc.rtc_seconds();
                if (sec != rtc_shown_sec_) {
                    rtc_shown_sec_ = sec;
                    if (auto* el = doc_->GetElementById("rtc-clock-val"))
                        el->SetInnerRML(esc(rtc_clock_text()));
                    if (auto* el = doc_->GetElementById("rtc-off-val"))
                        el->SetInnerRML(esc(rtc_offset_text()));
                    redraw_ = true;
                }
            }
            if (tab_ == kTabSound && cfg_.port && cfg_.port->has_microphone && hc.mic_level) {
                const float lvl = std::clamp(hc.mic_level(), 0.0f, 1.0f);
                const int step = static_cast<int>(lvl * 20.0f + 0.5f);
                if (step != mic_meter_step_) {
                    mic_meter_step_ = step;
                    const int pct = step * 5;
                    if (auto* el = doc_->GetElementById("mic-meter-fill"))
                        el->SetProperty("width", std::to_string(pct) + "%");
                    if (auto* el = doc_->GetElementById("mic-meter-val"))
                        el->SetInnerRML(std::to_string(pct) + " %");
                    redraw_ = true;
                }
            }
        }
    }
    if (dirty_)
        rebuild();
}

void MenuUi::set_visible(bool on) {
    if (!doc_)
        return;
    if (on)
        doc_->Show();
    else
        doc_->Hide();
    redraw_ = true;
}

bool MenuUi::script_event(const std::string& k, SDL_Event& e) {
    e = SDL_Event{};
    if (k.rfind("pad:", 0) == 0) {
        const std::string b = k.substr(4);
        const SDL_GamepadButton btn = b == "up"      ? SDL_GAMEPAD_BUTTON_DPAD_UP
                                      : b == "down"  ? SDL_GAMEPAD_BUTTON_DPAD_DOWN
                                      : b == "left"  ? SDL_GAMEPAD_BUTTON_DPAD_LEFT
                                      : b == "right" ? SDL_GAMEPAD_BUTTON_DPAD_RIGHT
                                      : b == "a"     ? SDL_GAMEPAD_BUTTON_SOUTH
                                      : b == "b"     ? SDL_GAMEPAD_BUTTON_EAST
                                      : b == "x"     ? SDL_GAMEPAD_BUTTON_WEST
                                      : b == "y"     ? SDL_GAMEPAD_BUTTON_NORTH
                                      : b == "lb"    ? SDL_GAMEPAD_BUTTON_LEFT_SHOULDER
                                      : b == "rb"    ? SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER
                                      : b == "start" ? SDL_GAMEPAD_BUTTON_START
                                      : b == "back" || b == "select" ? SDL_GAMEPAD_BUTTON_BACK
                                                                     : SDL_GAMEPAD_BUTTON_INVALID;
        if (btn == SDL_GAMEPAD_BUTTON_INVALID)
            return false;
        e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        e.gbutton.button = static_cast<Uint8>(btn);
        e.gbutton.down = true;
        return true;
    }
    const SDL_Keycode code = k == "up"      ? SDLK_UP
                             : k == "down"  ? SDLK_DOWN
                             : k == "left"  ? SDLK_LEFT
                             : k == "right" ? SDLK_RIGHT
                             : k == "enter" ? SDLK_RETURN
                             : k == "esc"   ? SDLK_ESCAPE
                             : k == "f1"    ? SDLK_F1
                             : k == "f2"    ? SDLK_F2
                             : k == "f3"    ? SDLK_F3
                             : k == "f10"   ? SDLK_F10
                             : k == "s"     ? SDLK_S
                             : k == "p"     ? SDLK_P
                             : k == "tab"   ? SDLK_TAB
                             : k == "q"     ? SDLK_Q
                             : k == "e"     ? SDLK_E
                             : k == "space" ? SDLK_SPACE
                             : k == "k"     ? SDLK_K
                                            : SDLK_UNKNOWN;
    if (code == SDLK_UNKNOWN)
        return false;
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = code;
    e.key.scancode = SDL_GetScancodeFromKey(code, nullptr);
    e.key.down = true;
    return true;
}

}  // namespace dreamcomp::frontend

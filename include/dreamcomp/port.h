// What a port tells dreamcomp about its game. One registration per executable, from the port's
// own sources:
//
//     static const dreamcomp::PortInfo kInfo = [] {
//         dreamcomp::PortInfo p;
//         p.id = "soulcalibur";
//         p.title = "Soulcalibur";
//         p.widescreen = &apply_widescreen;
//         return p;
//     }();
//     static dreamcomp::RegisterPort reg(kInfo);
//
// Every field is optional except id/title; a missing capability simply hides that option.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace dream {
class System;
namespace render {
struct DeviceBindings;
}
}  // namespace dream

namespace dreamcomp {

class Settings;

struct UiThemeSpec {
    const char* landing_card_title = nullptr;  // e.g. "FIELD LEDGER"
    const char* build_card_title = nullptr;    // e.g. "BERSERK BUILD LEDGER"
    const char* font_family = nullptr;         // optional CSS font-family override
    const char* accent_hex = nullptr;          // primary stamp/underline accent
    const char* stamp_in_use = "IN USE";
    const char* stamp_use_this = "USE THIS";
};

struct PortInfo {
    const char* id = nullptr;     // settings folder name, e.g. "soulcalibur"
    const char* title = nullptr;  // shown in the window title and menus
    unsigned players = 4;         // player cards in the Controls tab (1..4, Maple ports A-D)
    bool show_mods = true;        // false hides the launcher/panel Mods option when unused
    bool has_rumble = true;       // false omits VibrationPack on Slot 1 and hides Rumble slider
    bool has_microphone = false;  // true attaches Microphone (SIP) on Port A Slot 1 + UI controls
    bool has_rtc_controls = false; // true shows live Dreamcast clock / time-advance controls
    bool independent_aim = false; // true when the port routes Mouse aim / Right Stick independently
    bool vertical_camera_option = false;  // true to expose opt-in vertical look toggle (default off)
    bool camera_zoom = false;     // true when the port supports live Camera zoom presets (V / R3)
    bool unlock_all_characters = false;  // true when the port supports non-destructive roster unlock
    bool outline_thickness_option = false;  // true to expose live cel-outline thickness (1x/2x/3x) in Graphics
    bool language_option = false;  // true to expose Language (English / Japanese) selector in General
    bool allow_interpolation = false;       // true to expose frame-rate interpolation (Auto/120/60) in UI
    const char* default_fps = "60";         // default "fps" setting ("auto", "120", or "60")
    const char* default_frame_timing = "display";  // "display" or "exact" (59.94 Hz)
    const char* default_latency = "standard";      // "standard" or "low" (DXGI on Windows)
    UiThemeSpec theme;                      // optional per-game diegetic theme metadata

    // Widescreen. Called every vblank on the guest thread with the target aspect ratio (4/3 means
    // off: restore the original), so it can re-assert values the game recomputes. `anamorphic`
    // means the game still renders into its 640x480 framebuffer with a horizontally squeezed
    // view: the engine then draws into a render target of the target's shape (--render-aspect),
    // which undoes the squeeze at full horizontal resolution. `max_aspect` caps what the port has
    // been verified with.
    void (*widescreen)(dream::System& sys, float aspect) = nullptr;
    bool widescreen_anamorphic = true;
    float max_aspect = 32.0f / 9.0f;

    // Widescreen HUD correction (anamorphic ports). The game draws its 2D HUD in 640x480 screen
    // space, so the horizontal stretch that widens the 3D view also widens the HUD. Primitives
    // the rule matches are scaled back around the screen centre: the HUD keeps its original 4:3
    // layout and proportions, centred. Measured per game (docs/HUD.md); off when !enabled.
    // The rule: a sprite (PCW para type 5) drawn at a single depth is HUD when another sprite in
    // the same frame shares that exact depth (2D layers are drawn at a common 1/w; 3D particles
    // each have their own), or when its depth is at least `overlay_z` (a fixed overlay layer).
    struct HudRule {
        bool enabled = false;
        unsigned min_shared = 2;      // sprites at one depth for that depth to count as a 2D layer
        float overlay_z = 1000.0f;    // 1/w at or above this is always a 2D overlay
        float full_width = 600.0f;    // wider than this: a fade or flash covering the screen; left
        // Flat polygons too, not only sprites (dreamcomp): some 2D screens draw their pieces as
        // ordinary polygons at one depth (Soulcalibur's character select portraits).
        bool polygons = false;
        // Minimum 1/w depth for flat type-4 polygons when `polygons` is true (0 = any depth).
        // Keeps 3D-projected world/HUD panels at lower 1/w from being double-squeezed while still
        // correcting screen-space 2D UI boxes drawn as flat polygons at overlay depths.
        float polygon_min_z = 0.0f;
        // When true (and `polygons` is true), only flat type-4 polygons with packed colour type
        // (col_type == 0, PCW bits 5:4 == 0) are eligible. Excludes 3D-projected UI frames that
        // use floating/intensity colour types and are already compressed by njSetAspect.
        bool packed_polygons_only = false;
        // A depth whose flat pieces together cover more than this share of the 640x480 screen is
        // a backdrop (tiled full-screen art, e.g. Soulcalibur's attract-mode character intros),
        // not HUD; it is left to fill the widened picture (dreamcomp).
        float backdrop_cover = 0.6f;
        // When false, the HUD stays centred in the 4:3 safe area (edges = false) regardless of
        // saved hud_layout, and the Graphics tab hides the Expanded HUD layout toggle. Use for
        // titles that layer 2D sprites over 3D-projected UI panels.
        bool allow_edges = true;
        // When true, sub-screen TA user tile clip rectangles (tile_clip mode 2/3 with horizontal
        // bounds narrower than 0..640, e.g. scissored 3D minimaps) are squeezed around the 4:3
        // centre alongside anamorphic projection and centred HUD sprites.
        bool clip_rects = false;
    };
    HudRule hud;

    // Optional keyboard/mouse preset used by the Controls tab's "WASD + Mouse" button.
    // Falls back to dream::render::Bindings::wasd_mouse_preset() when null.
    dream::render::DeviceBindings (*wasd_mouse_preset)() = nullptr;

    // Anything else the port wants each vblank (cheats, debug overlays...).
    void (*on_vblank)(dream::System& sys, Settings& settings) = nullptr;
    // Once, before the first guest instruction.
    void (*on_start)(dream::System& sys, Settings& settings) = nullptr;
    // After settings load, launcher UI, --set overrides, and default --mod/--texture-pack/--disc
    // resolution, letting a port append built-in language/translation overlays without touching core.
    void (*on_adjust_args)(std::vector<std::string>& args, Settings& settings,
                           const std::filesystem::path& config_dir,
                           const std::filesystem::path& exe_dir) = nullptr;
};

const PortInfo* port();
Settings& settings();

struct RegisterPort {
    explicit RegisterPort(const PortInfo& info);
};

}  // namespace dreamcomp

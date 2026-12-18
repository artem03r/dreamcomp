// The binding model and its file format. A binding file outlives the SDL version that wrote it and
// is the one thing here a user edits by hand, so the round trip and the failure behaviour are
// pinned rather than assumed.
#include "dream/render/input.h"

#include <algorithm>
#include <vector>

#include "doctest.h"

using namespace dream::render;

TEST_CASE("every control has a distinct file key and label") {
    for (unsigned i = 0; i < kPadControlCount; ++i) {
        const auto a = static_cast<PadControl>(i);
        REQUIRE(pad_control_key(a) != nullptr);
        REQUIRE(pad_control_label(a) != nullptr);
        PadControl back{};
        CHECK(pad_control_from_key(pad_control_key(a), back));
        CHECK(back == a);  // the key must round-trip, or a saved binding reverts on load
        for (unsigned j = i + 1; j < kPadControlCount; ++j) {
            const auto b = static_cast<PadControl>(j);
            CHECK(std::string(pad_control_key(a)) != pad_control_key(b));
        }
    }
}

TEST_CASE("a binding round-trips through its text form") {
    for (const char* t :
         {"key:Return", "key:Left Shift", "button:a", "axis:righttrigger+", "axis:lefty-"}) {
        Binding b;
        REQUIRE_MESSAGE(Binding::parse(t, b), t);
        CHECK(b.text() == t);
    }
}

TEST_CASE("an axis without a half is rejected rather than guessed") {
    // Guessing "+" would bind the wrong direction half the time, and the symptom would be a stick
    // that only works one way, which reads as a broken pad.
    Binding b;
    CHECK_FALSE(Binding::parse("axis:lefty", b));
    CHECK_FALSE(Binding::parse("axis:+", b));
    CHECK_FALSE(Binding::parse("key:", b));
    CHECK_FALSE(Binding::parse("wheel:x+", b));
    CHECK_FALSE(Binding::parse("noseparator", b));
}

TEST_CASE("defaults are the keyboard table the launcher always had") {
    const Bindings d = Bindings::defaults();
    CHECK(d.keyboard[PadControl::A].text() == "key:Z");
    CHECK(d.keyboard[PadControl::Start].text() == "key:Return");
    CHECK(d.keyboard[PadControl::RightTrigger].text() == "key:W");
    // The d-pad drives the stick too, as the launcher used to do silently.
    CHECK(d.keyboard[PadControl::StickLeft].text() == "key:Left");
    // A pad works on first plug-in without visiting any UI.
    CHECK(d.gamepad[PadControl::A].text() == "button:a");
    CHECK(d.gamepad[PadControl::RightTrigger].text() == "axis:righttrigger+");
    CHECK(d.gamepad[PadControl::StickUp].text() == "axis:lefty-");
}

TEST_CASE("bindings round-trip through the file format") {
    Bindings a = Bindings::defaults();
    a.keyboard[PadControl::A] = Binding{BindSource::Key, "Space", 1};
    a.gamepad[PadControl::StickLeft] = Binding{BindSource::Axis, "rightx", -1};
    a.deadzone_percent = 35;
    a.trigger_ramp = false;
    const Bindings b = Bindings::from_text(a.to_text());
    CHECK(b.keyboard[PadControl::A].text() == "key:Space");
    CHECK(b.gamepad[PadControl::StickLeft].text() == "axis:rightx-");
    CHECK(b.deadzone_percent == 35);
    CHECK(b.trigger_ramp == false);
    for (unsigned i = 0; i < kPadControlCount; ++i) {
        const auto c = static_cast<PadControl>(i);
        CHECK(b.keyboard[c] == a.keyboard[c]);
        CHECK(b.gamepad[c] == a.gamepad[c]);
    }
}

TEST_CASE("second slots round-trip, and a file without them leaves them empty") {
    Bindings a = Bindings::defaults();
    a.keyboard.slot(PadControl::A, 1) = Binding{BindSource::Key, "Space", 1};
    a.gamepad.slot(PadControl::Start, 1) = Binding{BindSource::Button, "back", 1};
    const std::string text = a.to_text();
    CHECK(text.find("a.2 = key:Space") != std::string::npos);
    std::string w;
    const Bindings b = Bindings::from_text(text, &w);
    CHECK(w.empty());
    CHECK(b.keyboard.slot(PadControl::A, 1).text() == "key:Space");
    CHECK(b.gamepad.slot(PadControl::Start, 1).text() == "button:back");
    CHECK(b.keyboard[PadControl::A].text() == "key:Z");  // the first slot is untouched
    const Bindings d = Bindings::from_text(Bindings::defaults().to_text());
    for (unsigned i = 0; i < kPadControlCount; ++i) {
        CHECK(!d.keyboard.slot(static_cast<PadControl>(i), 1).bound());
        CHECK(!d.gamepad.slot(static_cast<PadControl>(i), 1).bound());
    }
}

TEST_CASE("a damaged file leaves the game playable") {
    // The risk the design study names: a rebind that makes the game unplayable with no way back.
    // Anything unreadable must fall back to the default rather than to nothing.
    std::string w;
    const Bindings b = Bindings::from_text(
        "version = 1\n"
        "deadzone = banana\n"
        "[keyboard]\n"
        "a = key:Space\n"
        "b = nonsense\n"
        "notacontrol = key:P\n"
        "[martians]\n"
        "a = key:Q\n",
        &w);
    CHECK(b.keyboard[PadControl::A].text() == "key:Space");       // the good line applied
    CHECK(b.keyboard[PadControl::B].text() == "key:X");           // the bad one kept its default
    CHECK(b.keyboard[PadControl::Start].text() == "key:Return");  // absent lines keep theirs
    CHECK(b.deadzone_percent == 20);
    CHECK(w.find("banana") != std::string::npos);
    CHECK(w.find("nonsense") != std::string::npos);
    CHECK(w.find("notacontrol") != std::string::npos);
    CHECK(w.find("martians") != std::string::npos);
}

TEST_CASE("an empty value unbinds deliberately, and survives a round trip") {
    Bindings a = Bindings::defaults();
    a.keyboard[PadControl::Y] = Binding{};
    CHECK(a.keyboard[PadControl::Y].label() == "--");
    const Bindings b = Bindings::from_text(a.to_text());
    CHECK_FALSE(b.keyboard[PadControl::Y].bound());
}

TEST_CASE("a silly dead zone is clamped, not obeyed") {
    CHECK(Bindings::from_text("deadzone = 5000\n").deadzone_percent == 90);
    CHECK(Bindings::from_text("deadzone = -3\n").deadzone_percent == 0);
}

TEST_CASE("mouse button bindings round-trip, label cleanly, and reject invalid codes") {
    struct Case {
        const char* text;
        const char* label;
    };
    for (const auto& c : std::initializer_list<Case>{
             {"mouse:left", "LMB"},
             {"mouse:right", "RMB"},
             {"mouse:middle", "MMB"},
             {"mouse:x1", "MOUSE 4"},
             {"mouse:x2", "MOUSE 5"},
         }) {
        Binding b;
        REQUIRE_MESSAGE(Binding::parse(c.text, b), c.text);
        CHECK(b.source == BindSource::MouseButton);
        CHECK(b.text() == c.text);
        CHECK(b.label() == c.label);
    }

    Binding bad;
    CHECK_FALSE(Binding::parse("mouse:", bad));
    CHECK_FALSE(Binding::parse("mouse:wheelup", bad));
    CHECK_FALSE(Binding::parse("mouse:x3", bad));
    CHECK_FALSE(Binding::parse("mouse:LEFT", bad));
}

TEST_CASE("mouse_aim and mouse_sensitivity serialize, round-trip, and clamp") {
    Bindings a = Bindings::defaults();
    CHECK(a.mouse_aim == false);
    CHECK(a.mouse_sensitivity == 50);

    a.mouse_aim = true;
    a.mouse_sensitivity = 75;
    a.keyboard[PadControl::RightTrigger] = Binding{BindSource::MouseButton, "left", 1};
    const std::string text = a.to_text();
    CHECK(text.find("mouse_aim = 1") != std::string::npos);
    CHECK(text.find("mouse_sensitivity = 75") != std::string::npos);
    CHECK(text.find("rtrigger = mouse:left") != std::string::npos);

    std::string w;
    const Bindings b = Bindings::from_text(text, &w);
    CHECK(w.empty());
    CHECK(b.mouse_aim == true);
    CHECK(b.mouse_sensitivity == 75);
    CHECK(b.keyboard[PadControl::RightTrigger].text() == "mouse:left");

    CHECK(Bindings::from_text("mouse_sensitivity = 500\n").mouse_sensitivity == 100);
    CHECK(Bindings::from_text("mouse_sensitivity = 0\n").mouse_sensitivity == 1);
    CHECK(Bindings::from_text("mouse_sensitivity = -10\n").mouse_sensitivity == 1);

    std::string bad_warn;
    const Bindings c = Bindings::from_text("mouse_sensitivity = fast\n", &bad_warn);
    CHECK(c.mouse_sensitivity == 50);
    CHECK(bad_warn.find("mouse_sensitivity") != std::string::npos);
}

TEST_CASE("wasd_mouse_preset configures conflict-free WASD+Mouse layout and migrates legacy duplicates") {
    const Bindings d = Bindings::defaults();
    CHECK(d.keyboard[PadControl::StickUp].text() == "key:Up");
    CHECK(d.keyboard[PadControl::A].text() == "key:Z");

    const DeviceBindings p = Bindings::wasd_mouse_preset();
    CHECK(p[PadControl::StickUp].text() == "key:W");
    CHECK_FALSE(p.slot(PadControl::StickUp, 1).bound());
    CHECK(p[PadControl::StickDown].text() == "key:S");
    CHECK_FALSE(p.slot(PadControl::StickDown, 1).bound());
    CHECK(p[PadControl::StickLeft].text() == "key:A");
    CHECK_FALSE(p.slot(PadControl::StickLeft, 1).bound());
    CHECK(p[PadControl::StickRight].text() == "key:D");
    CHECK_FALSE(p.slot(PadControl::StickRight, 1).bound());

    CHECK(p[PadControl::Up].text() == "key:Up");
    CHECK(p[PadControl::Down].text() == "key:Down");
    CHECK(p[PadControl::Left].text() == "key:Left");
    CHECK(p[PadControl::Right].text() == "key:Right");

    CHECK(p[PadControl::LeftTrigger].text() == "key:Z");
    CHECK(p[PadControl::RightTrigger].text() == "key:C");
    CHECK_FALSE(p.slot(PadControl::RightTrigger, 1).bound());

    CHECK(p[PadControl::A].text() == "mouse:left");
    CHECK(p.slot(PadControl::A, 1).text() == "key:Space");
    CHECK(p[PadControl::B].text() == "mouse:right");
    CHECK(p.slot(PadControl::B, 1).text() == "key:Left Shift");
    CHECK(p[PadControl::X].text() == "key:E");
    CHECK(p[PadControl::Y].text() == "key:Q");
    CHECK(p[PadControl::Start].text() == "key:Return");

    // Enforce zero duplicate physical bindings across all controls and slots in the preset.
    std::vector<std::string> seen;
    for (unsigned i = 0; i < kPadControlCount; ++i) {
        const auto ctrl = static_cast<PadControl>(i);
        for (unsigned slot = 0; slot < kBindingSlots; ++slot) {
            const Binding& b = p.slot(ctrl, slot);
            if (!b.bound())
                continue;
            const std::string t = b.text();
            CHECK(std::find(seen.begin(), seen.end(), t) == seen.end());
            seen.push_back(t);
        }
    }

    // Legacy v0.1.0 duplicate preset migration removes LMB/RMB conflicts automatically.
    const std::string legacy =
        "version = 1\n"
        "[keyboard]\n"
        "a = key:Space\n"
        "b = key:Left Shift\n"
        "ltrigger = mouse:right\n"
        "rtrigger = mouse:left\n"
        "a.2 = mouse:left\n"
        "b.2 = mouse:right\n"
        "rtrigger.2 = key:Right Ctrl\n";
    const Bindings migrated = Bindings::from_text(legacy);
    CHECK(migrated.keyboard[PadControl::A].text() == "mouse:left");
    CHECK(migrated.keyboard.slot(PadControl::A, 1).text() == "key:Space");
    CHECK(migrated.keyboard[PadControl::B].text() == "mouse:right");
    CHECK(migrated.keyboard.slot(PadControl::B, 1).text() == "key:Left Shift");
    CHECK(migrated.keyboard[PadControl::LeftTrigger].text() == "key:Z");
    CHECK(migrated.keyboard[PadControl::RightTrigger].text() == "key:C");
    CHECK_FALSE(migrated.keyboard.slot(PadControl::RightTrigger, 1).bound());
}

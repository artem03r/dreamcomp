#include "dream/render/input.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace dream::render {
namespace {

struct Entry {
    PadControl c;
    const char* key;    // in the file
    const char* label;  // in the UI
};

// The file keys are a promise: change one and everybody's binding for it silently reverts.
constexpr Entry kEntries[] = {
    {PadControl::A, "a", "A"},
    {PadControl::B, "b", "B"},
    {PadControl::X, "x", "X"},
    {PadControl::Y, "y", "Y"},
    {PadControl::Start, "start", "START"},
    {PadControl::Up, "dpad_up", "D-PAD UP"},
    {PadControl::Down, "dpad_down", "D-PAD DOWN"},
    {PadControl::Left, "dpad_left", "D-PAD LEFT"},
    {PadControl::Right, "dpad_right", "D-PAD RIGHT"},
    {PadControl::LeftTrigger, "ltrigger", "L TRIGGER"},
    {PadControl::RightTrigger, "rtrigger", "R TRIGGER"},
    {PadControl::StickUp, "stick_up", "STICK UP"},
    {PadControl::StickDown, "stick_down", "STICK DOWN"},
    {PadControl::StickLeft, "stick_left", "STICK LEFT"},
    {PadControl::StickRight, "stick_right", "STICK RIGHT"},
};
static_assert(sizeof kEntries / sizeof kEntries[0] == kPadControlCount,
              "every PadControl needs a file key and a label");

std::string trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

std::string upper(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

struct MouseButtonInfo {
    const char* code;
    const char* label;
};

constexpr MouseButtonInfo kMouseButtons[] = {
    {"left", "LMB"},
    {"right", "RMB"},
    {"middle", "MMB"},
    {"x1", "MOUSE 4"},
    {"x2", "MOUSE 5"},
};

const MouseButtonInfo* find_mouse_button(std::string_view code) noexcept {
    for (const auto& m : kMouseButtons) {
        if (code == m.code)
            return &m;
    }
    return nullptr;
}

}  // namespace

const char* pad_control_label(PadControl c) {
    return kEntries[static_cast<unsigned>(c)].label;
}

const char* pad_control_key(PadControl c) {
    return kEntries[static_cast<unsigned>(c)].key;
}

bool pad_control_from_key(std::string_view key, PadControl& out) {
    for (const Entry& e : kEntries) {
        if (key == e.key) {
            out = e.c;
            return true;
        }
    }
    return false;
}

std::string Binding::text() const {
    switch (source) {
        case BindSource::Key:
            return "key:" + code;
        case BindSource::Button:
            return "button:" + code;
        case BindSource::Axis:
            return "axis:" + code + (sign < 0 ? "-" : "+");
        case BindSource::MouseButton:
            return "mouse:" + code;
        case BindSource::None:
            break;
    }
    return {};
}

bool Binding::parse(std::string_view text, Binding& out) {
    const auto colon = text.find(':');
    if (colon == std::string_view::npos)
        return false;
    const std::string_view kind = text.substr(0, colon);
    std::string code(text.substr(colon + 1));
    if (code.empty())
        return false;
    out = Binding{};
    if (kind == "key") {
        out.source = BindSource::Key;
    } else if (kind == "button") {
        out.source = BindSource::Button;
    } else if (kind == "mouse") {
        if (!find_mouse_button(code))
            return false;
        out.source = BindSource::MouseButton;
    } else if (kind == "axis") {
        out.source = BindSource::Axis;
        // The sign is the last character, and it is required: an axis without a half is ambiguous
        // and guessing "+" would bind the wrong direction half the time.
        if (code.back() == '-') {
            out.sign = -1;
        } else if (code.back() == '+') {
            out.sign = 1;
        } else {
            return false;
        }
        code.pop_back();
        if (code.empty())
            return false;
    } else {
        return false;
    }
    out.code = code;
    return true;
}

std::string Binding::label() const {
    if (!bound())
        return "--";
    if (source == BindSource::MouseButton) {
        if (const auto* info = find_mouse_button(code))
            return info->label;
    }
    if (source == BindSource::Axis)
        return upper(code) + (sign < 0 ? " -" : " +");
    return upper(code);
}

Bindings Bindings::defaults() {
    Bindings k;
    auto key = [](const char* name) { return Binding{BindSource::Key, name, 1}; };
    // The keyboard table the launcher has always had, so a first run with no file behaves exactly
    // as before this existed.
    k.keyboard[PadControl::A] = key("Z");
    k.keyboard[PadControl::B] = key("X");
    k.keyboard[PadControl::X] = key("A");
    k.keyboard[PadControl::Y] = key("S");
    k.keyboard[PadControl::Start] = key("Return");
    k.keyboard[PadControl::Up] = key("Up");
    k.keyboard[PadControl::Down] = key("Down");
    k.keyboard[PadControl::Left] = key("Left");
    k.keyboard[PadControl::Right] = key("Right");
    k.keyboard[PadControl::LeftTrigger] = key("Q");
    k.keyboard[PadControl::RightTrigger] = key("W");
    // The d-pad drives the stick as well, which is what the launcher did before there were
    // bindings: a title that steers with the stick and ignores the d-pad is otherwise unplayable
    // from a keyboard. Visible in the UI as a real binding rather than hidden in the launcher.
    k.keyboard[PadControl::StickUp] = key("Up");
    k.keyboard[PadControl::StickDown] = key("Down");
    k.keyboard[PadControl::StickLeft] = key("Left");
    k.keyboard[PadControl::StickRight] = key("Right");

    auto btn = [](const char* name) { return Binding{BindSource::Button, name, 1}; };
    auto axis = [](const char* name, int sign) { return Binding{BindSource::Axis, name, sign}; };
    // SDL's own gamepad names, so any pad it recognises works on first plug-in with no UI visit.
    // The Dreamcast's A and B sit where a modern pad's A and B do; X and Y likewise.
    k.gamepad[PadControl::A] = btn("a");
    k.gamepad[PadControl::B] = btn("b");
    k.gamepad[PadControl::X] = btn("x");
    k.gamepad[PadControl::Y] = btn("y");
    k.gamepad[PadControl::Start] = btn("start");
    k.gamepad[PadControl::Up] = btn("dpup");
    k.gamepad[PadControl::Down] = btn("dpdown");
    k.gamepad[PadControl::Left] = btn("dpleft");
    k.gamepad[PadControl::Right] = btn("dpright");
    k.gamepad[PadControl::LeftTrigger] = axis("lefttrigger", 1);
    k.gamepad[PadControl::RightTrigger] = axis("righttrigger", 1);
    k.gamepad[PadControl::StickUp] = axis("lefty", -1);
    k.gamepad[PadControl::StickDown] = axis("lefty", 1);
    k.gamepad[PadControl::StickLeft] = axis("leftx", -1);
    k.gamepad[PadControl::StickRight] = axis("leftx", 1);
    return k;
}

DeviceBindings Bindings::wasd_mouse_preset() {
    DeviceBindings d;
    auto key = [](const char* name) { return Binding{BindSource::Key, name, 1}; };
    auto mouse = [](const char* name) { return Binding{BindSource::MouseButton, name, 1}; };

    d[PadControl::StickUp] = key("W");
    d[PadControl::StickDown] = key("S");
    d[PadControl::StickLeft] = key("A");
    d[PadControl::StickRight] = key("D");

    d[PadControl::Up] = key("Up");
    d[PadControl::Down] = key("Down");
    d[PadControl::Left] = key("Left");
    d[PadControl::Right] = key("Right");

    d[PadControl::LeftTrigger] = key("Z");
    d[PadControl::RightTrigger] = key("C");

    d[PadControl::A] = mouse("left");
    d.slot(PadControl::A, 1) = key("Space");
    d[PadControl::B] = mouse("right");
    d.slot(PadControl::B, 1) = key("Left Shift");
    d[PadControl::X] = key("E");
    d[PadControl::Y] = key("Q");
    d[PadControl::Start] = key("Return");
    return d;
}

std::string Bindings::to_text() const {
    std::ostringstream o;
    o << "# dream-recomp input bindings. Rewritten whenever they change in the UI.\n"
      << "# Physical inputs are SDL's own names, so this file survives an SDL upgrade.\n"
      << "version = 1\n"
      << "deadzone = " << deadzone_percent << "\n"
      << "trigger_ramp = " << (trigger_ramp ? 1 : 0) << "\n"
      << "mouse_aim = " << (mouse_aim ? 1 : 0) << "\n"
      << "mouse_sensitivity = " << std::clamp(mouse_sensitivity, 1, 100) << "\n";
    auto section = [&o](const char* name, const DeviceBindings& d) {
        o << "\n[" << name << "]\n";
        for (unsigned i = 0; i < kPadControlCount; ++i) {
            const auto c = static_cast<PadControl>(i);
            o << pad_control_key(c) << " = " << d[c].text() << "\n";
        }
        // The second slots (dreamcomp), only where bound: "a.2 = key:Space".
        for (unsigned i = 0; i < kPadControlCount; ++i) {
            const auto c = static_cast<PadControl>(i);
            if (d.slot(c, 1).bound())
                o << pad_control_key(c) << ".2 = " << d.slot(c, 1).text() << "\n";
        }
    };
    section("keyboard", keyboard);
    section("gamepad", gamepad);
    return o.str();
}

Bindings Bindings::from_text(std::string_view text, std::string* warnings) {
    // Start from the defaults rather than from nothing: a file that sets half the controls leaves
    // the other half working, and a file that is complete nonsense leaves the game playable. A
    // binding UI whose config file can brick the controls is worse than no binding UI.
    Bindings out = Bindings::defaults();
    auto warn = [warnings](const std::string& s) {
        if (warnings)
            *warnings += s + "\n";
    };
    DeviceBindings* current = nullptr;
    std::string line;
    std::istringstream in{std::string(text)};
    unsigned lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        const std::string s = trim(line);
        if (s.empty() || s[0] == '#')
            continue;
        if (s.front() == '[' && s.back() == ']') {
            const std::string name = trim(s.substr(1, s.size() - 2));
            if (name == "keyboard")
                current = &out.keyboard;
            else if (name == "gamepad")
                current = &out.gamepad;
            else {
                current = nullptr;
                warn("line " + std::to_string(lineno) + ": unknown section [" + name + "]");
            }
            continue;
        }
        const auto eq = s.find('=');
        if (eq == std::string::npos) {
            warn("line " + std::to_string(lineno) + ": not a setting");
            continue;
        }
        const std::string key = trim(s.substr(0, eq));
        const std::string value = trim(s.substr(eq + 1));
        if (!current) {
            if (key == "deadzone") {
                // Clamped rather than rejected: a nonsensical number should not cost the whole
                // file, and a 100% dead zone would mean a stick that never moves.
                try {
                    out.deadzone_percent = std::clamp(std::stoi(value), 0, 90);
                } catch (...) {
                    warn("line " + std::to_string(lineno) + ": deadzone is not a number: " + value);
                }
            } else if (key == "trigger_ramp") {
                out.trigger_ramp = value != "0";
            } else if (key == "mouse_aim") {
                out.mouse_aim = value != "0";
            } else if (key == "mouse_sensitivity") {
                try {
                    out.mouse_sensitivity = std::clamp(std::stoi(value), 1, 100);
                } catch (...) {
                    warn("line " + std::to_string(lineno) + ": mouse_sensitivity is not a number: " +
                         value);
                }
            } else if (key != "version") {
                warn("line " + std::to_string(lineno) + ": unknown setting " + key);
            }
            continue;
        }
        PadControl c{};
        unsigned slot = 0;
        std::string name = key;
        if (name.size() > 2 && name.compare(name.size() - 2, 2, ".2") == 0) {
            name.resize(name.size() - 2);
            slot = 1;
        }
        if (!pad_control_from_key(name, c)) {
            warn("line " + std::to_string(lineno) + ": unknown control " + key);
            continue;
        }
        if (value.empty()) {
            current->slot(c, slot) = Binding{};  // deliberately unbound
            continue;
        }
        Binding b;
        if (!Binding::parse(value, b)) {
            warn("line " + std::to_string(lineno) + ": cannot read binding " + value);
            continue;
        }
        current->slot(c, slot) = b;
    }
    // Migrate v0.1.0 WASD+Mouse duplicate preset where mouse clicks triggered both fire and triggers.
    if (out.keyboard[PadControl::RightTrigger].text() == "mouse:left" &&
        out.keyboard.slot(PadControl::A, 1).text() == "mouse:left") {
        out.keyboard[PadControl::RightTrigger] = Binding{BindSource::Key, "C", 1};
        if (out.keyboard.slot(PadControl::RightTrigger, 1).text() == "key:Right Ctrl")
            out.keyboard.slot(PadControl::RightTrigger, 1) = Binding{};
        out.keyboard[PadControl::A] = Binding{BindSource::MouseButton, "left", 1};
        out.keyboard.slot(PadControl::A, 1) = Binding{BindSource::Key, "Space", 1};
    }
    if (out.keyboard[PadControl::LeftTrigger].text() == "mouse:right" &&
        out.keyboard.slot(PadControl::B, 1).text() == "mouse:right") {
        out.keyboard[PadControl::LeftTrigger] = Binding{BindSource::Key, "Z", 1};
        out.keyboard[PadControl::B] = Binding{BindSource::MouseButton, "right", 1};
        out.keyboard.slot(PadControl::B, 1) = Binding{BindSource::Key, "Left Shift", 1};
    }
    return out;
}

}  // namespace dream::render

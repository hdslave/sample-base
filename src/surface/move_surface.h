// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>

// Ableton Move's controls, as a device that is a Move (melodee-move's drivers) hands them to an app: the
// driver decodes the Move's own MIDI into these and App::move_input() gets them on the MIDI thread, beside
// the external ports' messages, as App::gamepad() gets a game controller's. The MPC has none.
//
// The numbers are the Move's own, as Schwung lists them (its shared/constants.mjs, after Cycling '74's
// rnbo.move.control; MIT, facts about the hardware): the surface sends on channel 16.
//   Pads     notes 68-99, bottom left to top right in rows of eight; velocity, then polyphonic pressure.
//   Steps    notes 16-31, step 1 to 16.
//   Touch    notes 0-9: knobs 1-8, the volume knob, the wheel; 64 and up touched.
//   Knobs    CC 71-78, the volume knob CC 79 and the wheel CC 14, relative: 1-63 clockwise, 64-127 the other way.
//   Buttons  CCs, 127 pressed and 0 released (move_buttons below).
//   Sense    CC 114 the audio input (0 microphone, 127 line in), CC 115 the output (0 speaker, 127 line out).
// The lights (surface/move_lights.h) answer to the same numbers on the same channel: pads and steps by note, the
// buttons and the knobs' rings by CC, the icons under the steps CC 16-31.
namespace move_surface {

constexpr uint8_t channel = 15; // MIDI channel 16, as a status nibble
constexpr uint8_t pad_first_note = 68, step_first_note = 16;
constexpr unsigned pads = 32, pad_columns = 8, pad_rows = 4, steps = 16, knobs = 8, touches = 10;
constexpr uint8_t knob_first_cc = 71, volume_cc = 79, wheel_cc = 14, in_sense_cc = 114, out_sense_cc = 115;
constexpr uint8_t step_icon_first_cc = 16; // the icon under step 1; step 16's is CC 31 (lights only)
constexpr unsigned touch_volume = 8, touch_wheel = 9;

enum class Button : uint8_t {
    WheelPush, Row1, Row2, Row3, Row4, Shift, Menu, Back, Capture, Down, Up, Undo,
    Loop, Copy, Left, Right, Play, Rec, Mute, Sample, Delete, Count
};
enum class Led : uint8_t { None, White, Rgb };
struct ButtonInfo { uint8_t cc; const char* name; Led led; };
// Row 1 is the top track button, beside the top row of pads. The names are the commands' (move_command_events).
constexpr std::array<ButtonInfo, size_t(Button::Count)> buttons {{
    {3, "wheel-push", Led::None}, {43, "row1", Led::Rgb}, {42, "row2", Led::Rgb}, {41, "row3", Led::Rgb},
    {40, "row4", Led::Rgb}, {49, "shift", Led::White}, {50, "menu", Led::White}, {51, "back", Led::White},
    {52, "capture", Led::White}, {54, "down", Led::White}, {55, "up", Led::White}, {56, "undo", Led::White},
    {58, "loop", Led::White}, {60, "copy", Led::White}, {62, "left", Led::White}, {63, "right", Led::White},
    {85, "play", Led::Rgb}, {86, "rec", Led::Rgb}, {88, "mute", Led::White}, {118, "sample", Led::Rgb},
    {119, "delete", Led::White},
}};

constexpr uint8_t pad_note(unsigned pad) { return uint8_t(pad_first_note + pad); }
constexpr uint8_t step_note(unsigned step) { return uint8_t(step_first_note + step); }
constexpr uint8_t button_cc(Button b) { return buttons[size_t(b)].cc; }
constexpr unsigned pad_row(unsigned pad) { return pad / pad_columns; } // 0 the bottom row
constexpr unsigned pad_column(unsigned pad) { return pad % pad_columns; }
constexpr int relative(uint8_t value) { return value == 0 ? 0 : value < 64 ? int(value) : int(value) - 128; }

} // namespace move_surface

// One change on the Move's surface. `timestamp_ns` is when it came in, CLOCK_MONOTONIC; 0 for one made up by
// the runtime (the `move` command).
struct MoveInput {
    enum class Kind : uint8_t { None, Pad, Pressure, Step, Button, Knob, Volume, Wheel, Touch, InSense, OutSense };
    Kind kind = Kind::None;
    uint8_t index = 0;   // Pad 0-31, Step 0-15, a Button, Knob 0-7, Touch 0-9
    bool down = false;   // Pads, steps, buttons and touches
    uint8_t value = 0;   // velocity, pressure or the sense value
    int delta = 0;       // Knob, Volume, Wheel: detents, positive clockwise
    uint64_t timestamp_ns = 0;
    move_surface::Button button() const { return move_surface::Button(index); }
};

// One message from the Move's surface; Kind::None for anything else. Any channel, so a remapped port still works.
inline MoveInput decode_move(const uint8_t* bytes, size_t size, uint64_t timestamp_ns = 0) {
    using namespace move_surface;
    MoveInput in;
    in.timestamp_ns = timestamp_ns;
    if (size < 3) return in;
    const unsigned kind = bytes[0] & 0xf0;
    const uint8_t number = bytes[1] & 0x7f, value = bytes[2] & 0x7f;
    if (kind == 0x80 || kind == 0x90) {
        const bool on = kind == 0x90 && value != 0;
        if (number >= pad_first_note && number < pad_first_note + pads) {
            in.kind = MoveInput::Kind::Pad; in.index = uint8_t(number - pad_first_note); in.down = on; in.value = on ? value : 0;
        } else if (number >= step_first_note && number < step_first_note + steps) {
            in.kind = MoveInput::Kind::Step; in.index = uint8_t(number - step_first_note); in.down = on; in.value = on ? value : 0;
        } else if (number < touches) {
            in.kind = MoveInput::Kind::Touch; in.index = number; in.down = on && value >= 64;
        }
    } else if (kind == 0xa0) {
        if (number >= pad_first_note && number < pad_first_note + pads) {
            in.kind = MoveInput::Kind::Pressure; in.index = uint8_t(number - pad_first_note); in.value = value;
        }
    } else if (kind == 0xb0) {
        if (number >= knob_first_cc && number < knob_first_cc + knobs) {
            in.kind = MoveInput::Kind::Knob; in.index = uint8_t(number - knob_first_cc); in.delta = relative(value);
        } else if (number == volume_cc) {
            in.kind = MoveInput::Kind::Volume; in.delta = relative(value);
        } else if (number == wheel_cc) {
            in.kind = MoveInput::Kind::Wheel; in.delta = relative(value);
        } else if (number == in_sense_cc || number == out_sense_cc) {
            in.kind = number == in_sense_cc ? MoveInput::Kind::InSense : MoveInput::Kind::OutSense; in.value = value;
        } else {
            for (size_t n = 0; n < buttons.size(); ++n)
                if (buttons[n].cc == number) {
                    in.kind = MoveInput::Kind::Button; in.index = uint8_t(n); in.down = value != 0; in.value = value;
                    break;
                }
        }
    }
    return in;
}

// The audio thread's way in for a device whose controls come in its own audio cycle (Ableton Move's SPI cycle): the
// driver calls move_now() with each control in the cycle that read it, before that cycle's render(), so a pad can
// sound in the block it was read; the control then reaches App::move_input() on the MIDI thread as ever. The
// runtime points it at App::move_now() (run_app()); nothing is called before it does, nor on a device that never
// calls it (the MPC). The hook must not allocate, lock, wait or touch files.
using MoveNowHook = void (*)(void* context, const MoveInput& input);
struct MoveNowRoute {
    std::atomic<MoveNowHook> hook {nullptr};
    std::atomic<void*> context {nullptr};
};
inline MoveNowRoute& move_now_route() {
    static MoveNowRoute route;
    return route;
}
inline void move_now(const MoveInput& input) {
    auto& route = move_now_route();
    if (MoveNowHook hook = route.hook.load(std::memory_order_acquire)) hook(route.context.load(std::memory_order_relaxed), input);
}

inline MoveInput move_key(move_surface::Button b, bool down) {
    MoveInput in;
    in.kind = MoveInput::Kind::Button; in.index = uint8_t(b); in.down = down; in.value = down ? 127 : 0;
    return in;
}

// The runtime's `move` command (runtime/commands.cpp), as if by hand:
//   [press] BUTTON          down, then up       hold BUTTON / release BUTTON
//   pad N [VELOCITY]        pad 1-32 down, then up (velocity 100)
//   step N                  step 1-16 down, then up
//   knob N DELTA            knob 1-8 turned DELTA detents (+3, -2)
//   wheel DELTA | volume DELTA
// Fills `out` and returns how many events it makes (1 or 2), 0 for a line it does not take.
inline unsigned move_command_events(const std::string& text, MoveInput (&out)[2]) {
    using namespace move_surface;
    std::istringstream fields(text);
    std::string verb, a, b, extra;
    fields >> verb >> a >> b >> extra;
    if (!extra.empty()) return 0;
    auto number = [](const std::string& s, long low, long high, long& v) {
        if (s.empty()) return false;
        char* end = nullptr;
        v = std::strtol(s.c_str(), &end, 10);
        return !*end && v >= low && v <= high;
    };
    auto named = [](const std::string& s, Button& found) {
        for (size_t n = 0; n < buttons.size(); ++n) if (s == buttons[n].name) { found = Button(n); return true; }
        return false;
    };
    long n = 0, v = 0;
    Button found {};
    if ((verb == "pad" || verb == "step") && number(a, 1, verb == "pad" ? pads : steps, n)) {
        long velocity = 100;
        if (!b.empty() && !number(b, 1, 127, velocity)) return 0;
        if (verb == "step" && !b.empty()) return 0;
        out[0] = MoveInput {};
        out[0].kind = verb == "pad" ? MoveInput::Kind::Pad : MoveInput::Kind::Step;
        out[0].index = uint8_t(n - 1); out[0].down = true; out[0].value = uint8_t(velocity);
        out[1] = out[0]; out[1].down = false; out[1].value = 0;
        return 2;
    }
    if (verb == "knob" && number(a, 1, knobs, n) && number(b, -63, 63, v) && v) {
        out[0] = MoveInput {}; out[0].kind = MoveInput::Kind::Knob; out[0].index = uint8_t(n - 1); out[0].delta = int(v);
        return 1;
    }
    if ((verb == "wheel" || verb == "volume") && b.empty() && number(a, -63, 63, v) && v) {
        out[0] = MoveInput {}; out[0].kind = verb == "wheel" ? MoveInput::Kind::Wheel : MoveInput::Kind::Volume; out[0].delta = int(v);
        return 1;
    }
    if (named(verb, found) && a.empty()) verb = "press", a = buttons[size_t(found)].name;
    if (!b.empty() || !named(a, found)) return 0;
    if (verb == "press") { out[0] = move_key(found, true); out[1] = move_key(found, false); return 2; }
    if (verb == "hold" || verb == "release") { out[0] = move_key(found, verb == "hold"); return 1; }
    return 0;
}

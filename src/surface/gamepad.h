// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>

// A game controller's keys and sticks, as a device with one (a handheld such
// as the TrimUI Brick, or a pad plugged in) hands them to an app: the
// gamepad driver (drivers/hardware_midi.h, read_gamepad()) turns its own
// codes into these, and App::gamepad() gets them on the MIDI thread beside
// the control surface's messages. The MPC has none. The keys are named by
// what is printed on them, so an app's hints match the hardware; where each
// face key sits differs between makers (the Brick has A east, B south).
// The system's own keys (home, volume, power, a hold switch) stay the
// driver's and never arrive here.
enum class GamepadKey : uint8_t {
    Up, Down, Left, Right, // the D-pad
    A, B, X, Y,            // the face keys, by their printed letter
    L1, R1, L2, R2,        // the shoulders; an analogue trigger is a key, down past halfway
    L3, R3,                // the stick clicks
    Select, Start, Menu,   // the small keys in the middle
    F1, F2,                // extra keys some pads have (the Brick's lit FN keys)
    Count
};
enum class GamepadStick : uint8_t { Left, Right, Count };

// One change: a key down or up, or a stick moved to (x, y), each -1..1 with
// right and up positive and 0, 0 at rest (the driver's dead zone applied).
// `timestamp_ns` is when it came in, CLOCK_MONOTONIC; 0 for one made up by
// the runtime (the `gamepad` command).
struct GamepadEvent {
    enum class Kind : uint8_t { Key, Stick } kind = Kind::Key;
    GamepadKey key = GamepadKey::Count;
    bool down = false;
    GamepadStick stick = GamepadStick::Left;
    float x = 0, y = 0;
    uint64_t timestamp_ns = 0;
};

inline GamepadEvent gamepad_key(GamepadKey key, bool down, uint64_t timestamp_ns = 0) {
    GamepadEvent e;
    e.kind = GamepadEvent::Kind::Key; e.key = key; e.down = down; e.timestamp_ns = timestamp_ns;
    return e;
}
inline GamepadEvent gamepad_stick(GamepadStick stick, float x, float y, uint64_t timestamp_ns = 0) {
    GamepadEvent e;
    e.kind = GamepadEvent::Kind::Stick; e.stick = stick; e.x = x; e.y = y; e.timestamp_ns = timestamp_ns;
    return e;
}

// Lower-case names for commands and logs: "up", "a", "l1", "select", "f1".
inline const char* gamepad_key_name(GamepadKey key) {
    static const char* const names[] {"up", "down", "left", "right", "a", "b", "x", "y", "l1", "r1", "l2", "r2",
                                      "l3", "r3", "select", "start", "menu", "f1", "f2"};
    static_assert(sizeof(names) / sizeof(names[0]) == size_t(GamepadKey::Count), "a name for every key");
    return key < GamepadKey::Count ? names[size_t(key)] : "";
}
inline bool gamepad_key_named(const std::string& name, GamepadKey& key) {
    for (unsigned k = 0; k < unsigned(GamepadKey::Count); ++k)
        if (name == gamepad_key_name(GamepadKey(k))) { key = GamepadKey(k); return true; }
    return false;
}
inline const char* gamepad_stick_name(GamepadStick stick) { return stick == GamepadStick::Right ? "right" : "left"; }

// The runtime's `gamepad` command (runtime/commands.cpp), as if by hand:
//   [press] KEY      the key down, then up
//   hold KEY         down        release KEY   up
//   stick left|right X Y         a stick to x, y (-1..1, up positive); 0 0 lets it go
// Fills `out` and returns how many events it makes (1 or 2), 0 for a line it does not take.
inline unsigned gamepad_command_events(const std::string& text, GamepadEvent (&out)[2]) {
    std::istringstream fields(text);
    std::string verb, name, extra;
    fields >> verb;
    GamepadKey key {};
    if (verb == "stick") {
        std::string x, y;
        fields >> name >> x >> y;
        if (name != "left" && name != "right") return 0;
        char* end = nullptr;
        float fx = std::strtof(x.c_str(), &end);
        if (x.empty() || *end) return 0;
        float fy = std::strtof(y.c_str(), &end);
        if (y.empty() || *end || fx < -1 || fx > 1 || fy < -1 || fy > 1 || (fields >> extra)) return 0;
        out[0] = gamepad_stick(name == "right" ? GamepadStick::Right : GamepadStick::Left, fx, fy);
        return 1;
    }
    if (gamepad_key_named(verb, key)) { if (fields >> extra) return 0; verb = "press"; }
    else if (!(fields >> name) || !gamepad_key_named(name, key) || (fields >> extra)) return 0;
    if (verb == "press") { out[0] = gamepad_key(key, true); out[1] = gamepad_key(key, false); return 2; }
    if (verb == "hold" || verb == "release") { out[0] = gamepad_key(key, verb == "hold"); return 1; }
    return 0;
}

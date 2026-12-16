// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/display_canvas.h"
#include "surface/gamepad.h"
#include <cassert>
#include <cstdio>
#include <string>

int main() {
    // Every key has its own name, and the name finds it again.
    for (unsigned k = 0; k < unsigned(GamepadKey::Count); ++k) {
        GamepadKey found = GamepadKey::Count;
        assert(gamepad_key_named(gamepad_key_name(GamepadKey(k)), found) && found == GamepadKey(k));
        for (unsigned j = 0; j < k; ++j) assert(std::string(gamepad_key_name(GamepadKey(j))) != gamepad_key_name(GamepadKey(k)));
    }
    GamepadKey none = GamepadKey::Count;
    assert(!gamepad_key_named("home", none) && !gamepad_key_named("A", none) && none == GamepadKey::Count);

    // The `gamepad` command: a press is down then up; hold and release one each; a stick to where it is told.
    GamepadEvent e[2];
    assert(gamepad_command_events("press a", e) == 2);
    assert(e[0].kind == GamepadEvent::Kind::Key && e[0].key == GamepadKey::A && e[0].down && !e[1].down && e[1].key == GamepadKey::A);
    assert(gamepad_command_events("l2", e) == 2 && e[0].key == GamepadKey::L2);
    assert(gamepad_command_events("hold select", e) == 1 && e[0].key == GamepadKey::Select && e[0].down);
    assert(gamepad_command_events("release f1", e) == 1 && e[0].key == GamepadKey::F1 && !e[0].down);
    assert(gamepad_command_events("stick right 0.5 -1", e) == 1);
    assert(e[0].kind == GamepadEvent::Kind::Stick && e[0].stick == GamepadStick::Right && e[0].x == 0.5f && e[0].y == -1.0f);
    for (const char* wrong : {"", "press", "press home", "press a b", "a b", "tap a", "stick up 0 0", "stick left 2 0", "stick left 0",
                              "stick left x 0", "stick left 0 0 0"})
        assert(gamepad_command_events(wrong, e) == 0);

    // The canvas: the MPC's screen alone; a larger panel's at the largest whole scale, across its middle, at the top.
    constexpr DisplayCanvas mpc;
    static_assert(mpc.screen_only() && mpc.width == 320 && mpc.scale == 1, "the MPC draws its screen alone");
    constexpr auto brick = DisplayCanvas::fit(1024, 768);
    static_assert(brick.width == 1024 && brick.height == 768 && brick.scale == 3 && brick.x == 32 && brick.y == 0 && !brick.screen_only(),
                  "the Brick's 1024 x 768: the screen at x3, 32 px in, 48 rows under it");
    constexpr auto wide = DisplayCanvas::fit(1280, 720);
    static_assert(wide.scale == 3 && wide.x == 160, "a wide panel: limited by its height");
    constexpr auto move = DisplayCanvas::small(128, 64, true);
    static_assert(move.smaller() && !move.screen_only() && move.one_colour && move.scale == 0 && !mpc.smaller() && !brick.smaller(),
                  "Ableton Move's 128 x 64: smaller than the screen, one colour, the app's own drawing");
    constexpr auto small = DisplayCanvas::fit(200, 100);
    static_assert(small.scale == 1 && small.x == 0, "never under 1, never off the left edge");
    std::puts("gamepad ok");
}

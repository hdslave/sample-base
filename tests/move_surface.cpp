// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "surface/move_surface.h"
#include <cassert>
#include <cstdio>
#include <string>

int main() {
    using namespace move_surface;
    // The Move's own messages, decoded.
    auto decode = [](uint8_t a, uint8_t b, uint8_t c) { const uint8_t m[3] {a, b, c}; return decode_move(m, 3); };
    MoveInput in = decode(0x9f, 68, 100);
    assert(in.kind == MoveInput::Kind::Pad && in.index == 0 && in.down && in.value == 100);
    in = decode(0x9f, 99, 0); // a note on at 0 is a release
    assert(in.kind == MoveInput::Kind::Pad && in.index == 31 && !in.down && in.value == 0);
    in = decode(0xaf, 70, 55);
    assert(in.kind == MoveInput::Kind::Pressure && in.index == 2 && in.value == 55);
    in = decode(0x9f, 31, 127);
    assert(in.kind == MoveInput::Kind::Step && in.index == 15 && in.down);
    in = decode(0x9f, 9, 127);
    assert(in.kind == MoveInput::Kind::Touch && in.index == touch_wheel && in.down);
    in = decode(0x9f, 3, 40); // under 64: let go
    assert(in.kind == MoveInput::Kind::Touch && !in.down);
    in = decode(0xbf, 71, 3);
    assert(in.kind == MoveInput::Kind::Knob && in.index == 0 && in.delta == 3);
    in = decode(0xbf, 78, 126);
    assert(in.kind == MoveInput::Kind::Knob && in.index == 7 && in.delta == -2);
    assert(decode(0xbf, 14, 1).kind == MoveInput::Kind::Wheel && decode(0xbf, 79, 127).delta == -1);
    in = decode(0xbf, 49, 127);
    assert(in.kind == MoveInput::Kind::Button && in.button() == Button::Shift && in.down);
    assert(!decode(0xbf, 3, 0).down && decode(0xbf, 3, 0).button() == Button::WheelPush);
    assert(decode(0xbf, 114, 127).kind == MoveInput::Kind::InSense);
    assert(decode(0xbf, 1, 1).kind == MoveInput::Kind::None && decode(0x9f, 50, 1).kind == MoveInput::Kind::None);
    const uint8_t short_message[2] {0x9f, 68};
    assert(decode_move(short_message, 2).kind == MoveInput::Kind::None);
    // Every button has its own name and CC.
    for (size_t a = 0; a < buttons.size(); ++a)
        for (size_t b = 0; b < a; ++b) assert(std::string(buttons[a].name) != buttons[b].name && buttons[a].cc != buttons[b].cc);

    // The `move` command: a press is down then up, pads and steps by their printed numbers.
    MoveInput e[2];
    assert(move_command_events("press shift", e) == 2 && e[0].button() == Button::Shift && e[0].down && !e[1].down);
    assert(move_command_events("play", e) == 2 && e[0].button() == Button::Play);
    assert(move_command_events("hold wheel-push", e) == 1 && e[0].button() == Button::WheelPush && e[0].down);
    assert(move_command_events("release row1", e) == 1 && e[0].button() == Button::Row1 && !e[0].down);
    assert(move_command_events("pad 32 90", e) == 2 && e[0].kind == MoveInput::Kind::Pad && e[0].index == 31 && e[0].value == 90 && !e[1].down);
    assert(move_command_events("pad 1", e) == 2 && e[0].value == 100);
    assert(move_command_events("step 16", e) == 2 && e[0].kind == MoveInput::Kind::Step && e[0].index == 15);
    assert(move_command_events("knob 8 -3", e) == 1 && e[0].kind == MoveInput::Kind::Knob && e[0].index == 7 && e[0].delta == -3);
    assert(move_command_events("wheel +2", e) == 1 && e[0].kind == MoveInput::Kind::Wheel && e[0].delta == 2);
    assert(move_command_events("volume -1", e) == 1 && e[0].kind == MoveInput::Kind::Volume);
    for (const char* wrong : {"", "press", "press home", "press play rec", "pad 0", "pad 33", "pad 1 0", "pad 1 128", "step 17",
                              "step 1 100", "knob 9 1", "knob 1 0", "knob 1", "wheel 0", "wheel x", "tap play", "play rec"})
        assert(move_command_events(wrong, e) == 0);
    std::puts("move surface ok");
}

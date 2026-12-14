// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "surface/move_surface.h"
#include <array>
#include <cstdint>

// Ableton Move's lights as an app asks for them: App::move_lights() sets them on the MIDI thread every 5 ms, on a
// device that is a Move, and the runtime hands them to the Move's driver (HardwareMidi::send_move_lights()), which
// shows what changed on the Move's own LEDs: its palette of 128 colours for the pads, steps, RGB buttons and the
// knobs' rings, its RGB SysEx where a pad fades, a brightness for the white buttons and the icons under the steps.
// The MPC has none: nothing calls it there.
//
// Colours are plain RGB, 0-255 a channel, as the light should look at full brightness; the driver finds the
// palette's nearest (a track colour at 0.35 of itself is that colour's dim version on the Move, about a tenth its
// dark one). A white light (move_surface::Led::White, and the step icons) shows its brightest channel as its
// brightness. Nothing is sent for a light never set, so what the Move showed stays until it is replaced.
// One thread sets and sends (the MIDI thread).
struct MoveRgb {
    uint8_t r = 0, g = 0, b = 0;
    constexpr bool operator==(const MoveRgb& o) const { return r == o.r && g == o.g && b == o.b; }
    constexpr bool operator!=(const MoveRgb& o) const { return !(*this == o); }
    constexpr bool lit() const { return r || g || b; }
    // `colour` (0xRRGGBB) at `level` 0..1 of itself.
    static constexpr MoveRgb of(uint32_t colour, float level = 1.0f) {
        auto channel = [level](uint32_t c) {
            float v = float(c & 255) * (level < 0 ? 0 : level > 1 ? 1 : level);
            return uint8_t(v + 0.5f);
        };
        return {channel(colour >> 16), channel(colour >> 8), channel(colour)};
    }
    static constexpr MoveRgb grey(uint8_t level) { return {level, level, level}; }
};

class MoveLights {
public:
    static constexpr uint32_t unset = 0xffffffff;
    static constexpr unsigned buttons = unsigned(move_surface::Button::Count);

    MoveLights() { forget(); }
    void pad(unsigned index, MoveRgb c) { if (index < move_surface::pads) pads_[index] = pack(c); } // the physical pad, bottom left first
    void step(unsigned index, MoveRgb c) { if (index < move_surface::steps) steps_[index] = pack(c); }
    void step_icon(unsigned index, uint8_t level) { if (index < move_surface::steps) icons_[index] = level; } // under step `index`
    void button(move_surface::Button b, MoveRgb c) { if (unsigned(b) < buttons) buttons_[unsigned(b)] = pack(c); }
    void button(move_surface::Button b, uint8_t white) { button(b, MoveRgb::grey(white)); }
    void knob(unsigned index, MoveRgb c) { if (index < move_surface::knobs) knobs_[index] = pack(c); } // a knob's ring
    // How long a pad takes to fade to a new colour, milliseconds (0: at once); a press still answers at once.
    void pad_fade(unsigned ms) { fade = ms; }
    // Every light off, the ones never set too.
    void all_off() {
        pads_.fill(0); steps_.fill(0); icons_.fill(0); buttons_.fill(0); knobs_.fill(0);
    }
    // Back to nothing asked for: the next app's lights start from what the Move shows.
    void forget() {
        pads_.fill(unset); steps_.fill(unset); icons_.fill(unset); buttons_.fill(unset); knobs_.fill(unset);
        fade = 0;
    }

    // What was asked for, 0xRRGGBB (icons: the level), or `unset`. For the driver, `status` and the tests.
    uint32_t pad_at(unsigned i) const { return i < pads_.size() ? pads_[i] : unset; }
    uint32_t step_at(unsigned i) const { return i < steps_.size() ? steps_[i] : unset; }
    uint32_t icon_at(unsigned i) const { return i < icons_.size() ? icons_[i] : unset; }
    uint32_t button_at(move_surface::Button b) const { return unsigned(b) < buttons ? buttons_[unsigned(b)] : unset; }
    uint32_t knob_at(unsigned i) const { return i < knobs_.size() ? knobs_[i] : unset; }
    unsigned fade_ms() const { return fade; }
    // How many lights are lit now, of those asked for.
    unsigned lit() const {
        unsigned n = 0;
        auto count = [&](const auto& all) { for (uint32_t v : all) n += v != unset && v != 0; };
        count(pads_); count(steps_); count(icons_); count(buttons_); count(knobs_);
        return n;
    }
    static constexpr MoveRgb unpack(uint32_t v) { return {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)}; }

private:
    static constexpr uint32_t pack(MoveRgb c) { return uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b; }
    std::array<uint32_t, move_surface::pads> pads_ {};
    std::array<uint32_t, move_surface::steps> steps_ {}, icons_ {};
    std::array<uint32_t, buttons> buttons_ {};
    std::array<uint32_t, move_surface::knobs> knobs_ {};
    unsigned fade = 0;
};

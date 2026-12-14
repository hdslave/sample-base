// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "drivers/display_canvas.h"
#include <juce_graphics/juce_graphics.h>
#include <string>

// Screen helpers for the runtime and for apps. The MPC's panel is 320 x 240,
// the screen every app lays out; run_app() presents what App::draw() paints
// on the display driver's canvas (session().canvas): the screen alone on the
// MPC, a larger panel's own size elsewhere, with the screen's place in it.
constexpr int screen_width = DisplayCanvas::screen_width, screen_height = DisplayCanvas::screen_height;
// The transform that puts a 320 x 240 drawing at its place on `canvas`.
inline juce::AffineTransform screen_transform(const DisplayCanvas& canvas) {
    return juce::AffineTransform::scale(float(canvas.scale)).translated(float(canvas.x), float(canvas.y));
}

// The Liberation Sans file on the MPC, or its Debian path for host builds.
juce::String default_font_path();
// Loads a font file once, for drawing text. Throws when it cannot.
juce::Typeface::Ptr load_typeface(const juce::String& path = default_font_path());
void save_png(const juce::Image& image, const std::string& path);

// A remote tool's instruction (the `prompt` command), drawn over the whole
// screen in place of the app: `|`-separated header, title, detail, status
// and footer.
void draw_prompt(juce::Graphics& g, const juce::Typeface::Ptr& typeface, const std::string& prompt);

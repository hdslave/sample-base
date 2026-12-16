// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once

// The image the runtime draws each frame (App::draw()), as the display driver
// offers it: its size, and where a screen of the MPC's 320 x 240 sits in it,
// at a whole scale. On the MPC the two are the same: 320 x 240 at 1, at 0, 0.
// A larger panel (the TrimUI Brick's 1024 x 768) offers its own size, so an
// app draws sharp at the panel's pixels: a 320 x 240 page at 3, the rest of
// the panel the app's own (Display::canvas()).
struct DisplayCanvas {
    static constexpr int screen_width = 320, screen_height = 240;
    int width = screen_width, height = screen_height; // the image
    int scale = 1, x = 0, y = 0;                      // a 320 x 240 screen in it: its scale and top left corner

    // A panel of `width` x `height`: the screen at the largest whole scale that fits, in the middle across, at
    // the top (rows left over below it, columns at both sides).
    static constexpr DisplayCanvas fit(int width, int height) {
        DisplayCanvas c;
        c.width = width; c.height = height;
        int across = width / screen_width, down = height / screen_height;
        c.scale = across < down ? across : down;
        if (c.scale < 1) c.scale = 1;
        c.x = (width - screen_width * c.scale) / 2;
        if (c.x < 0) c.x = 0;
        c.y = 0;
        return c;
    }
    bool one_colour = false; // a panel that shows one colour on black (Ableton Move's): lit where a pixel is light
    // True when the image is the screen alone, as on the MPC.
    constexpr bool screen_only() const { return width == screen_width && height == screen_height && scale == 1; }
    // A panel smaller than the MPC's screen (Ableton Move's 128 x 64): no 320 x 240 screen fits in it, so an app
    // draws for its size itself; scale 0 and no place for one.
    static constexpr DisplayCanvas small(int width, int height, bool one_colour) {
        DisplayCanvas c;
        c.width = width; c.height = height; c.scale = 0; c.one_colour = one_colour;
        return c;
    }
    constexpr bool smaller() const { return width < screen_width || height < screen_height; }
};

// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "drivers/display_damage.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// The panel put back in its own portrait orientation under the stock st7796s
// driver, with no kernel module (firmware 1.4, where LoadPin refuses
// sample-base's own panel driver). The stock driver turns the panel to
// landscape (MADCTL MY | MV) and every write crosses the panel's refresh
// (display_damage.h). Its mipi-dbi debugfs node, /sys/kernel/debug/dri/N/
// command, sends the panel any command, MADCTL too. With MV clear the
// driver's window x is a panel column (a screen row), its window y a panel
// row (a screen column), and each buffer row goes out along the refresh, as
// under the own driver. The driver's buffer is 320 x 240, so its y reaches
// panel rows 0-239 only: screen columns 0-239 go with MY set (0x80, the own
// driver's mode: buffer row = screen column), 240-319 with MY clear (0x00),
// which mirrors the frame memory's rows: buffer row = mirrored_rows - 1 -
// screen column. The driver copies a push out of the buffer during the
// DirtyFB call, so the buffer only holds each part until it is pushed.
namespace display_turn {

constexpr int width = 320, height = 240; // the screen
constexpr int split = 240;               // screen columns from here go with MY clear
constexpr int mirrored_rows = 320;       // the rows MY mirrors over on this panel (480, the ST7796S's whole memory, left the right quarter wrong)
constexpr uint8_t landscape = 0xa0, low = 0x80, high = 0x00; // MADCTL: the stock driver's, ours below and from split
static_assert(mirrored_rows - split <= height && mirrored_rows - width >= 0, "every screen column has a buffer row");

struct Part {
    uint8_t mode;       // MADCTL for this part
    int x0, y0, x1, y1; // screen columns x0..x1, rows y0..y1, inclusive
};

// The driver's clip, end exclusive (drmModeClip), in its 320 x 240 buffer.
struct Clip { int x1, y1, x2, y2; };

// The buffer row (the panel's window row) that holds screen column x.
inline int row(uint8_t mode, int x) { return mode == low ? x : mirrored_rows - 1 - x; }

// `rects` (screen) cut at split; the parts already in mode `now` first, so a
// frame changes MADCTL at most once.
inline std::vector<Part> parts(const std::vector<display_damage::Rect>& rects, int now) {
    std::vector<Part> first, second;
    for (const auto& r : rects) {
        if (r.x0 < split) (now == low ? first : second).push_back({low, r.x0, r.y0, std::min(r.x1, split - 1), r.y1});
        if (r.x1 >= split) (now == high ? first : second).push_back({high, std::max(r.x0, split), r.y0, r.x1, r.y1});
    }
    first.insert(first.end(), second.begin(), second.end());
    return first;
}

// An ARGB pixel as the panel takes it, RGB565, cut as the kernel's own
// XRGB8888 conversion cuts it. A 16 bpp buffer is sent as it is: no
// conversion in the kernel, half the bytes read from its uncached memory.
inline uint16_t rgb565(uint32_t p) { return uint16_t(((p & 0xf80000) >> 8) | ((p & 0xfc00) >> 5) | ((p & 0xf8) >> 3)); }

// The part's pixels from `frame` (the screen, width x height, a row after
// another, ARGB) into `buffer` (RGB565, `pitch` pixels a row), turned, and
// the clip that pushes them.
inline Clip stage(const Part& p, const uint32_t* frame, uint16_t* buffer, size_t pitch) {
    for (int x = p.x0; x <= p.x1; ++x) {
        uint16_t* line = buffer + size_t(row(p.mode, x)) * pitch;
        for (int y = p.y0; y <= p.y1; ++y) line[y] = rgb565(frame[size_t(y) * width + x]);
    }
    int a = row(p.mode, p.x0), b = row(p.mode, p.x1);
    return {p.y0, std::min(a, b), p.y1 + 1, std::max(a, b) + 1};
}

} // namespace display_turn

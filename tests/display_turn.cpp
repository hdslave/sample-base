// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/display_turn.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

using display_damage::Rect;
using display_turn::Part;

namespace {
constexpr int width = display_turn::width, height = display_turn::height;
constexpr int memory_columns = 320, memory_rows = display_turn::mirrored_rows; // the frame memory as MY mirrors it
constexpr uint8_t MY = 0x80, MX = 0x40, MV = 0x20;

// The panel's frame memory, written as the stock driver's DirtyFB writes it:
// a window of the 320 x 240 buffer, a buffer row after another, each address
// placed by MADCTL (MV swaps the window's axes, then MY mirrors the memory's
// rows and MX its columns).
struct Panel {
    std::vector<uint16_t> memory = std::vector<uint16_t>(size_t(memory_columns) * memory_rows, 0);
    static size_t at(uint8_t mode, int x, int y) {
        int row = (mode & MV) ? x : y, column = (mode & MV) ? y : x;
        if (mode & MY) row = memory_rows - 1 - row;
        if (mode & MX) column = memory_columns - 1 - column;
        assert(row >= 0 && row < memory_rows && column >= 0 && column < memory_columns);
        return size_t(row) * memory_columns + size_t(column);
    }
    // One DirtyFB. Each buffer row of the window lands in a single memory row
    // when MV is clear: the write runs along the panel's refresh.
    void flush(uint8_t mode, const std::vector<uint16_t>& buffer, const display_turn::Clip& c) {
        assert(c.x1 >= 0 && c.y1 >= 0 && c.x2 <= width && c.y2 <= height && c.x1 < c.x2 && c.y1 < c.y2);
        for (int y = c.y1; y < c.y2; ++y) {
            size_t first_row = at(mode, c.x1, y) / memory_columns;
            for (int x = c.x1; x < c.x2; ++x) {
                size_t place = at(mode, x, y);
                if (!(mode & MV)) assert(place / memory_columns == first_row);
                memory[place] = buffer[size_t(y) * width + size_t(x)];
            }
        }
    }
    // What the stock driver's landscape mode shows at screen (x, y).
    uint16_t shown(int x, int y) const { return memory[at(display_turn::landscape, x, y)]; }
};

struct Frame {
    std::vector<uint32_t> px = std::vector<uint32_t>(size_t(width) * height, 0xff101010);
    void fill(int x0, int y0, int x1, int y1, uint32_t c) {
        for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) px[size_t(y) * width + x] = c;
    }
};

// Sends `rects` of `now` turned; returns the MADCTL changes it took.
int send(Panel& panel, std::vector<uint16_t>& buffer, const Frame& now, const std::vector<Rect>& rects, int& mode) {
    int changes = 0;
    for (const Part& part : display_turn::parts(rects, mode)) {
        assert(!(part.mode & MV));
        assert(part.x0 <= part.x1 && part.y0 <= part.y1);
        assert(part.mode == display_turn::low ? part.x1 < display_turn::split : part.x0 >= display_turn::split);
        if (part.mode != mode) { mode = part.mode; ++changes; }
        auto clip = display_turn::stage(part, now.px.data(), buffer.data(), width);
        panel.flush(part.mode, buffer, clip);
    }
    return changes;
}

void same(const Panel& panel, const Frame& frame) {
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) assert(panel.shown(x, y) == display_turn::rgb565(frame.px[size_t(y) * width + x]));
}
}

int main() {
    Panel panel;
    std::vector<uint16_t> buffer(size_t(width) * height, 0);
    // RGB565 cut as the kernel's XRGB8888 conversion cuts it
    assert(display_turn::rgb565(0xffffffff) == 0xffff && display_turn::rgb565(0xff0000) == 0xf800);
    assert(display_turn::rgb565(0x00ff00) == 0x07e0 && display_turn::rgb565(0x0000ff) == 0x001f && display_turn::rgb565(0x070307) == 0);
    Frame was;
    srand(7);
    for (auto& p : was.px) p = 0xff000000u | uint32_t(rand() & 0xffffff);
    int mode = -1;
    { // the whole screen: one part each side of split, one MADCTL change between
        int changes = send(panel, buffer, was, {{0, 0, width - 1, height - 1}}, mode);
        assert(changes == 2);
        same(panel, was);
    }
    { // a play head moving across split, a block over it: every pixel lands where landscape would show it
        Frame now = was;
        now.fill(236, 0, 236, height - 1, 0xffffffff);
        now.fill(244, 0, 245, height - 1, 0xffffffff);
        now.fill(200, 40, 300, 60, 0xffff0000);
        auto rects = display_damage::plan(now.px.data(), was.px.data(), width, height, false);
        int changes = send(panel, buffer, now, rects, mode);
        assert(changes <= 1);
        same(panel, now);
        was = now;
    }
    { // parts already in the panel's mode go first
        auto parts = display_turn::parts({{100, 0, 300, 10}}, display_turn::high);
        assert(parts.size() == 2 && parts[0].mode == display_turn::high && parts[1].mode == display_turn::low);
        assert(parts[0].x0 == display_turn::split && parts[0].x1 == 300 && parts[1].x0 == 100 && parts[1].x1 == display_turn::split - 1);
        parts = display_turn::parts({{10, 0, 20, 10}, {250, 0, 260, 10}}, display_turn::low);
        assert(parts.size() == 2 && parts[0].mode == display_turn::low && parts[1].mode == display_turn::high);
    }
    { // many small changes on both sides
        for (int round = 0; round < 20; ++round) {
            Frame now = was;
            for (int n = 0; n < 6; ++n) {
                int x0 = rand() % width, y0 = rand() % height;
                now.fill(x0, y0, std::min(width - 1, x0 + rand() % 40), std::min(height - 1, y0 + rand() % 40), 0xff000000u | uint32_t(rand() & 0xffffff));
            }
            send(panel, buffer, now, display_damage::plan(now.px.data(), was.px.data(), width, height, false), mode);
            same(panel, now);
            was = now;
        }
    }
    std::puts("display turn ok");
    return 0;
}

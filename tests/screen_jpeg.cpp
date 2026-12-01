// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
// Screen Mirror's network pictures: baseline JPEG with a restart after every
// MCU, 4:2:0 at an even scale and 4:4:4 at an odd one, the standard Huffman
// codes (a flat grey MCU is a known pair of bytes), and an MCU whose screen
// pixels stayed the same keeps its bytes.
#include "drivers/mirror_frame.h"
#include "drivers/screen_jpeg.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

using Bytes = std::vector<uint8_t>;

// The scan's MCUs, split at the restart markers (checked to come D0, D1 ... D7, D0 in turn).
static std::vector<Bytes> segments(const Bytes& file) {
    assert(file.size() > 4 && file[0] == 0xff && file[1] == 0xd8 && file[file.size() - 2] == 0xff && file[file.size() - 1] == 0xd9);
    size_t at = 2;
    while (!(file[at] == 0xff && file[at + 1] == 0xda)) at += 2 + (size_t(file[at + 2]) << 8 | file[at + 3]); // to the scan
    at += 2 + (size_t(file[at + 2]) << 8 | file[at + 3]);
    std::vector<Bytes> out(1);
    for (; at < file.size() - 2; ++at) {
        if (file[at] != 0xff) { out.back().push_back(file[at]); continue; }
        uint8_t next = file[at + 1];
        if (next == 0x00) { out.back().push_back(0xff); out.back().push_back(0); ++at; continue; } // a stuffed byte
        assert(next == 0xd0 + (out.size() - 1) % 8);                                                     // the next restart
        out.emplace_back();
        ++at;
    }
    return out;
}

// The value of the segment `marker` (its first byte after the length) and that segment's length.
static const uint8_t* find_segment(const Bytes& file, uint8_t marker, unsigned& length) {
    for (size_t at = 2; at + 4 < file.size();) {
        length = unsigned(file[at + 2]) << 8 | file[at + 3];
        if (file[at + 1] == marker) return file.data() + at + 4;
        if (file[at + 1] == 0xda) break;
        at += 2 + length;
    }
    return nullptr;
}

static void check_frame(const Bytes& file, unsigned width, unsigned height, uint8_t luma_sampling) {
    unsigned length = 0;
    const uint8_t* sof = find_segment(file, 0xc0, length);
    assert(sof && length == 17 && sof[0] == 8);
    assert((unsigned(sof[1]) << 8 | sof[2]) == height && (unsigned(sof[3]) << 8 | sof[4]) == width);
    assert(sof[5] == 3 && sof[7] == luma_sampling && sof[10] == 0x11 && sof[13] == 0x11);
    const uint8_t* dri = find_segment(file, 0xdd, length);
    assert(dri && length == 4 && dri[0] == 0 && dri[1] == 1); // a restart after every MCU
}

int main() {
    using mirror_frame::screen_height;
    using mirror_frame::screen_width;
    std::vector<uint32_t> screen(size_t(screen_width) * screen_height, 0xff808080u); // flat grey

    // 320 x 240: 4:4:4, 8 x 8 MCUs. Flat grey is Y 0, Cb 0, Cr 0 after the level shift: each block is DC category 0
    // and an end of block, so every MCU is the bits 00 1010 / 00 00 / 00 00 padded with ones: 0x28 0x03.
    ScreenJpeg one(320, 240, 90);
    Bytes file = one.make(screen.data());
    check_frame(file, 320, 240, 0x11);
    auto parts = segments(file);
    assert(one.mcus() == 40 * 30 && parts.size() == one.mcus() && one.made_last() == one.mcus());
    for (const auto& part : parts) assert((part == Bytes {0x28, 0x03}));

    // The same screen again: nothing encoded, the same file.
    assert(one.make(screen.data()) == file && one.made_last() == 0);

    // One pixel: only its MCU is made again, and only that MCU's bytes change.
    screen[size_t(100) * screen_width + 50] = 0xffff0000u;
    Bytes changed = one.make(screen.data());
    assert(one.made_last() == 1);
    auto after = segments(changed);
    const size_t mcu = (100 / 8) * 40 + 50 / 8;
    for (size_t n = 0; n < parts.size(); ++n) assert((after[n] == parts[n]) == (n != mcu));
    // Back again: its old bytes.
    screen[size_t(100) * screen_width + 50] = 0xff808080u;
    assert(one.make(screen.data()) == file && one.made_last() == 1);

    // 640 x 480: twice, 4:2:0, 16 x 16 MCUs, each eight screen pixels square.
    ScreenJpeg two(640, 480, 90);
    file = two.make(screen.data());
    check_frame(file, 640, 480, 0x22);
    parts = segments(file);
    assert(two.mcus() == 40 * 30 && parts.size() == two.mcus());
    for (const auto& part : parts) assert(part == parts[0]); // flat: every MCU alike (no DC prediction across them)
    screen[size_t(17) * screen_width + 300] = 0xff00ff00u;
    after = segments(two.make(screen.data()));
    assert(two.made_last() == 1);
    for (size_t n = 0; n < parts.size(); ++n) assert((after[n] == parts[n]) == (n != (17 / 8) * 40 + 300 / 8));

    // 1280 x 720: three times, 4:4:4, with 160 black columns each side that never change.
    ScreenJpeg three(1280, 720, 90);
    file = three.make(screen.data());
    check_frame(file, 1280, 720, 0x11);
    parts = segments(file);
    assert(three.mcus() == 160 * 90 && parts.size() == three.mcus());
    assert(parts[0] == parts[19] && parts[0] == parts[140] && parts[0] != parts[20]); // the black, and the screen
    screen[size_t(17) * screen_width + 300] = 0xff808080u;
    after = segments(three.make(screen.data()));
    assert(three.made_last() >= 1 && three.made_last() <= 4); // the MCUs under that pixel's four-pixel group
    assert(after[0] == parts[0] && after[19] == parts[19]);

    // 1280 x 960: four times, 4:2:0, each MCU four screen pixels square.
    ScreenJpeg four(1280, 960, 90);
    file = four.make(screen.data());
    check_frame(file, 1280, 960, 0x22);
    assert(four.mcus() == 80 * 60 && segments(file).size() == four.mcus());
    screen[0] = 0xff000000u;
    four.make(screen.data());
    assert(four.made_last() == 1);

    std::puts("screen jpeg ok");
    return 0;
}

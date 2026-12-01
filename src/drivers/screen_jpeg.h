// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// The screen as a JPEG file made by the CPU, for Screen Mirror over the
// network (drivers/mirror_stream.h), where the RK3566's encoder is out of
// reach (firmware 1.4). Baseline JPEG with the example tables of ITU-T T.81
// Annex K, the screen at a whole scale centred on black
// (mirror_frame::place()): 4:2:0 at an even scale, where each colour sample
// lies inside one screen pixel, else 4:4:4, so colours stay those of the
// screen.
//
// A restart marker follows every MCU, so each MCU's bytes stand alone (byte
// aligned, no DC prediction across them). An MCU whose screen pixels are
// those of the last picture keeps its bytes: a moving play head costs the
// MCUs it crosses, not the picture. For comparison, JUCE's jpeglib took
// 6.7 ms of an A55 for a whole 320 x 240 picture and 22 ms at 640 x 480
// (2026-12-01).
class ScreenJpeg {
public:
    // width x height pictures, quality 1-100 (the IJG scale of the tables).
    ScreenJpeg(unsigned width, unsigned height, int quality);
    unsigned width() const { return picture_w; }
    unsigned height() const { return picture_h; }
    // `screen`: mirror_frame::screen_width x screen_height words, 0xAARRGGBB
    // (alpha unused). The file stays valid until the next make().
    const std::vector<uint8_t>& make(const uint32_t* screen);
    // The picture's MCUs, and how many the last make() encoded (the rest kept their bytes).
    unsigned mcus() const { return unsigned(blocks.size()); }
    unsigned made_last() const { return made; }
    // Forget the last picture: the next make() encodes every MCU.
    void reset() { have_last = false; }

private:
    // An MCU: its corner in the picture and the screen pixels under it ([x0, x1) x [y0, y1), empty on the black).
    struct Mcu { unsigned ox = 0, oy = 0, x0 = 0, x1 = 0, y0 = 0, y1 = 0; };
    void mark_changes(const uint32_t* screen);
    void encode(const Mcu& mcu, const uint32_t* screen, std::vector<uint8_t>& out) const;

    unsigned picture_w, picture_h, size; // size: an MCU's side in picture pixels, 16 (4:2:0) or 8 (4:4:4)
    unsigned scale = 1, place_x = 0, place_y = 0, mcu_columns = 0, mcu_rows = 0;
    bool subsampled;
    std::vector<int> screen_column, screen_row; // per picture column/row: its screen column/row, -1 on the black
    float luma_divisors[64], chroma_divisors[64]; // natural order, the DCT's scaling folded in
    std::vector<uint8_t> header, file;
    std::vector<Mcu> blocks;
    std::vector<std::vector<uint8_t>> segments; // each MCU's bytes, up to its restart marker
    std::vector<uint8_t> changed;               // per MCU, in make()
    std::vector<uint32_t> last;
    bool have_last = false;
    unsigned made = 0;
};

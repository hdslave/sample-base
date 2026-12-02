// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/screen_jpeg.h"
#include "drivers/mirror_frame.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
using mirror_frame::screen_height;
using mirror_frame::screen_width;

// The natural (row-major) place of the k-th coefficient in zigzag order.
constexpr uint8_t zigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

// T.81 Annex K.1, natural order.
constexpr uint8_t luma_table[64] = {
    16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,  14, 13, 16, 24, 40,  57,
    69, 56, 14, 17, 22,  29,  51,  87,  80, 62, 18, 22, 37,  56,  68,  109, 103, 77, 24, 35, 55,  64,
    81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
constexpr uint8_t chroma_table[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
    99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};

// T.81 Annex K.3: code counts by length (1-16 bits) and the symbols in code order.
constexpr uint8_t dc_symbols[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr uint8_t dc_luma_counts[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
constexpr uint8_t dc_chroma_counts[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
constexpr uint8_t ac_luma_counts[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
constexpr uint8_t ac_luma_symbols[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
    0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
    0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
    0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
constexpr uint8_t ac_chroma_counts[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
constexpr uint8_t ac_chroma_symbols[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
    0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
    0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
    0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
    0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
    0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
    0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

// A Huffman table as codes by symbol.
struct Huffman { uint16_t code[256] {}; uint8_t length[256] {}; };
Huffman make_huffman(const uint8_t* counts, const uint8_t* symbols) {
    Huffman h;
    unsigned code = 0, k = 0;
    for (unsigned length = 1; length <= 16; ++length) {
        for (unsigned i = 0; i < counts[length - 1]; ++i, ++k) { h.code[symbols[k]] = uint16_t(code++); h.length[symbols[k]] = uint8_t(length); }
        code <<= 1;
    }
    return h;
}
const Huffman dc_luma = make_huffman(dc_luma_counts, dc_symbols), dc_chroma = make_huffman(dc_chroma_counts, dc_symbols);
const Huffman ac_luma = make_huffman(ac_luma_counts, ac_luma_symbols), ac_chroma = make_huffman(ac_chroma_counts, ac_chroma_symbols);

// Bits into bytes, a 0xff followed by a stuffed 0x00, written to a buffer that holds an MCU's worst case.
struct Bits {
    uint8_t* at;
    uint32_t buffer = 0;
    int count = 0;
    void put(uint32_t value, int length) {
        buffer = (buffer << length) | (value & ((1u << length) - 1));
        count += length;
        while (count >= 8) {
            count -= 8;
            uint8_t byte = uint8_t(buffer >> count);
            *at++ = byte;
            if (byte == 0xff) *at++ = 0;
        }
    }
    void finish() { if (count) put(0x7f, 8 - count); } // padded with ones up to the byte
};
// An MCU's worst case: six blocks of 64 codes of at most 27 bits, every byte stuffed.
constexpr size_t mcu_bytes_max = 6 * 64 * 27 / 8 * 2 + 16;

unsigned magnitude_bits(int value) { unsigned v = unsigned(std::abs(value)); return v ? 32 - unsigned(__builtin_clz(v)) : 0; }

// The AAN forward DCT (Arai, Agui, Nakajima), its output scale left to the quantizer's divisors.
void forward_dct(float* d) {
    for (int pass = 0; pass < 2; ++pass) {
        const int step = pass ? 8 : 1, next = pass ? 1 : 8;
        for (int i = 0; i < 8; ++i) {
            float* p = d + i * next;
            float t0 = p[0] + p[7 * step], t7 = p[0] - p[7 * step];
            float t1 = p[step] + p[6 * step], t6 = p[step] - p[6 * step];
            float t2 = p[2 * step] + p[5 * step], t5 = p[2 * step] - p[5 * step];
            float t3 = p[3 * step] + p[4 * step], t4 = p[3 * step] - p[4 * step];
            float t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
            p[0] = t10 + t11;
            p[4 * step] = t10 - t11;
            float z1 = (t12 + t13) * 0.707106781f;
            p[2 * step] = t13 + z1;
            p[6 * step] = t13 - z1;
            t10 = t4 + t5; t11 = t5 + t6; t12 = t6 + t7;
            float z5 = (t10 - t12) * 0.382683433f;
            float z2 = 0.541196100f * t10 + z5, z4 = 1.306562965f * t12 + z5, z3 = t11 * 0.707106781f;
            float z11 = t7 + z3, z13 = t7 - z3;
            p[5 * step] = z13 + z2;
            p[3 * step] = z13 - z2;
            p[step] = z11 + z4;
            p[7 * step] = z11 - z4;
        }
    }
}

// One 8 x 8 block of level-shifted samples: transformed, quantized and coded. `previous` is the component's last DC.
void code_block(Bits& bits, float* samples, const float* divisors, int& previous, const Huffman& dc, const Huffman& ac) {
    int q[64] {};
    bool flat = true; // one colour (a screen's backgrounds): only its DC, no transform
    for (int i = 1; i < 64 && flat; ++i) flat = samples[i] == samples[0];
    if (flat) {
        float v = samples[0] * 64.0f * divisors[0];
        q[0] = std::clamp(int(v + (v < 0 ? -0.5f : 0.5f)), -2047, 2047);
    } else {
        forward_dct(samples);
        for (int k = 0; k < 64; ++k) {
            float v = samples[zigzag[k]] * divisors[zigzag[k]];
            q[k] = std::clamp(int(v + (v < 0 ? -0.5f : 0.5f)), k ? -1023 : -2047, k ? 1023 : 2047);
        }
    }
    int diff = q[0] - previous;
    previous = q[0];
    unsigned category = magnitude_bits(diff);
    bits.put(dc.code[category], dc.length[category]);
    if (category) bits.put(uint32_t(diff < 0 ? diff - 1 : diff), int(category));
    int run = 0;
    for (int k = 1; k < 64; ++k) {
        if (!q[k]) { ++run; continue; }
        for (; run > 15; run -= 16) bits.put(ac.code[0xf0], ac.length[0xf0]);
        category = magnitude_bits(q[k]);
        unsigned symbol = unsigned(run) << 4 | category;
        bits.put(ac.code[symbol], ac.length[symbol]);
        bits.put(uint32_t(q[k] < 0 ? q[k] - 1 : q[k]), int(category));
        run = 0;
    }
    if (run) bits.put(ac.code[0], ac.length[0]); // end of block
}

void put16(std::vector<uint8_t>& out, unsigned v) { out.push_back(uint8_t(v >> 8)); out.push_back(uint8_t(v)); }
void huffman_table(std::vector<uint8_t>& out, uint8_t id, const uint8_t* counts, const uint8_t* symbols, unsigned symbol_count) {
    out.push_back(id);
    out.insert(out.end(), counts, counts + 16);
    out.insert(out.end(), symbols, symbols + symbol_count);
}
} // namespace

ScreenJpeg::ScreenJpeg(unsigned width, unsigned height, int quality)
    : picture_w(std::max(width, 8u)), picture_h(std::max(height, 8u)) {
    const auto place = mirror_frame::place(picture_w, picture_h);
    scale = place.scale; place_x = place.x; place_y = place.y;
    subsampled = place.scale % 2 == 0;
    size = subsampled ? 16 : 8;
    mcu_columns = (picture_w + size - 1) / size;
    mcu_rows = (picture_h + size - 1) / size;
    screen_column.assign(picture_w, -1);
    screen_row.assign(picture_h, -1);
    for (unsigned x = place.x; x < std::min(picture_w, place.x + screen_width * place.scale); ++x) screen_column[x] = int((x - place.x) / place.scale);
    for (unsigned y = place.y; y < std::min(picture_h, place.y + screen_height * place.scale); ++y) screen_row[y] = int((y - place.y) / place.scale);

    // Tables at the quality, as IJG scales them (baseline: 1-255).
    quality = std::clamp(quality, 1, 100);
    const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    static constexpr float aan[8] = {1.0f, 1.387039845f, 1.306562965f, 1.175875602f, 1.0f, 0.785694958f, 0.541196100f, 0.275899379f};
    uint8_t luma[64], chroma[64];
    for (int i = 0; i < 64; ++i) {
        luma[i] = uint8_t(std::clamp((luma_table[i] * scale + 50) / 100, 1, 255));
        chroma[i] = uint8_t(std::clamp((chroma_table[i] * scale + 50) / 100, 1, 255));
        float dct_scale = aan[i / 8] * aan[i % 8] * 8.0f;
        luma_divisors[i] = 1.0f / (luma[i] * dct_scale);
        chroma_divisors[i] = 1.0f / (chroma[i] * dct_scale);
    }

    // The headers, the same for every picture: JFIF, tables, frame, a restart every MCU, the scan.
    std::vector<uint8_t>& h = header;
    h = {0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
    h.insert(h.end(), {0xff, 0xdb});
    put16(h, 2 + 2 * 65);
    h.push_back(0);
    for (int k = 0; k < 64; ++k) h.push_back(luma[zigzag[k]]);
    h.push_back(1);
    for (int k = 0; k < 64; ++k) h.push_back(chroma[zigzag[k]]);
    h.insert(h.end(), {0xff, 0xc0});
    put16(h, 17);
    h.push_back(8);
    put16(h, picture_h);
    put16(h, picture_w);
    h.insert(h.end(), {3, 1, uint8_t(subsampled ? 0x22 : 0x11), 0, 2, 0x11, 1, 3, 0x11, 1});
    h.insert(h.end(), {0xff, 0xc4});
    put16(h, 2 + 4 * 17 + 12 + 12 + 162 + 162);
    huffman_table(h, 0x00, dc_luma_counts, dc_symbols, 12);
    huffman_table(h, 0x10, ac_luma_counts, ac_luma_symbols, 162);
    huffman_table(h, 0x01, dc_chroma_counts, dc_symbols, 12);
    huffman_table(h, 0x11, ac_chroma_counts, ac_chroma_symbols, 162);
    h.insert(h.end(), {0xff, 0xdd, 0, 4, 0, 1});
    h.insert(h.end(), {0xff, 0xda, 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0});

    // The MCUs and the screen pixels under each (an edge MCU repeats the picture's last row and column).
    for (unsigned oy = 0; oy < picture_h; oy += size)
        for (unsigned ox = 0; ox < picture_w; ox += size) {
            Mcu m;
            m.ox = ox; m.oy = oy;
            int x0 = -1, x1 = -1, y0 = -1, y1 = -1;
            for (unsigned x = ox; x < ox + size; ++x)
                if (int c = screen_column[std::min(x, picture_w - 1)]; c >= 0) { if (x0 < 0) x0 = c; x1 = c + 1; }
            for (unsigned y = oy; y < oy + size; ++y)
                if (int r = screen_row[std::min(y, picture_h - 1)]; r >= 0) { if (y0 < 0) y0 = r; y1 = r + 1; }
            if (x0 >= 0 && y0 >= 0) { m.x0 = unsigned(x0); m.x1 = unsigned(x1); m.y0 = unsigned(y0); m.y1 = unsigned(y1); }
            blocks.push_back(m);
        }
    segments.resize(blocks.size());
    changed.assign(blocks.size(), 1);
    last.assign(size_t(screen_width) * screen_height, 0);
}

// Row by row against the last picture (one memcmp a row: most rows are the same), then, in a row that changed,
// four pixels at a time: the MCUs those pixels fall in are marked. Rows that changed are copied into `last`.
void ScreenJpeg::mark_changes(const uint32_t* screen) {
    std::fill(changed.begin(), changed.end(), 0);
    const size_t row_bytes = screen_width * sizeof(uint32_t);
    for (unsigned y = 0; y < screen_height; ++y) {
        const uint32_t *now = screen + size_t(y) * screen_width;
        uint32_t* was = last.data() + size_t(y) * screen_width;
        if (std::memcmp(now, was, row_bytes) == 0) continue;
        const unsigned top = (place_y + y * scale) / size, bottom = std::min(mcu_rows - 1, (place_y + y * scale + scale - 1) / size);
        for (unsigned x = 0; x < screen_width; x += 4) {
            if (std::memcmp(now + x, was + x, 4 * sizeof(uint32_t)) == 0) continue;
            const unsigned left = (place_x + x * scale) / size, right = std::min(mcu_columns - 1, (place_x + (x + 4) * scale - 1) / size);
            for (unsigned r = top; r <= bottom; ++r)
                for (unsigned c = left; c <= right; ++c) changed[size_t(r) * mcu_columns + c] = 1;
        }
        std::memcpy(was, now, row_bytes);
    }
}

void ScreenJpeg::encode(const Mcu& m, const uint32_t* screen, std::vector<uint8_t>& out) const {
    // Y, Cb and Cr of the screen pixels under the MCU, each converted once (JFIF's full-range BT.601), level-shifted.
    constexpr unsigned span = 17;
    float fy[span * span], fb[span * span], fr[span * span];
    for (unsigned y = m.y0; y < m.y1; ++y)
        for (unsigned x = m.x0; x < m.x1; ++x) {
            uint32_t c = screen[size_t(y) * screen_width + x];
            float r = float(c >> 16 & 255), g = float(c >> 8 & 255), b = float(c & 255);
            unsigned i = (y - m.y0) * span + (x - m.x0);
            fy[i] = 0.299f * r + 0.587f * g + 0.114f * b - 128.0f;
            fb[i] = -0.168736f * r - 0.331264f * g + 0.5f * b;
            fr[i] = 0.5f * r - 0.418688f * g - 0.081312f * b;
        }
    // The MCU's picture pixels: a screen pixel's colour, or black around the screen.
    float ys[256], bs[256], rs[256];
    for (unsigned ly = 0; ly < size; ++ly) {
        int row = screen_row[std::min(m.oy + ly, picture_h - 1)];
        for (unsigned lx = 0; lx < size; ++lx) {
            int column = screen_column[std::min(m.ox + lx, picture_w - 1)];
            unsigned at = ly * size + lx;
            if (row < 0 || column < 0) { ys[at] = -128.0f; bs[at] = rs[at] = 0.0f; continue; }
            unsigned i = (unsigned(row) - m.y0) * span + (unsigned(column) - m.x0);
            ys[at] = fy[i]; bs[at] = fb[i]; rs[at] = fr[i];
        }
    }
    uint8_t coded[mcu_bytes_max];
    Bits bits {coded};
    int dc_y = 0, dc_b = 0, dc_r = 0; // a restart before every MCU: each starts its DC prediction at 0
    float block[64];
    if (subsampled) {
        for (unsigned by = 0; by < 2; ++by)
            for (unsigned bx = 0; bx < 2; ++bx) {
                for (unsigned y = 0; y < 8; ++y) std::memcpy(block + y * 8, ys + (by * 8 + y) * 16 + bx * 8, 8 * sizeof(float));
                code_block(bits, block, luma_divisors, dc_y, dc_luma, ac_luma);
            }
        for (float* plane : {bs, rs}) {
            for (unsigned y = 0; y < 8; ++y)
                for (unsigned x = 0; x < 8; ++x) {
                    const float* p = plane + (y * 2) * 16 + x * 2;
                    block[y * 8 + x] = (p[0] + p[1] + p[16] + p[17]) * 0.25f;
                }
            code_block(bits, block, chroma_divisors, plane == bs ? dc_b : dc_r, dc_chroma, ac_chroma);
        }
    } else {
        std::memcpy(block, ys, sizeof block);
        code_block(bits, block, luma_divisors, dc_y, dc_luma, ac_luma);
        std::memcpy(block, bs, sizeof block);
        code_block(bits, block, chroma_divisors, dc_b, dc_chroma, ac_chroma);
        std::memcpy(block, rs, sizeof block);
        code_block(bits, block, chroma_divisors, dc_r, dc_chroma, ac_chroma);
    }
    bits.finish();
    out.assign(coded, bits.at);
}

const std::vector<uint8_t>& ScreenJpeg::make(const uint32_t* screen) {
    made = 0;
    if (have_last) mark_changes(screen);
    else {
        std::fill(changed.begin(), changed.end(), 1);
        std::memcpy(last.data(), screen, last.size() * sizeof(uint32_t));
        have_last = true;
    }
    size_t total = header.size() + 2;
    for (size_t n = 0; n < blocks.size(); ++n) {
        if (changed[n]) {
            encode(blocks[n], screen, segments[n]);
            ++made;
        }
        total += segments[n].size() + 2;
    }
    file.resize(total - 2); // no restart marker after the last MCU
    uint8_t* at = file.data();
    std::memcpy(at, header.data(), header.size());
    at += header.size();
    for (size_t n = 0; n < segments.size(); ++n) {
        std::memcpy(at, segments[n].data(), segments[n].size());
        at += segments[n].size();
        if (n + 1 < segments.size()) { *at++ = 0xff; *at++ = uint8_t(0xd0 + (n & 7)); }
    }
    *at++ = 0xff;
    *at++ = 0xd9;
    return file;
}

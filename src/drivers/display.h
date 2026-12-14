// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "drivers/display_canvas.h"
#include <juce_graphics/juce_graphics.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>
#include <xf86drmMode.h>

// The 320 x 240 SPI panel. The panel has no vsync the kernel can report (its
// mode has no refresh rate and no tearing-effect line is wired), so the only
// timing it gives is how long a push over SPI takes. A worker thread does the
// push: present() hands it a frame and returns, and waits first only while
// the previous frame is still going out. The screen thread therefore draws
// one frame while the panel receives the last, at whatever rate the panel
// takes. Only what changed is sent, in the rectangles of
// display_damage::plan(). The panel refreshes a screen column at a time; on
// its own driver (src/drivers/panel_driver.h, kernel/panel) the buffer is
// portrait, the screen turned, so every write runs along the refresh and a
// moving line is never seen broken. On the stock driver (firmware 1.4, where
// that module cannot load) the panel is put back in portrait through the
// driver's debugfs node and each push turned to match (display_turn.h), with
// the same result. Only where neither is there does a moving line go a column
// at a time instead.
class Display {
public:
    static constexpr int width = 320, height = 240;
    struct Stats {
        uint64_t presented = 0; // Frames handed to present(), changed or not
        uint64_t pushed = 0;    // Frames that changed and went to the panel
        uint64_t pixels = 0;    // Pixels sent, 2 bytes each over SPI
        uint64_t clips = 0;     // Rectangles sent, each its own flush
        uint32_t last_push_us = 0, max_push_us = 0, full_push_us = 0; // full: the latest whole-screen push
    };
    Display();
    ~Display();
    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;
    // The image present() takes: the panel's 320 x 240, the screen alone (drivers/display_canvas.h).
    DisplayCanvas canvas() const { return {}; }
    // Screen thread: queues `image` (ARGB, 320 x 240) for the panel. Blocks
    // only until the previous frame has gone out. Returns false, without
    // waiting, when `image` matches the last frame queued. Throws when a
    // push failed.
    bool present(const juce::Image& image);
    Stats stats() const;
private:
    int fd = -1;
    uint32_t handle = 0, framebuffer = 0, pitch = 0;
    uint64_t bytes = 0;
    uint32_t active_crtc = 0, connector_id = 0;
    drmModeCrtc* previous = nullptr;
    bool changed = false;
    bool native = false;   // the panel on its own driver (src/drivers/panel_driver.h), to give back
    bool portrait = false; // its 240 x 320 mode: the buffer is the screen turned (push())
    bool turned = false;   // the stock driver with the panel in portrait (display_turn.h): the buffer holds parts
    int command = -1;      // that driver's debugfs command node
    int address_mode = -1; // MADCTL last sent through it, -1 when not known
    void* pixels = nullptr;

    // Worker hand-off: `pending` is the next frame, `shown` what the panel holds.
    std::vector<uint32_t> pending, shown, latest; // latest: the last frame queued, screen thread only
    std::mutex lock;
    std::condition_variable wake;
    bool queued = false, busy = false, stopping = false, first = true;
    bool first_present = true; // Screen thread only
    std::exception_ptr failure;
    std::thread worker;
    std::atomic<uint64_t> presented {0}, pushed {0}, sent_pixels {0}, sent_clips {0};
    std::atomic<uint32_t> last_push_us {0}, max_push_us {0}, full_push_us {0};

    void run();
    void push(); // Worker: sends what differs between `pending` and `shown` (display_damage::plan).
    bool turn(); // Opens the stock driver's command node when the panel is on st7796s at rotation 270.
    bool send_mode(int mode); // Worker: MADCTL through the command node, unless it is that already.
    void release();
};

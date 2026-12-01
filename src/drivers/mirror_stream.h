// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "drivers/screen_mirror.h"
#include <cstddef>
#include <cstdint>
#include <memory>

// Screen Mirror over the USB-C network, for a kernel that will not take the
// webcam's module (firmware 1.4: LoadPin takes modules only from the root
// file system, and the kernel has no webcam function of its own). The screen
// as an MJPEG stream over HTTP, for a browser, OBS (Media Source or Browser
// Source) or VLC on the computer joined by USB-C (192.168.155.1, or the
// app's .local name), at `port`:
//
//   /             a page showing the stream to fill the window, pixels square and sharp, with the steps for
//                 OBS and the stream's address to copy (until the mouse rests)
//   /stream.mjpg  the stream: multipart/x-mixed-replace, one JPEG a part
//   /screen.jpg   one picture
//
// Pictures are made by the CPU (drivers/screen_jpeg.h) at the size and at
// most the rate the app asks for, only while someone watches and only when
// the screen changed. A slow viewer gets the newest picture once it has taken
// the last one, never a queue; a change of size goes on in the same stream.
// Its own thread does it all, at nice 10: the audio threads (real-time) never
// wait for it, and the screen thread comes first. A Host other than an IP
// address, localhost or a .local name is refused (DNS rebinding).
class MirrorStream {
public:
    static constexpr uint16_t default_port = 8090;
    static constexpr unsigned viewers_max = 4; // streams at once; a fifth is refused (503)

    // `port` 0: any free one (tests); status().port says which.
    explicit MirrorStream(const ScreenMirrorMode& initial, uint16_t port = default_port);
    ~MirrorStream();
    MirrorStream(const MirrorStream&) = delete;
    MirrorStream& operator=(const MirrorStream&) = delete;

    // Any thread: what the app wants (off closes every stream and the port).
    void set_mode(const ScreenMirrorMode& mode);
    // Screen thread: the picture the panel now shows, 320 x 240 words
    // 0xAARRGGBB, `stride` bytes from one row to the next. Taken only while
    // someone watches; wants_frame() asks for one when a viewer came.
    bool wants_frame() const;
    void offer(const void* pixels, size_t stride);
    ScreenMirrorStatus status() const;

private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};

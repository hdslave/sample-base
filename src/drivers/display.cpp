// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/display.h"
#include "drivers/display_damage.h"
#include "drivers/display_turn.h"
#include "drivers/panel_driver.h"
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_mode.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

static void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(std::string(what) + ": " + strerror(errno));
}

Display::Display() {
    try {
        std::unique_ptr<drmModeRes, decltype(&drmModeFreeResources)> resources(nullptr, drmModeFreeResources);
        std::unique_ptr<drmModeConnector, decltype(&drmModeFreeConnector)> connector(nullptr, drmModeFreeConnector);
        drmModeModeInfo mode {};
        // The panel's own driver when it takes (src/drivers/panel_driver.h): its portrait mode, its card just made.
        native = panel_driver::take_over();
        auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(native ? 2 : 0);
        while (true) {
            for (unsigned index = 0; index < 16 && fd < 0; ++index) {
                std::string path = "/dev/dri/card" + std::to_string(index);
                int candidate = open(path.c_str(), O_RDWR | O_CLOEXEC);
                if (candidate < 0) continue;
                resources.reset(drmModeGetResources(candidate));
                if (resources) for (int n = 0; n < resources->count_connectors && !connector; ++n) {
                    std::unique_ptr<drmModeConnector, decltype(&drmModeFreeConnector)> current(drmModeGetConnector(candidate, resources->connectors[n]), drmModeFreeConnector);
                    if (!current || current->connection != DRM_MODE_CONNECTED) continue;
                    for (int m = 0; m < current->count_modes; ++m) {
                        const auto& found = current->modes[m];
                        if ((found.hdisplay == 320 && found.vdisplay == 240) || (found.hdisplay == 240 && found.vdisplay == 320)) {
                            mode = found; connector = std::move(current); break;
                        }
                    }
                }
                if (connector) fd = candidate;
                else close(candidate);
            }
            if (fd >= 0 || std::chrono::steady_clock::now() >= give_up) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        check(fd >= 0 && bool(resources) && bool(connector), "Find MPC 320 x 240 panel");
        portrait = mode.hdisplay == 240;
        check(drmSetMaster(fd) == 0, "Acquire display (stop stock app first)");
        turned = !portrait && turn();
        uint32_t crtc = 0;
        for (int i = 0; i < connector->count_encoders && !crtc; ++i) {
            auto* encoder = drmModeGetEncoder(fd, connector->encoders[i]);
            if (!encoder) continue;
            for (int n = 0; n < resources->count_crtcs; ++n)
                if (encoder->possible_crtcs & (1u << n)) { crtc = resources->crtcs[n]; break; }
            drmModeFreeEncoder(encoder);
        }
        check(crtc != 0, "Find display controller");
        active_crtc = crtc; connector_id = connector->connector_id;
        previous = drmModeGetCrtc(fd, crtc);
        drm_mode_create_dumb create {};
        // RGB565, the panel's own format (display_turn::rgb565): the driver sends it as it is.
        create.width = mode.hdisplay; create.height = mode.vdisplay; create.bpp = 16;
        check(drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) == 0, "Allocate screen buffer");
        handle = create.handle; pitch = create.pitch; bytes = create.size;
        check(drmModeAddFB(fd, mode.hdisplay, mode.vdisplay, 16, 16, pitch, handle, &framebuffer) == 0, "Register screen buffer");
        drm_mode_map_dumb map {}; map.handle = handle;
        check(drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map) == 0, "Map screen buffer");
        pixels = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map.offset);
        check(pixels != MAP_FAILED, "Map screen memory");
        memset(pixels, 0, bytes);
        check(drmModeSetCrtc(fd, crtc, framebuffer, 0, 0, &connector->connector_id, 1, &mode) == 0, "Activate screen");
        changed = true;
        pending.assign(size_t(width) * height, 0);
        shown.assign(size_t(width) * height, 0);
        latest.assign(size_t(width) * height, 0);
        worker = std::thread([this] { run(); });
    } catch (...) { release(); throw; }
}

bool Display::present(const juce::Image& image) {
    juce::Image::BitmapData bitmap(image, juce::Image::BitmapData::readOnly);
    if (bitmap.width != width || bitmap.height != height || bitmap.pixelStride != 4)
        throw std::runtime_error("Invalid JUCE screen image");
    presented.fetch_add(1, std::memory_order_relaxed);
    bool same = !first_present;
    for (int row = 0; row < height; ++row) {
        auto* line = bitmap.getLinePointer(row);
        auto* kept = latest.data() + row * width;
        if (memcmp(kept, line, width * 4) != 0) { memcpy(kept, line, width * 4); same = false; }
    }
    first_present = false;
    std::unique_lock<std::mutex> guard(lock);
    if (failure) std::rethrow_exception(failure);
    if (same) return false;
    wake.wait(guard, [&] { return (!queued && !busy) || failure; });
    if (failure) std::rethrow_exception(failure);
    pending = latest;
    queued = true;
    wake.notify_all();
    return true;
}

Display::Stats Display::stats() const {
    Stats s;
    s.presented = presented.load(std::memory_order_relaxed); s.pushed = pushed.load(std::memory_order_relaxed);
    s.pixels = sent_pixels.load(std::memory_order_relaxed); s.clips = sent_clips.load(std::memory_order_relaxed);
    s.last_push_us = last_push_us.load(std::memory_order_relaxed); s.max_push_us = max_push_us.load(std::memory_order_relaxed);
    s.full_push_us = full_push_us.load(std::memory_order_relaxed);
    return s;
}

void Display::run() {
    std::unique_lock<std::mutex> guard(lock);
    while (true) {
        wake.wait(guard, [&] { return queued || stopping; });
        if (stopping) return;
        queued = false; busy = true;
        guard.unlock();
        std::exception_ptr error;
        try { push(); } catch (...) { error = std::current_exception(); }
        guard.lock();
        busy = false;
        if (error) failure = error;
        wake.notify_all();
        if (error) return;
    }
}

void Display::push() {
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    std::vector<display_damage::Rect> rects;
    if (first) rects.push_back({0, 0, width - 1, height - 1});
    else rects = display_damage::plan(pending.data(), shown.data(), width, height, !portrait && !turned); // portrait writes run along the refresh already
    if (rects.empty()) return;
    uint64_t count = 0, clips = 0;
    // Turned (the stock driver, the panel in portrait): each part with its MADCTL, staged and pushed before the next.
    if (turned)
        for (const auto& part : display_turn::parts(rects, address_mode)) {
            if (!send_mode(part.mode)) {
                // The node failed: landscape writes from here on, the whole screen first.
                turned = false;
                send_mode(display_turn::landscape);
                rects.assign(1, {0, 0, width - 1, height - 1});
                count = clips = 0;
                break;
            }
            auto at = display_turn::stage(part, pending.data(), static_cast<uint16_t*>(pixels), pitch / 2);
            drmModeClip clip {uint16_t(at.x1), uint16_t(at.y1), uint16_t(at.x2), uint16_t(at.y2)};
            check(drmModeDirtyFB(fd, framebuffer, &clip, 1) == 0, "Flush screen");
            count += uint64_t(part.x1 - part.x0 + 1) * uint64_t(part.y1 - part.y0 + 1);
            ++clips;
        }
    for (const auto& rect : rects) {
        size_t span = size_t(rect.width()) * 4;
        for (int y = rect.y0; y <= rect.y1; ++y)
            memcpy(shown.data() + y * width + rect.x0, pending.data() + y * width + rect.x0, span);
        if (turned) continue;
        // Portrait (the panel's own driver): the screen's column x is the buffer's row x, its row y the column y.
        if (portrait)
            for (int x = rect.x0; x <= rect.x1; ++x) {
                auto* row = reinterpret_cast<uint16_t*>(static_cast<char*>(pixels) + size_t(x) * pitch);
                for (int y = rect.y0; y <= rect.y1; ++y) row[y] = display_turn::rgb565(pending[size_t(y) * width + x]);
            }
        else
            for (int y = rect.y0; y <= rect.y1; ++y) {
                auto* row = reinterpret_cast<uint16_t*>(static_cast<char*>(pixels) + size_t(y) * pitch);
                for (int x = rect.x0; x <= rect.x1; ++x) row[x] = display_turn::rgb565(pending[size_t(y) * width + x]);
            }
        drmModeClip clip = portrait ? drmModeClip {uint16_t(rect.y0), uint16_t(rect.x0), uint16_t(rect.y1 + 1), uint16_t(rect.x1 + 1)}
                                    : drmModeClip {uint16_t(rect.x0), uint16_t(rect.y0), uint16_t(rect.x1 + 1), uint16_t(rect.y1 + 1)};
        check(drmModeDirtyFB(fd, framebuffer, &clip, 1) == 0, "Flush screen");
        count += uint64_t(rect.area());
        ++clips;
    }
    first = false;
    auto us = uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
    pushed.fetch_add(1, std::memory_order_relaxed); sent_pixels.fetch_add(count, std::memory_order_relaxed);
    sent_clips.fetch_add(clips, std::memory_order_relaxed);
    last_push_us.store(us, std::memory_order_relaxed);
    if (us > max_push_us.load(std::memory_order_relaxed)) max_push_us.store(us, std::memory_order_relaxed);
    if (count == uint64_t(width) * height) full_push_us.store(us, std::memory_order_relaxed);
}

// The stock driver's debugfs command node for this card, when the panel is
// the one display_turn.h is for: st7796s turned to landscape by rotation 270.
bool Display::turn() {
    struct stat card {};
    if (fstat(fd, &card) != 0) return false;
    const std::string node = "/sys/kernel/debug/dri/" + std::to_string(minor(card.st_rdev)) + "/";
    auto text = [](const std::string& path, size_t most) {
        std::string out(most, '\0');
        int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        ssize_t n = file < 0 ? -1 : read(file, out.data(), most);
        if (file >= 0) close(file);
        out.resize(n > 0 ? size_t(n) : 0);
        return out;
    };
    // "st7796s dev=spi3.0 unique=spi3.0"
    const std::string name = text(node + "name", 128);
    const size_t at = name.find(" dev=");
    if (name.rfind("st7796s ", 0) != 0 || at == std::string::npos) return false;
    const std::string device = name.substr(at + 5, name.find_first_of(" \n", at + 5) - (at + 5));
    if (device.empty() || device.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos) return false;
    if (text("/sys/bus/spi/devices/" + device + "/of_node/rotation", 8) != std::string("\0\0\x01\x0e", 4)) return false;
    command = open((node + "command").c_str(), O_WRONLY | O_CLOEXEC);
    return command >= 0;
}

bool Display::send_mode(int mode) {
    if (mode == address_mode) return true;
    char line[8];
    int length = snprintf(line, sizeof(line), "36 %02x", mode);
    address_mode = write(command, line, size_t(length)) == length ? mode : -1;
    return address_mode == mode;
}

void Display::release() {
    if (worker.joinable()) {
        { std::lock_guard<std::mutex> guard(lock); stopping = true; }
        wake.notify_all();
        worker.join();
    }
    // The stock driver's own MADCTL back before anything it pushes from here on.
    if (command >= 0) { if (turned) send_mode(display_turn::landscape); close(command); }
    command = -1; turned = false; address_mode = -1;
    if (fd >= 0 && changed) {
        if (previous && previous->mode_valid)
            drmModeSetCrtc(fd, previous->crtc_id, previous->buffer_id, previous->x, previous->y, &connector_id, 1, &previous->mode);
        else drmModeSetCrtc(fd, active_crtc, 0, 0, 0, nullptr, 0, nullptr);
    }
    if (previous) drmModeFreeCrtc(previous);
    previous = nullptr; changed = false;
    if (pixels && pixels != MAP_FAILED) munmap(pixels, bytes);
    if (framebuffer) drmModeRmFB(fd, framebuffer);
    if (handle) { drm_mode_destroy_dumb destroy {}; destroy.handle = handle; drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy); }
    if (fd >= 0) { drmDropMaster(fd); close(fd); }
    pixels = nullptr; framebuffer = handle = 0; fd = -1;
    if (native) panel_driver::give_back();
    native = false;
}
Display::~Display() { release(); }

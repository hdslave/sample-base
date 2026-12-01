// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
// Screen Mirror over the network: the page, one picture, the stream (a new
// part when the screen changes), viewers counted, a fifth stream refused, a
// foreign Host refused, and off closing the streams and the port.
#include "drivers/mirror_frame.h"
#include "drivers/mirror_stream.h"
#include "drivers/screen_jpeg.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

static uint16_t port = 0;

static int connect_to() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    timeval wait {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0) { close(fd); return -1; }
    return fd;
}

static void send_text(int fd, const std::string& text) { assert(send(fd, text.data(), text.size(), 0) == ssize_t(text.size())); }

// Reads until `until` has come (or the server closed): what came.
static std::string read_until(int fd, const std::string& until, size_t at_least = 0) {
    std::string got;
    char buffer[65536];
    while (got.find(until) == std::string::npos || got.size() < at_least) {
        ssize_t n = recv(fd, buffer, sizeof buffer, 0);
        if (n <= 0) break;
        got.append(buffer, size_t(n));
    }
    return got;
}

static std::string ask(const std::string& request) {
    int fd = connect_to();
    assert(fd >= 0);
    send_text(fd, request);
    std::string all = read_until(fd, "\x01never");
    close(fd);
    return all;
}

static std::string get(const std::string& path, const std::string& host = "127.0.0.1:8090") {
    return ask("GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nUser-Agent: test\r\n\r\n");
}

int main() {
    using mirror_frame::screen_height;
    using mirror_frame::screen_width;
    MirrorStream stream({true, 320, 240, 60}, 0);
    for (int n = 0; n < 200 && !stream.status().port; ++n) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto status = stream.status();
    port = status.port;
    assert(port && status.network && status.state == MirrorState::Waiting && status.viewers == 0);

    // The screen thread: offers a picture when one is wanted, and a changed one when the test says.
    std::vector<uint32_t> screen(size_t(screen_width) * screen_height, 0xff102030u);
    std::atomic<bool> running {true}, change {false};
    std::thread screen_thread([&] {
        while (running.load()) {
            bool changed = change.exchange(false);
            if (changed) for (auto& p : screen) p ^= 0x00ffffffu;
            if (changed || stream.wants_frame()) stream.offer(screen.data(), screen_width * 4);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    std::string page = get("/");
    assert(page.rfind("HTTP/1.1 200 OK\r\n", 0) == 0 && page.find("text/html") != std::string::npos && page.find("stream.mjpg") != std::string::npos);

    // One picture: the screen as it is, a whole JPEG of the length said.
    std::string still = get("/screen.jpg?now", "melodee.local");
    assert(still.rfind("HTTP/1.1 200 OK\r\n", 0) == 0 && still.find("Content-Type: image/jpeg") != std::string::npos);
    size_t body = still.find("\r\n\r\n") + 4;
    size_t length = std::stoul(still.substr(still.find("Content-Length: ") + 16));
    assert(still.size() - body == length && uint8_t(still[body]) == 0xff && uint8_t(still[body + 1]) == 0xd8);
    assert(uint8_t(still.back()) == 0xd9);
    // It is the screen offered, not the black the stream starts with (quality 90, as mirror_stream.cpp makes them).
    ScreenJpeg reference(320, 240, 90);
    const auto& expected = reference.make(screen.data());
    assert(still.compare(body, std::string::npos, reinterpret_cast<const char*>(expected.data()), expected.size()) == 0);

    // The stream: its head, a first part at once, and another once the screen changes.
    int viewer = connect_to();
    send_text(viewer, "GET /stream.mjpg HTTP/1.1\r\nHost: 192.168.155.1:8090\r\n\r\n");
    std::string seen = read_until(viewer, "\xff\xd9\r\n"); // the head and a whole first part
    assert(seen.rfind("HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=screen\r\n", 0) == 0);
    assert(seen.find("\r\n\r\n--screen\r\nContent-Type: image/jpeg\r\nContent-Length: ") != std::string::npos);
    for (int n = 0; n < 200 && stream.status().viewers != 1; ++n) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(stream.status().viewers == 1 && stream.status().state == MirrorState::Streaming);
    change.store(true);
    std::string more = read_until(viewer, "\xff\xd9\r\n");
    assert(more.rfind("--screen\r\nContent-Type: image/jpeg\r\nContent-Length: ", 0) == 0);
    assert(stream.status().frames >= 2);

    // Four streams at most.
    std::vector<int> others;
    for (int n = 0; n < 3; ++n) {
        int fd = connect_to();
        send_text(fd, "GET /stream.mjpg HTTP/1.1\r\nHost: localhost\r\n\r\n");
        read_until(fd, "Content-Length: ");
        others.push_back(fd);
    }
    assert(get("/stream.mjpg").rfind("HTTP/1.1 503", 0) == 0);
    for (int fd : others) close(fd);

    // Refused: a name that is not this computer's link (DNS rebinding), another method, another path.
    assert(get("/", "evil.example").rfind("HTTP/1.1 421", 0) == 0);
    assert(ask("POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\n\r\n").rfind("HTTP/1.1 405", 0) == 0);
    assert(get("/nothing").rfind("HTTP/1.1 404", 0) == 0);

    // Another size goes on in the same stream.
    stream.set_mode({true, 640, 480, 60});
    change.store(true);
    std::string bigger;
    for (int n = 0; n < 20 && bigger.find(std::string("\x01\xe0\x02\x80", 4)) == std::string::npos; ++n) { // 480 x 640 in a frame header
        change.store(true);
        bigger += read_until(viewer, "\xff\xd9\r\n");
    }
    assert(bigger.find(std::string("\x01\xe0\x02\x80", 4)) != std::string::npos);

    // Off: the stream ends and the port closes.
    stream.set_mode({});
    char byte;
    while (recv(viewer, &byte, 1, 0) > 0) {}
    close(viewer);
    for (int n = 0; n < 200 && stream.status().state != MirrorState::Off; ++n) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(stream.status().state == MirrorState::Off && connect_to() < 0);

    running.store(false);
    screen_thread.join();
    std::puts("mirror stream ok");
    return 0;
}

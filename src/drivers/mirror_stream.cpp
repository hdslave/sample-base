// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "drivers/mirror_stream.h"
#include "drivers/mirror_frame.h"
#include "drivers/screen_jpeg.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // macOS (host tests): SO_NOSIGPIPE on each socket instead
#endif

namespace {
using Clock = std::chrono::steady_clock;
using mirror_frame::screen_height;
using mirror_frame::screen_width;

// The screen's flat colours and hard edges, at a cost the A55 keeps up with (drivers/screen_jpeg.h).
constexpr int jpeg_quality = 90;
constexpr size_t request_limit = 8 * 1024;
constexpr auto request_time = std::chrono::seconds(5), still_time = std::chrono::seconds(2);
constexpr unsigned sockets_max = 16; // viewers, pictures and pages being asked for

const char boundary[] = "screen";

const char page[] = R"(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Screen Mirror</title>
<style>
html,body{margin:0;height:100%;background:#000;overflow:hidden}
img{display:block;width:100%;height:100%;object-fit:contain;image-rendering:pixelated}
#obs{position:fixed;left:16px;bottom:16px;max-width:calc(100% - 32px);box-sizing:border-box;padding:14px 16px;border-radius:10px;
background:rgba(23,20,31,.92);color:#ddd;font:14px/1.45 system-ui,-apple-system,sans-serif;transition:opacity .4s}
#obs h1{margin:0 0 6px;font-size:14px;font-weight:600;color:#fff}
#obs ol{margin:0 0 10px;padding-left:20px}
#copy{display:flex;gap:12px;align-items:center;width:100%;padding:8px 10px;border:1px solid #3a3446;border-radius:8px;
background:#221e2c;color:#fff;font:13px ui-monospace,Menlo,monospace;cursor:pointer;text-align:left}
#copy b{margin-left:auto;font:600 13px system-ui,sans-serif;color:#46d9b0}
body.still #obs{opacity:0;pointer-events:none}
</style></head>
<body><img id="screen" alt="">
<div id="obs"><h1>Show it in OBS</h1>
<ol><li>Sources, +, Media Source</li><li>Turn off Local File</li><li>Copy the address below and paste it into Input</li>
<li>For sharp pixels: right-click the source, Scale Filtering, Point</li></ol>
<button id="copy" type="button"><span id="address"></span><b id="said">Copy</b></button></div>
<script>
const screen = document.getElementById('screen'), address = location.origin + '/stream.mjpg';
const said = document.getElementById('said');
document.getElementById('address').textContent = address;
function start() { screen.src = address + '?' + Date.now(); }
screen.onerror = () => setTimeout(start, 1000);
start();
function copied(ok) {
  said.textContent = ok ? 'Copied' : (/Mac/.test(navigator.platform) ? 'Press \u2318C' : 'Press Ctrl+C');
  setTimeout(() => said.textContent = 'Copy', 2000);
}
// A plain http page has no navigator.clipboard (not a secure context): a hidden field and the copy command
// instead, or the address selected for the keyboard when that is refused too.
document.getElementById('copy').onclick = () => {
  if (navigator.clipboard && window.isSecureContext) { navigator.clipboard.writeText(address).then(() => copied(true), () => copied(false)); return; }
  const field = document.createElement('textarea');
  field.value = address; field.readOnly = true; field.style.position = 'fixed'; field.style.opacity = '0';
  document.body.appendChild(field); field.select();
  let ok = false;
  try { ok = document.execCommand('copy'); } catch (e) {}
  field.remove();
  if (!ok) { const range = document.createRange(); range.selectNodeContents(document.getElementById('address')); getSelection().removeAllRanges(); getSelection().addRange(range); }
  copied(ok);
};
// The steps leave the picture once the mouse rests (an OBS Browser Source of this page shows the screen alone).
let quiet;
function woke() { document.body.classList.remove('still'); clearTimeout(quiet); quiet = setTimeout(() => document.body.classList.add('still'), 6000); }
addEventListener('mousemove', woke); addEventListener('keydown', woke);
woke();
</script></body></html>
)";

std::string lower(std::string text) {
    for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// An IP address, localhost or a .local name, with or without a port: what a computer joined by USB-C uses.
bool host_allowed(std::string host) {
    host = lower(host);
    if (host.empty()) return true; // HTTP/1.0 without one: no browser sends that
    if (host.front() == '[') return host.find(']') != std::string::npos; // an IPv6 literal
    if (auto colon = host.rfind(':'); colon != std::string::npos) host.resize(colon);
    if (host == "localhost") return true;
    if (host.size() > 6 && host.compare(host.size() - 6, 6, ".local") == 0) return true;
    in_addr address {};
    return inet_pton(AF_INET, host.c_str(), &address) == 1;
}

std::string reply(int status, const char* words, const std::string& type, const std::string& body, bool head) {
    std::string out = "HTTP/1.1 " + std::to_string(status) + ' ' + words + "\r\nContent-Type: " + type +
                      "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    return head ? out : out + body;
}
std::string refuse(int status, const char* words, bool head = false) { return reply(status, words, "text/plain; charset=utf-8", std::string(words) + '\n', head); }

void set_nonblocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }
} // namespace

struct MirrorStream::Worker {
    // Shared with the other threads.
    mutable std::mutex lock;
    ScreenMirrorMode wanted;
    std::vector<uint32_t> offered = std::vector<uint32_t>(size_t(screen_width) * screen_height, 0xff000000u);
    uint64_t offered_serial = 0;
    std::atomic<bool> taking {false}, need_frame {false}, running {true};
    int wake_read = -1, wake_write = -1;
    mutable std::mutex status_lock;
    ScreenMirrorStatus shown;
    const uint16_t wanted_port;

    // The thread's own.
    enum class Kind { Reading, Page, Stream, Still };
    struct Client {
        int fd = -1;
        Kind kind = Kind::Reading;
        std::string request;
        std::string out;          // bytes still to send (a reply, a stream's head, a picture)
        size_t sent = 0;
        uint64_t number = 0;      // the picture last given to it (a still: the one it waits to be passed)
        bool close_after = false; // the reply is all: close once sent
        Clock::time_point since;
    };
    ScreenMirrorMode applied;
    int listener = -1;
    uint16_t bound = 0;
    std::unique_ptr<ScreenJpeg> jpeg;
    std::vector<uint32_t> picture;
    uint64_t made_serial = ~0ull, picture_number = 0;
    std::string jpeg_bytes, part;  // the newest picture: as a file, and as a stream's part
    Clock::time_point last_made;
    std::vector<Client> clients;
    std::thread thread;

    Worker(const ScreenMirrorMode& initial, uint16_t port) : wanted(initial), wanted_port(port) {
        int pipe_ends[2];
        if (pipe(pipe_ends) == 0) {
            wake_read = pipe_ends[0]; wake_write = pipe_ends[1];
            for (int fd : pipe_ends) { set_nonblocking(fd); fcntl(fd, F_SETFD, FD_CLOEXEC); }
        }
        shown.network = true;
        thread = std::thread([this] { run(); });
    }
    ~Worker() {
        running.store(false);
        wake();
        thread.join();
        if (wake_read >= 0) close(wake_read);
        if (wake_write >= 0) close(wake_write);
    }

    void wake() {
        char byte = 1;
        if (wake_write >= 0 && write(wake_write, &byte, 1) < 0) {} // full: a wake is waiting already
    }

    // ---- State ----

    void set_state(MirrorState state, const std::string& error = {}) {
        std::lock_guard<std::mutex> guard(status_lock);
        if (state == MirrorState::Failed && error != shown.error) std::cout << "Screen mirror: " << error << std::endl;
        shown.state = state; shown.error = error;
        shown.format = {applied.width, applied.height, true, applied.fps};
        shown.port = bound;
    }
    void count_viewers() {
        unsigned viewers = unsigned(std::count_if(clients.begin(), clients.end(), [](const Client& c) { return c.kind == Kind::Stream; }));
        std::lock_guard<std::mutex> guard(status_lock);
        shown.viewers = viewers;
        if (shown.state == MirrorState::Waiting || shown.state == MirrorState::Streaming)
            shown.state = viewers ? MirrorState::Streaming : MirrorState::Waiting;
    }

    // ---- The port ----

    void apply(const ScreenMirrorMode& mode) {
        bool was_on = applied.on;
        applied = mode;
        if (!mode.on) { close_all(); set_state(MirrorState::Off); return; }
        // Another size or rate: the streams go on with the new pictures.
        jpeg = std::make_unique<ScreenJpeg>(mode.width, mode.height, jpeg_quality);
        { // the next picture comes from a fresh offer (the one held may be from before, or the black it starts with)
            std::lock_guard<std::mutex> guard(lock);
            made_serial = offered_serial;
        }
        if (!was_on || listener < 0) listen_on();
        else { set_state(MirrorState::Waiting); count_viewers(); }
        if (std::any_of(clients.begin(), clients.end(), [](const Client& c) { return c.kind == Kind::Stream || c.kind == Kind::Still; }))
            need_frame.store(true);
    }

    void listen_on() {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC);
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in address {};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(wanted_port);
        if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0 || ::listen(fd, 8) < 0) {
            std::string error = "port " + std::to_string(wanted_port) + ": " + std::strerror(errno);
            if (fd >= 0) close(fd);
            set_state(MirrorState::Failed, error);
            return;
        }
        set_nonblocking(fd);
        socklen_t length = sizeof address;
        getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length);
        listener = fd;
        bound = ntohs(address.sin_port);
        set_state(MirrorState::Waiting);
    }

    void close_all() {
        for (auto& c : clients) close(c.fd);
        clients.clear();
        if (listener >= 0) close(listener);
        listener = -1; bound = 0;
        jpeg.reset();
        jpeg_bytes.clear(); part.clear();
        taking.store(false); need_frame.store(false);
        count_viewers();
    }

    void accept_all() {
        while (listener >= 0 && clients.size() < sockets_max) {
            int fd = accept(listener, nullptr, nullptr);
            if (fd < 0) return;
            set_nonblocking(fd);
            fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
            int yes = 1;
            setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
            Client c;
            c.fd = fd; c.since = Clock::now();
            clients.push_back(std::move(c));
        }
    }

    // ---- Requests ----

    // The request's head is in: what it asks for.
    void answer(Client& c) {
        const std::string& r = c.request;
        size_t line_end = r.find("\r\n");
        std::string line = r.substr(0, line_end);
        size_t first = line.find(' '), second = line.find(' ', first + 1);
        if (first == std::string::npos || second == std::string::npos) return finish(c, refuse(400, "Bad Request"));
        std::string method = line.substr(0, first), path = line.substr(first + 1, second - first - 1);
        if (auto query = path.find('?'); query != std::string::npos) path.resize(query);
        std::string host;
        std::string headers = lower(r.substr(line_end));
        if (auto at = headers.find("\r\nhost:"); at != std::string::npos) {
            size_t start = at + 7, end = headers.find("\r\n", start);
            host = r.substr(line_end + start, end - start);
            host.erase(0, host.find_first_not_of(" \t"));
            host.erase(host.find_last_not_of(" \t") + 1);
        }
        const bool head = method == "HEAD";
        if (!host_allowed(host)) return finish(c, refuse(421, "Misdirected Request", head));
        if (method != "GET" && !head) return finish(c, refuse(405, "Method Not Allowed"));
        if (path == "/" || path == "/index.html") {
            c.kind = Kind::Page;
            return finish(c, reply(200, "OK", "text/html; charset=utf-8", page, head));
        }
        if (path == "/stream.mjpg") {
            unsigned streams = unsigned(std::count_if(clients.begin(), clients.end(), [](const Client& o) { return o.kind == Kind::Stream; }));
            if (streams >= viewers_max) return finish(c, refuse(503, "Service Unavailable", head));
            std::string top = std::string("HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=") + boundary +
                              "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
            if (head) return finish(c, top);
            c.kind = Kind::Stream;
            c.out = top; c.sent = 0;
            if (!part.empty()) { c.out += part; c.number = picture_number; } // others watch: the screen as they see it
            else need_frame.store(true);
            return;
        }
        if (path == "/screen.jpg") {
            if (head) return finish(c, reply(200, "OK", "image/jpeg", std::string(), true));
            c.kind = Kind::Still;
            c.number = picture_number; // the next picture made answers it: the screen as it is now
            c.since = Clock::now();
            need_frame.store(true);
            return;
        }
        finish(c, refuse(404, "Not Found", head));
    }

    void finish(Client& c, const std::string& out) {
        c.out = out; c.sent = 0; c.close_after = true;
        if (c.kind == Kind::Reading) c.kind = Kind::Page;
    }

    // Reads what came; false once the client is gone (a stream's viewer sends nothing after its request).
    bool read_from(Client& c) {
        char buffer[2048];
        while (true) {
            ssize_t n = recv(c.fd, buffer, sizeof buffer, 0);
            if (n == 0) return false;
            if (n < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
            if (c.kind != Kind::Reading) continue; // anything after the request is ignored
            c.request.append(buffer, size_t(n));
            if (c.request.find("\r\n\r\n") != std::string::npos) { answer(c); return true; }
            if (c.request.size() > request_limit) { finish(c, refuse(431, "Request Header Fields Too Large")); return true; }
        }
    }

    // Sends what it can; false once the client is gone or its reply is all sent.
    bool write_to(Client& c) {
        while (c.sent < c.out.size()) {
            ssize_t n = send(c.fd, c.out.data() + c.sent, c.out.size() - c.sent, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
            if (n <= 0) return false;
            c.sent += size_t(n);
        }
        c.out.clear(); c.sent = 0;
        if (c.close_after) return false;
        // A stream's viewer done with its picture: the newest one, when there is a newer one.
        if (c.kind == Kind::Stream && picture_number > c.number && !part.empty()) {
            if (picture_number - c.number > 1 && c.number) { std::lock_guard<std::mutex> guard(status_lock); shown.late += picture_number - c.number - 1; }
            c.out = part; c.number = picture_number;
            return write_to(c);
        }
        return true;
    }

    // ---- Pictures ----

    bool watched() const {
        return std::any_of(clients.begin(), clients.end(), [](const Client& c) { return c.kind == Kind::Stream || c.kind == Kind::Still; });
    }
    Clock::duration spacing() const { return std::chrono::microseconds(1000000 / std::max(1u, applied.fps)) * 3 / 4; }

    // A picture when the screen changed, at most once a frame of the asked rate.
    void make_picture() {
        if (!jpeg) return;
        {
            std::lock_guard<std::mutex> guard(lock);
            if (offered_serial == made_serial || Clock::now() < last_made + spacing()) return;
            picture = offered;
            made_serial = offered_serial;
        }
        last_made = Clock::now();
        const auto& file = jpeg->make(picture.data());
        jpeg_bytes.assign(reinterpret_cast<const char*>(file.data()), file.size());
        part = std::string("--") + boundary + "\r\nContent-Type: image/jpeg\r\nContent-Length: " + std::to_string(file.size()) + "\r\n\r\n";
        part += jpeg_bytes;
        part += "\r\n";
        ++picture_number;
        { std::lock_guard<std::mutex> guard(status_lock); ++shown.frames; }
        for (auto& c : clients) {
            if (c.kind == Kind::Still && c.out.empty() && picture_number > c.number) {
                finish(c, reply(200, "OK", "image/jpeg", jpeg_bytes, false));
            } else if (c.kind == Kind::Stream && c.out.empty()) {
                c.out = part; c.sent = 0; c.number = picture_number;
            }
        }
    }

    // ---- The thread ----

    void run() {
#ifdef __linux__
        setpriority(PRIO_PROCESS, unsigned(syscall(SYS_gettid)), 10);
#endif
        Clock::time_point retry {};
        while (running.load()) {
            ScreenMirrorMode mode;
            { std::lock_guard<std::mutex> guard(lock); mode = wanted; }
            if (mode != applied) apply(mode);
            else if (mode.on && listener < 0 && Clock::now() >= retry) { listen_on(); retry = Clock::now() + std::chrono::seconds(2); } // the port was taken

            std::vector<pollfd> waits;
            waits.push_back({wake_read, POLLIN, 0});
            if (listener >= 0) waits.push_back({listener, short(clients.size() < sockets_max ? POLLIN : 0), 0});
            const size_t first_client = waits.size();
            for (const auto& c : clients) waits.push_back({c.fd, short(POLLIN | (c.out.empty() ? 0 : POLLOUT)), 0});
            // Up to the next picture's time when one waits to be made, else a while (requests time out).
            int timeout = 500;
            {
                std::lock_guard<std::mutex> guard(lock);
                if (watched() && offered_serial != made_serial) {
                    auto due = std::chrono::duration_cast<std::chrono::milliseconds>(last_made + spacing() - Clock::now()).count();
                    timeout = int(std::clamp<long long>(due, 0, 500));
                }
            }
            if (poll(waits.data(), waits.size(), timeout) < 0 && errno != EINTR) break;
            if (waits[0].revents & POLLIN) { char drain[64]; while (read(wake_read, drain, sizeof drain) > 0) {} }
            if (listener >= 0 && waits.size() > 1 && (waits[1].revents & POLLIN)) accept_all();

            // Each client in turn: what it sent, then whatever waits for it (a send that would block waits for POLLOUT).
            const auto now = Clock::now();
            for (size_t i = 0; i < clients.size(); ++i) {
                Client& c = clients[i];
                short events = first_client + i < waits.size() ? waits[first_client + i].revents : 0;
                bool alive = true;
                if (events & (POLLIN | POLLHUP | POLLERR)) alive = read_from(c);
                if (alive && c.kind == Kind::Reading && now - c.since > request_time) alive = false;
                if (alive && c.kind == Kind::Still && c.out.empty() && now - c.since > still_time) finish(c, refuse(503, "Service Unavailable"));
                if (alive && !c.out.empty()) alive = write_to(c);
                if (!alive) { close(c.fd); c.fd = -1; }
            }
            drop_closed();

            const bool watching = applied.on && watched();
            taking.store(watching);
            if (watching) {
                make_picture();
                for (auto& c : clients) if (!c.out.empty() && c.sent == 0 && !write_to(c)) { close(c.fd); c.fd = -1; }
                drop_closed();
            } else if (!part.empty()) {
                part.clear(); jpeg_bytes.clear(); // the screen goes on changing unseen: the next viewer waits for a fresh one
            }
            count_viewers();
        }
        close_all();
    }

    void drop_closed() { clients.erase(std::remove_if(clients.begin(), clients.end(), [](const Client& c) { return c.fd < 0; }), clients.end()); }
};

MirrorStream::MirrorStream(const ScreenMirrorMode& initial, uint16_t port) : worker(std::make_unique<Worker>(initial, port)) {}
MirrorStream::~MirrorStream() = default;

void MirrorStream::set_mode(const ScreenMirrorMode& mode) {
    { std::lock_guard<std::mutex> guard(worker->lock); worker->wanted = mode; }
    worker->wake();
}

bool MirrorStream::wants_frame() const { return worker->need_frame.load(); }

void MirrorStream::offer(const void* pixels, size_t stride) {
    if (!worker->taking.load() && !worker->need_frame.load()) return;
    {
        std::lock_guard<std::mutex> guard(worker->lock);
        for (unsigned row = 0; row < screen_height; ++row)
            std::memcpy(worker->offered.data() + size_t(row) * screen_width, static_cast<const uint8_t*>(pixels) + row * stride, screen_width * 4);
        ++worker->offered_serial;
    }
    worker->need_frame.store(false);
    worker->wake();
}

ScreenMirrorStatus MirrorStream::status() const {
    std::lock_guard<std::mutex> guard(worker->status_lock);
    return worker->shown;
}

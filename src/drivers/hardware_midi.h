// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "surface/gamepad.h"
#include "surface/move_lights.h"
#include "surface/move_surface.h"
#include "surface/midi.h"
#include <alsa/asoundlib.h>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct MidiPortInfo {
    std::string address, card, name, driver;
    bool input = false, output = false, surface = false;
};

// The open ports and output losses, as the `midi` command reports them.
struct MidiPorts {
    std::vector<MidiPortInfo> ports; // `input` and `output` are the directions open now.
    unsigned send_drops = 0, input_errors = 0;
};

// ALSA owns the UARTs and USB endpoints. Device numbers are discovered, never
// assumed. All methods run on one control thread; no audio-thread scanning.
class HardwareMidi {
public:
    using Receive = std::function<void(const MidiPortInfo&, const MidiPacket&)>;
    using GamepadReceive = std::function<void(const GamepadEvent&)>;
    using MoveReceive = std::function<void(const MoveInput&)>;
    static constexpr unsigned output_packets = 64; // queued complete messages per output port
    static std::vector<MidiPortInfo> enumerate();
    HardwareMidi();
    ~HardwareMidi();
    HardwareMidi(const HardwareMidi&) = delete;
    HardwareMidi& operator=(const HardwareMidi&) = delete;
    bool rescan(); // true if an open input disappeared; caller must panic
    void read(const Receive& receive);
    // A game controller's keys and sticks (surface/gamepad.h) that came in
    // since the last call, in order, on a device that has one; wait() wakes
    // for them as for MIDI. The MPC has none: nothing ever arrives.
    void read_gamepad(const GamepadReceive& receive);
    bool has_gamepad() const;
    // Ableton Move's controls (surface/move_surface.h) that came in since the
    // last call, in order, on a device that is a Move; wait() wakes for them
    // as for MIDI. The MPC has none: nothing ever arrives.
    void read_move(const MoveReceive& receive);
    bool has_move() const;
    // Ableton Move's own lights as the app asked for them (surface/move_lights.h),
    // every pass of the lights on a device that is a Move: what changed goes out,
    // and pads fade on to their colours. Once called with any light set, the
    // MPC's lights (send_surface()) are no longer put on the Move's. The MPC has
    // none: nothing is sent.
    void send_move_lights(const MoveLights& lights, std::chrono::steady_clock::time_point now);
    // Sleeps until an open input has bytes, wake_handle() is written or
    // `timeout_ns` passes, so input is read as it arrives rather than on the
    // next fixed tick.
    void wait(long long timeout_ns);
    // An eventfd any thread may write (Session::wake_midi(), the audio thread
    // too): the wait() running now, or the next, returns at once.
    int wake_handle() const { return wake_fd; }
    bool send(const std::string& address, const MidiPacket& packet);
    bool send_surface(const MidiPacket& packet); // false without a surface output
    void flush();
    bool has_surface() const;
    std::string json() const;
    MidiPorts open_ports() const;
    std::vector<std::string> outputs() const;
    // The ports open now, rebuilt only when rescan() changes them, for a
    // caller that looks every pass without allocating.
    const std::vector<MidiPortInfo>& open_list() const { return open; }
    unsigned generation() const { return changes; } // counts changes to open_list()
private:
    unsigned changes = 0;
    void list_open();
    std::vector<MidiPortInfo> open;
    struct Port;
    std::vector<std::unique_ptr<Port>> ports;
    unsigned send_drops = 0, input_errors = 0;
    int wake_fd = -1; // an eventfd: wait() watches it, wake_handle() lends it
};

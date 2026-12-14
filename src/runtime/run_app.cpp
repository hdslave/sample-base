// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "runtime/run_app.h"
#include "drivers/audio.h"
#include "drivers/codec_power.h"
#include "drivers/display.h"
#include "drivers/mixer.h"
#include "drivers/screen_mirror.h"
#include "drivers/usb_audio.h"
#include "drivers/usb_gadget.h"
#include "drivers/usb_network.h"
#include "runtime/control_socket.h"
#include "runtime/controller.h"
#include "runtime/reports.h"
#include "runtime/screen.h"
#include "runtime/session.h"
#include <algorithm>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

namespace {
volatile std::sig_atomic_t interrupted = 0;
void signal_handler(int) { interrupted = 1; }

// AudioDevice's callback: the app renders each block, and the computer
// records what it rendered, and its stems, when it is recording over USB-C.
struct AudioRoute { App& app; UsbAudioOutput& usb; };
// The screen's counters for the status line.
// Screen Mirror's state for the app and the status line.
void record_mirror(Session::Mirror& out, const ScreenMirrorStatus& status) {
    out.state.store(uint8_t(status.state));
    out.width.store(uint16_t(status.format.width)); out.height.store(uint16_t(status.format.height)); out.fps.store(uint16_t(status.format.fps));
    out.mjpeg.store(status.format.mjpeg); out.fallback.store(status.fallback); out.held.store(status.held);
    out.frames.store(status.frames); out.late.store(status.late); out.bad.store(status.bad);
    out.network.store(status.network); out.port.store(status.port); out.viewers.store(uint16_t(status.viewers));
}

void record_screen(ScreenStats& screen, const Display::Stats& stats, std::chrono::steady_clock::duration draw) {
    screen.presented.store(stats.presented, std::memory_order_relaxed);
    screen.pushed.store(stats.pushed, std::memory_order_relaxed);
    screen.pixels.store(stats.pixels, std::memory_order_relaxed);
    screen.clips.store(stats.clips, std::memory_order_relaxed);
    screen.last_push_us.store(stats.last_push_us, std::memory_order_relaxed);
    screen.max_push_us.store(stats.max_push_us, std::memory_order_relaxed);
    screen.full_push_us.store(stats.full_push_us, std::memory_order_relaxed);
    screen.draw_us.store(uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(draw).count()), std::memory_order_relaxed);
}

void render(void* context, const AudioBlock& input, AudioBlock& output) {
    auto& route = *static_cast<AudioRoute*>(context);
    route.app.render(input, output);
    const AudioBlock* mix = route.app.usb_mix();
    route.usb.push((mix ? *mix : output).data(), audio_frames, route.app.stems());
}

// The app's format, or the default when the device refuses it. Throws only
// when the default fails too.
std::unique_ptr<AudioDevice> open_audio(const Options& options, AudioFormat wanted, SpeakerHold& speaker) {
    if (wanted != AudioFormat {}) {
        try { return std::make_unique<AudioDevice>(options.audio_output, options.audio_input, wanted, &speaker); }
        catch (const std::exception& error) { std::cerr << "Audio format refused, using 44100 Hz: " << error.what() << '\n'; }
    }
    return std::make_unique<AudioDevice>(options.audio_output, options.audio_input, AudioFormat {}, &speaker);
}
} // namespace

int run_app(App& app, const Options& options) {
    signal(SIGINT, signal_handler); signal(SIGTERM, signal_handler);
    std::unique_ptr<Display> display;
    juce::Typeface::Ptr prompt_font;
    if (!options.headless) { prompt_font = load_typeface(); display = std::make_unique<Display>(); }
    // Before the gadget's rebind below, which makes networkd configure usb0 again.
    std::string network_error, network = keep_usb_network(network_error);
    if (!network.empty() || !network_error.empty())
        std::cout << "USB network: " << (network_error.empty() ? network : network_error) << std::endl;
    // Before anything opens audio or MIDI: the gadget's rebind replaces its cards.
    if (options.usb_output == "auto" && options.usb_stems)
        std::cout << "USB-C audio: " << describe(widen_uac2_playback(UsbAudioOutput::channels)) << std::endl;
    UsbAudioOutput usb_output; // Outlives the audio thread, which feeds it.
    // The built-in speaker stays off while an audio device powers the codec up; the controller's mixer puts it
    // back once the codec has settled. Outlives both.
    SpeakerHold speaker_hold {speaker_switch_io()};
    AudioFormat requested = app.audio_format(); // Screen thread: what the app last asked for
    // The screen as a USB webcam (or a network stream where the kernel takes no module), at the app's mode from the
    // start (its own thread does the work).
    ScreenMirrorMode mirror_mode = app.screen_mirror();
    std::unique_ptr<ScreenMirror> mirror;
    if (display) mirror = std::make_unique<ScreenMirror>(mirror_mode);
    auto audio = open_audio(options, requested, speaker_hold);
    usb_output.set_device_rate(audio->format().rate);
    Controller controller(app, options.surface_required, usb_output, options.usb_output == "auto", &speaker_hold);
    ControlServer server(options.runtime);
    Session session;
    // The format open now, before any thread starts: the service thread sets the USB-C gadget's rate from it
    // on its first pass, which may come before the audio thread's first block.
    session.audio.rate.store(audio->format().rate); session.audio.periods.store(audio->format().periods);
    if (display) session.canvas = display->canvas(); // the image the app draws: the panel's (drivers/display_canvas.h)
    app.attach(session);
    AudioRoute route {app, usb_output};
    // A device whose controls come in its audio cycle hands them to the app there (surface/move_surface.h move_now()).
    move_now_route().context.store(&app, std::memory_order_relaxed);
    move_now_route().hook.store([](void* context, const MoveInput& input) { static_cast<App*>(context)->move_now(input); },
                                std::memory_order_release);
    if (options.usb_output != "off") usb_output.start(options.usb_output);
    auto deadline = options.seconds ? std::chrono::steady_clock::now() + std::chrono::seconds(options.seconds)
                                    : std::chrono::steady_clock::time_point::max();
    std::thread audio_thread, control_thread;
    try {
        // The audio thread runs one device at a time; a format change closes it and opens the next.
        audio_thread = std::thread([&] {
            while (true) {
                usb_output.set_device_rate(audio->format().rate);
                app.audio_opened(audio->format());
                audio->run(session.running, session.failed, session.audio, render, &route, &session.audio_reopen);
                if (!session.running.load()) break;
                audio.reset();
                try { audio = open_audio(options, app.audio_format(), speaker_hold); }
                catch (const std::exception& error) {
                    std::cerr << error.what() << '\n';
                    session.failed.store(true); session.running.store(false); break;
                }
                session.audio.reopens.fetch_add(1);
                session.audio_reopen.store(false);
            }
        });
        control_thread = std::thread([&] { controller.run(session, server); });
        std::cout << "READY sample-base JUCE " << JUCE_MAJOR_VERSION << '.' << JUCE_MINOR_VERSION << '.' << JUCE_BUILDNUMBER << std::endl;
        // This thread draws the screen: the remote prompt while one is shown,
        // otherwise the app. present() waits while the panel still receives
        // the last frame, so the panel's SPI push sets the rate, and frames
        // never come closer than the app's frame interval.
        // Every frame is a whole draw() whatever changed, so the loop draws
        // only as often as what is on the screen asks:
        //   a control used in the last hands_on   every App::frame_interval()
        //   the picture changing by itself        every App::frame_interval()
        //   a few frames after it last changed    slowing to settle_interval
        //   standing still                        every idle_interval (10 a second)
        // Between frames it sleeps on session.wake: a control, a note from
        // outside or a screenshot wakes it for the next frame the cap allows.
        using ScreenClock = std::chrono::steady_clock;
        constexpr std::chrono::microseconds fast_interval {16667}, settle_interval {50000}, idle_interval {100000}, hands_on {300000};
        constexpr unsigned settle_after = 3, idle_after = 8; // frames in a row that changed nothing
        const DisplayCanvas canvas = session.canvas; // the panel's image (the MPC's 320 x 240, or a larger device's)
        juce::Image image(juce::Image::ARGB, canvas.width, canvas.height, true);
        uint32_t seen = session.wake.events.load();
        auto last_input = ScreenClock::now() - hands_on; // none yet
        unsigned still = 0;
        while (session.running.load() && !interrupted && ScreenClock::now() < deadline) {
            auto start = ScreenClock::now();
            bool changed = false;
            if (auto wanted = app.audio_format(); wanted != requested) { requested = wanted; session.audio_reopen.store(true); }
            if (auto wanted = app.screen_mirror(); mirror && wanted != mirror_mode) { mirror_mode = wanted; mirror->set_mode(wanted); }
            if (display) {
                {
                    juce::Graphics g(image);
                    std::string prompt;
                    if (session.prompting.load()) { std::lock_guard<std::mutex> lock(session.prompt_lock); prompt = session.prompt; }
                    if (!prompt.empty()) { // at the screen's place on a larger canvas
                        if (!canvas.screen_only()) { g.fillAll(juce::Colours::black); g.addTransform(screen_transform(canvas)); }
                        draw_prompt(g, prompt_font, prompt);
                    } else {
                        app.draw(g);
                    }
                }
                auto drawn = ScreenClock::now();
                changed = display->present(image);
                if (mirror && (changed || mirror->wants_frame())) mirror->offer(image); // the remote prompt too: what the panel shows
                record_screen(session.screen, display->stats(), drawn - start);
                if (mirror) record_mirror(session.mirror, mirror->status());
                if (session.screenshot.exchange(false)) save_png(image, options.runtime + "/screen.png");
            }
            still = changed ? 0 : std::min(still + 1, idle_after);
            const bool hands = start - last_input < hands_on;
            const auto active_interval = display ? std::clamp(app.frame_interval(), fast_interval, idle_interval) : fast_interval;
            // A hand on the controls: the selected rate, even if this frame stayed still. What a control does often
            // shows a frame or more after it (the engine answers a block later), so a still frame is no reason to
            // slow while the hand is there.
            const auto interval = !display ? idle_interval : hands ? active_interval
                                : still >= idle_after ? idle_interval
                                : still >= settle_after ? std::max(active_interval, settle_interval) : active_interval;
            // Asleep until the frame is due. A control wakes it at the earliest frame allowed by the cap.
            // `seen` is from before this frame was drawn, so a control used while it was (which
            // the picture may have missed) counts too, and is not left waiting out a still screen's interval.
            if (session.wake.sleep_until(start + interval, seen)) {
                seen = session.wake.events.load();
                last_input = ScreenClock::now();
                std::this_thread::sleep_until(start + active_interval);
            }
        }
    } catch (...) {
        session.running.store(false);
        if (audio_thread.joinable()) audio_thread.join();
        if (control_thread.joinable()) control_thread.join();
        audio.reset();
        throw;
    }
    session.running.store(false); audio_thread.join(); control_thread.join();
    move_now_route().hook.store(nullptr, std::memory_order_release);
    // The codec powers down before the controller's mixer restores the speaker switch, so restoring it does
    // not start the speaker's amplifier for the moment before.
    audio.reset();
    std::cout << status_line(session, app, usb_output) << std::endl;
    return session.failed.load() ? 1 : 0;
}

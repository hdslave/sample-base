// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "runtime/reports.h"
#include "drivers/card_share.h"
#include "drivers/file_share.h"
#include "drivers/platform.h"
#include "drivers/screen_mirror.h"
#include <algorithm>
#include <cstdio>

std::string status_line(const Session& session, const App& app, const UsbAudioOutput& usb_output) {
    const auto& audio = session.audio;
    char reply[1600];
    snprintf(reply, sizeof(reply), "OK frames=%llu sounding_blocks=%llu hardware_events=%u external_events=%u synthetic_events=%u "
             "held=%04x last_pad=%d velocity=%d last_midi=%06x peak=%.6f input_peak=%.6f capture_frames=%llu capture_active=%u "
             "xruns=%u capture_xruns=%u clocks=%u screen_presented=%llu screen_pushed=%llu screen_pixels=%llu screen_clips=%llu screen_push_us=%u "
             "screen_max_push_us=%u screen_full_push_us=%u screen_draw_us=%u headphones=%d line_out=%d push_exit=%u usb_output=%s card_share=%s "
             "audio_rate=%u audio_periods=%u audio_latency_frames=%u audio_reopens=%u mirror=%s mirror_size=%ux%u%s mirror_fps=%u mirror_frames=%llu mirror_late=%llu mirror_bad=%llu mirror_held=%u mirror_viewers=%u "
             "file_share=%s file_share_users=%u gamepad_events=%u move_events=%u canvas=%dx%d@%d",
             static_cast<unsigned long long>(audio.frames.load()), static_cast<unsigned long long>(audio.sounding_blocks.load()),
             session.hardware_events.load(), session.external_events.load(), session.synthetic_events.load(), session.held.load(),
             session.last_pad.load() + 1, session.velocity.load(), session.last_midi.load(), double(audio.peak.load()),
             double(audio.input_peak.load()), static_cast<unsigned long long>(audio.capture_frames.load()),
             unsigned(audio.capture_active.load()), audio.xruns.load(), audio.capture_xruns.load(), session.clocks.load(),
             static_cast<unsigned long long>(session.screen.presented.load()), static_cast<unsigned long long>(session.screen.pushed.load()),
             static_cast<unsigned long long>(session.screen.pixels.load()), static_cast<unsigned long long>(session.screen.clips.load()),
             session.screen.last_push_us.load(),
             session.screen.max_push_us.load(), session.screen.full_push_us.load(), session.screen.draw_us.load(),
             session.plugged(Jack::Headphones), session.plugged(Jack::LineOut), unsigned(session.push_exit.load()), usb_stream_state_names[size_t(usb_output.state())],
             card_share_state_names[std::min<size_t>(session.card_share.load(), 3)],
             audio.rate.load(), audio.periods.load(), audio.periods.load() * audio_frames, audio.reopens.load(),
             mirror_state_name(MirrorState(session.mirror.state.load())), unsigned(session.mirror.width.load()), unsigned(session.mirror.height.load()),
             session.mirror.network.load() ? "-network" : session.mirror.mjpeg.load() ? "-mjpeg" : session.mirror.fallback.load() ? "-fallback" : "", unsigned(session.mirror.fps.load()),
             static_cast<unsigned long long>(session.mirror.frames.load()), static_cast<unsigned long long>(session.mirror.late.load()),
             static_cast<unsigned long long>(session.mirror.bad.load()), unsigned(session.mirror.held.load()), unsigned(session.mirror.viewers.load()),
             file_share_state_names[std::min<size_t>(session.file_share.load(), 3)], unsigned(session.file_share_users.load()),
             session.gamepad_events.load(), session.move_events.load(), session.canvas.width, session.canvas.height, session.canvas.scale);
    auto fields = app.status();
    return fields.empty() ? std::string(reply) : std::string(reply) + ' ' + fields;
}

std::string surface_json(const SurfaceState& state) {
    std::ostringstream out; out << "{\"timestamp_ns\":" << state.last.timestamp_ns << ",\"pitch\":" << state.pitch << ",\"channel_pressure\":" << unsigned(state.channel_pressure);
    for (const auto& pair : {std::make_pair("notes", &state.notes), std::make_pair("pressure", &state.pressure), std::make_pair("controls", &state.controls)}) {
        out << ',' << json_string(pair.first) << ":[";
        for (unsigned i = 0; i < pair.second->size(); ++i) { if (i) out << ','; out << unsigned((*pair.second)[i]); }
        out << ']';
    }
    out << ",\"last\":[";
    for (unsigned i = 0; i < state.last.size; ++i) { if (i) out << ','; out << unsigned(state.last.bytes[i]); }
    return out.str() + "]}";
}

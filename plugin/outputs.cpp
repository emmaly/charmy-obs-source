// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/outputs.h"

#include <obs.hpp>

#include <QAbstractButton>
#include <QMainWindow>

#include <chrono>
#include <string>

namespace charmy {

namespace {

using std::chrono::steady_clock;
using Result = std::optional<wire::Code>;
using Do = OutputState::Do;
using Phase = OutputState::Phase;
using Seen = OutputState::Seen;

constexpr auto kFailed = wire::Code::Failed;

bool called = false; // OBS, by the act that runs: the UI thread's

// Frontend is OBS's functions for one output.
struct Frontend {
    bool (*settled)();
    obs_output_t *(*output)();
    void (*start)();
    void (*stop)();
    // whether OBS makes the output before any start, and has none when it
    // cannot be started
    bool made;
    // whether it shows at once that it starts, once start has returned
    bool atOnce;
    const char *button = nullptr; // OBS's own, disabled from a start until it is up or has failed
};

constexpr Frontend kStream{obs_frontend_streaming_active, obs_frontend_get_streaming_output, obs_frontend_streaming_start,
                           obs_frontend_streaming_stop, false, false, "streamButton"};
constexpr Frontend kRecord{obs_frontend_recording_active, obs_frontend_get_recording_output, obs_frontend_recording_start,
                           obs_frontend_recording_stop, false, true};
constexpr Frontend kReplay{obs_frontend_replay_buffer_active, obs_frontend_get_replay_buffer_output, obs_frontend_replay_buffer_start,
                           obs_frontend_replay_buffer_stop, true, true};
constexpr Frontend kCamera{obs_frontend_virtualcam_active, obs_frontend_get_virtualcam_output, obs_frontend_start_virtualcam,
                           obs_frontend_stop_virtualcam, true, true};

// idle is false when OBS has no such button, and then only the time tells. A
// start of a stream that fails before OBS has told of it has no event.
bool idle(const Frontend &f) {
    if (!f.button) return false;
    const auto *window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    const auto *button = window ? window->findChild<QAbstractButton *>(QLatin1String(f.button)) : nullptr;
    return button && button->isEnabled();
}

Seen look(const Frontend &f) {
    const OBSOutputAutoRelease output = f.output();
    const char *error = output ? obs_output_get_last_error(output) : nullptr;
    const bool settled = f.settled(), active = output && obs_output_active(output);
    return {settled, active, error && *error, !settled && !active && idle(f)};
}

Result start(const Frontend &f, OutputState &state) {
    switch (state.start(look(f), steady_clock::now())) {
    case Do::Nothing: return std::nullopt;
    case Do::Refuse: return kFailed;
    case Do::Call: break;
    }
    if (f.made && !OBSOutputAutoRelease(f.output())) return kFailed; // off in OBS's settings, or not installed
    state.asked(steady_clock::now());
    called = true;
    f.start();
    const auto now = steady_clock::now(); // a dialog may have been open
    state.returned(now);
    const Seen seen = look(f);
    if (f.atOnce ? !state.called(seen, now) : state.phase(seen, now) == Phase::Off) return kFailed;
    return std::nullopt;
}

Result stop(const Frontend &f, OutputState &state) {
    switch (state.stop(look(f), steady_clock::now())) {
    case Do::Nothing: return std::nullopt;
    case Do::Refuse: return kFailed;
    case Do::Call: break;
    }
    state.stopAsked(steady_clock::now()); // first, since OBS may tell of the end at once
    called = true;
    f.stop();
    return std::nullopt;
}

bool on(const Frontend &f, const OutputState &state) { return state.phase(look(f), steady_clock::now()) == Phase::On; }

Result studio(bool on) {
    if (obs_frontend_preview_program_mode_active() == on) return std::nullopt;
    called = true;
    obs_frontend_set_preview_program_mode(on);
    return std::nullopt;
}

Result pauseRecording(const OutputState &state, bool pause) {
    if (!on(kRecord, state)) return kFailed;
    if (obs_frontend_recording_paused() == pause) return std::nullopt;
    called = true;
    obs_frontend_recording_pause(pause);
    // OBS does nothing for a recording that cannot pause.
    if (obs_frontend_recording_paused() != pause) return kFailed;
    return std::nullopt;
}

Result addChapter(const OutputState &state, const std::string &name) {
    if (!on(kRecord, state) || obs_frontend_recording_paused()) return kFailed;
    const OBSOutputAutoRelease output = obs_frontend_get_recording_output();
    if (!output || !obs_frontend_recording_add_chapter(name.c_str())) return kFailed;
    return std::nullopt;
}

Result saveReplay(OutputState &state) {
    if (!on(kReplay, state) || !state.save(steady_clock::now())) return kFailed;
    called = true;
    obs_frontend_replay_buffer_save();
    return std::nullopt;
}

} // namespace

void Outputs::event(obs_frontend_event event) {
    using Event = OutputState::Event;
    const auto now = steady_clock::now();
    switch (event) {
    case OBS_FRONTEND_EVENT_STREAMING_STARTING: return stream_.event(Event::Starting, now);
    case OBS_FRONTEND_EVENT_STREAMING_STARTED: return stream_.event(Event::Started, now);
    case OBS_FRONTEND_EVENT_STREAMING_STOPPING: return stream_.event(Event::Stopping, now);
    case OBS_FRONTEND_EVENT_STREAMING_STOPPED: return stream_.event(Event::Stopped, now);
    case OBS_FRONTEND_EVENT_RECORDING_STARTING: return record_.event(Event::Starting, now);
    case OBS_FRONTEND_EVENT_RECORDING_STARTED: return record_.event(Event::Started, now);
    case OBS_FRONTEND_EVENT_RECORDING_STOPPING: return record_.event(Event::Stopping, now);
    case OBS_FRONTEND_EVENT_RECORDING_STOPPED: return record_.event(Event::Stopped, now);
    case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING: return replay_.event(Event::Starting, now);
    case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED: return replay_.event(Event::Started, now);
    case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPING: return replay_.event(Event::Stopping, now);
    case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED: return replay_.event(Event::Stopped, now);
    case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED: return camera_.event(Event::Started, now);
    case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED: return camera_.event(Event::Stopped, now);
    default: return;
    }
}

bool Outputs::called() const { return charmy::called; }

Result Outputs::act(const Place &place) {
    charmy::called = false;
    const Operation op = place->op;
    if (op == Operation::StudioOn) return studio(true);
    if (op == Operation::StudioOff) return studio(false);
    if (op == Operation::RecordStart) return start(kRecord, record_);
    if (op == Operation::RecordStop) return stop(kRecord, record_);
    if (op == Operation::RecordPause) return pauseRecording(record_, true);
    if (op == Operation::RecordResume) return pauseRecording(record_, false);
    if (op == Operation::RecordChapter) return addChapter(record_, place->text);
    if (op == Operation::ReplayStart) return start(kReplay, replay_);
    if (op == Operation::ReplayStop) return stop(kReplay, replay_);
    if (op == Operation::ReplaySave) return saveReplay(replay_);
    if (op == Operation::VirtualCamOn) return start(kCamera, camera_);
    if (op == Operation::VirtualCamOff) return stop(kCamera, camera_);
    if (op == Operation::StreamStart) return start(kStream, stream_);
    if (op == Operation::StreamStop) return stop(kStream, stream_);
    return wire::Code::Unsupported;
}

} // namespace charmy

// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/runner.h"

#include "core/brings.h"
#include "plugin/guard.h"
#include "plugin/sources.h"
#include "plugin/transform.h"

#include <obs.hpp>

#include <algorithm>
#include <chrono>
#include <utility>
#include <variant>

namespace charmy {

using std::chrono::steady_clock;
using std::chrono::system_clock;
using wire::Code;

namespace {

constexpr std::chrono::milliseconds kFrame{16};
constexpr std::chrono::milliseconds kLongTransition{20000}; // as long as OBS lets one be set

// sceneTime is how long a scene switch may take to be told of. Outside studio
// mode OBS tells of it inside the call. In studio mode it does so when the
// transition has ended, and a stinger's time, or one that the scene has for
// itself, is not the one set in OBS.
std::chrono::milliseconds sceneTime(const Place &place) {
    if (place->op != Operation::SwitchScene && place->op != Operation::Transition) return {};
    if (obs_frontend_preview_program_mode_active()) return std::max(kLongTransition, place->over.value_or(std::chrono::milliseconds(0)));
    return place->over.value_or(std::chrono::milliseconds(obs_frontend_get_transition_duration()));
}

// stands tells that OBS is as the command asks, so that it brings nothing.
bool stands(const Place &place) {
    switch (place->op) {
    case Operation::Show:
    case Operation::Hide: {
        const Item at(place);
        return at.item && obs_sceneitem_visible(at.item) == (place->op == Operation::Show);
    }
    case Operation::Text: {
        const OBSSourceAutoRelease source = sourceOf(place->source);
        const OBSDataAutoRelease now = source ? obs_source_get_settings(source) : nullptr;
        return now && place->text == obs_data_get_string(now, "text");
    }
    case Operation::SwitchScene:
        return !obs_frontend_preview_program_mode_active() && takeUuid(obs_frontend_get_current_scene()) == place->source;
    case Operation::MediaPlay:
    case Operation::MediaStop: {
        const OBSSourceAutoRelease source = sourceOf(place->source);
        if (!source) return true;
        return place->op == Operation::MediaPlay ? mediaGoes(source, false) : !mediaGoes(source, true);
    }
    default: return false;
    }
}

} // namespace

Runner::Runner(Host host) : host_(std::move(host)) {
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(kFrame);
    QObject::connect(&timer_, &QTimer::timeout, &timer_, slot("moving", [this] {
        motion_.tick(*this, steady_clock::now());
        watch();
    }));
}

void Runner::narrowed() noexcept {
    motion_.narrowed(*this);
    watch();
}

void Runner::happened(Motion::Event event) noexcept {
    motion_.event(event);
    watch();
}

void Runner::watch() noexcept {
    if (!motion_.moving()) timer_.stop();
    else if (!timer_.isActive()) timer_.start();
}

std::variant<Readings, Code> Runner::read(const Place &place) { return readPlace(place); }
std::optional<Code> Runner::prepare(const Place &place) { return preparePlace(place); }

bool Runner::set(const Place &place, const Motion::Values &values, const std::string &id) {
    const CauseScope scope(id);
    expect(place, id);
    if (!setPlace(place, values)) return false;
    // What is set now is what its event will say, if no one else changes it.
    if (auto now = nowSet(place)) host_.causes().moving(now->thing, std::move(now->values), id, steady_clock::now());
    return true;
}

void Runner::expect(const Place &place, const std::string &id) {
    const auto now = steady_clock::now();
    for (Expected &e : bringsOf(*place, host_.known(), id, now, expectScene(now, sceneTime(place)))) host_.causes().expect(std::move(e));
}

void Runner::onCommand(std::uint64_t session, const wire::Incoming &in, const Came &came) noexcept {
    guarded("a command", [&] {
        const auto now = steady_clock::now();
        if (!rate_.take(now)) {
            answer(session, in.id, Code::Failed);
            if (rate_.tell(now)) refused(in.command, Code::Failed);
            return;
        }
        auto read = receive(in.command);
        if (const Code *code = std::get_if<Code>(&read)) {
            answer(session, in.id, *code);
            return refused(in.command, *code);
        }
        Queued queued{session, std::move(std::get<Command>(read)), std::chrono::milliseconds(in.command.ttlMs), came, in.id};
        Activity::Entry entry{system_clock::now(), in.command.flow, queued.command.op, {}, {}};
        host_.post([this, queued = std::move(queued), entry = std::move(entry)] { onUi(queued, entry); });
    });
}

void Runner::answer(std::uint64_t session, const std::string &id, std::optional<Code> code) {
    if (auto frame = wire::result(id, code)) host_.send(session, std::move(*frame));
}

// refused tells the window of a command that did not get to the UI thread.
// Nothing the server wrote goes in but the flow's name.
void Runner::refused(const wire::Command &in, Code code) {
    Activity::Entry entry{system_clock::now(), in.flow, operationFromKey(in.op).value_or(Operation::Count), {}, code};
    host_.post([this, entry = std::move(entry)] { host_.record(entry); });
}

// onUi may be in here twice: OBS may ask something while an output starts, and
// goes on with what is posted. run does nothing the second time.
void Runner::onUi(const Queued &queued, Activity::Entry entry) {
    const Outcome outcome = run(queued, *this, steady_clock::now());
    watch(); // here, since act may throw after it started something
    if (outcome.answered) guarded("answering", [&] { answer(queued.session, queued.id, outcome.code); });
    entry.result = outcome.code;
    entry.unsure = !outcome.answered;
    guarded("the name", [&] { entry.name = nameFor(queued.command, host_.known()); });
    host_.record(std::move(entry));
}

// act says whose the changes are before it makes any.
std::optional<Code> Runner::act(const Place &place, const std::string &id) {
    const CauseScope scope(id);
    const bool plays = place->op == Operation::MediaRestart || place->op == Operation::MediaPlay;
    const bool changes = !stands(place);
    const auto began = steady_clock::now();
    if (changes) expect(place, id);
    const auto code = perform(place, id);
    // An output may yet do what OBS was asked for, also when it looks as if not.
    const bool asked = outputKinds(place->op).empty() ? !code : outputs_.called();
    if (!asked) host_.causes().refused(id);
    // Whether or not its media may be seen, since a row may be turned on while
    // it plays.
    if (!code && changes && plays) host_.causes().mediaStarted(place->source, id, began);
    return code;
}

// With no default, the build fails when an operation is missing here. What
// built, in core/run.cpp, does not name never gets this far.
std::optional<Code> Runner::perform(const Place &place, const std::string &id) {
    switch (place->op) {
    case Operation::SwitchScene: return scenes_.switchTo(place);
    case Operation::PreviewScene: return scenes_.preview(place);
    case Operation::Transition: return scenes_.transition(place);
    case Operation::Show: return setShown(place, true);
    case Operation::Hide: return setShown(place, false);
    case Operation::ToggleShow: return setShown(place, std::nullopt);
    case Operation::Text: return setText(place);
    case Operation::OrderTop:
    case Operation::OrderBottom:
    case Operation::OrderUp:
    case Operation::OrderDown:
    case Operation::OrderAbove:
    case Operation::OrderBelow: return moveInOrder(place);
    case Operation::Lock: return setLocked(place, true);
    case Operation::Unlock: return setLocked(place, false);
    case Operation::Mute: return setMuted(place, true);
    case Operation::Unmute: return setMuted(place, false);
    case Operation::ToggleMute: return setMuted(place, std::nullopt);
    case Operation::FilterOn: return setFilter(place, true);
    case Operation::FilterOff: return setFilter(place, false);
    case Operation::FilterToggle: return setFilter(place, std::nullopt);
    case Operation::MediaPlay:
    case Operation::MediaPause:
    case Operation::MediaStop:
    case Operation::MediaRestart: return controlMedia(place);
    case Operation::Refresh: return refreshBrowser(place);
    case Operation::StudioOn:
    case Operation::StudioOff:
    case Operation::RecordStart:
    case Operation::RecordStop:
    case Operation::RecordPause:
    case Operation::RecordResume:
    case Operation::RecordChapter:
    case Operation::ReplayStart:
    case Operation::ReplayStop:
    case Operation::ReplaySave:
    case Operation::VirtualCamOn:
    case Operation::VirtualCamOff:
    case Operation::StreamStart:
    case Operation::StreamStop: {
        // OBS may ask something in a dialog, and runs its own event loop while it
        // waits: what the streamer, a hotkey, or another plugin does there is not
        // this command's. Its own changes are expected by kind.
        const CauseScope::Paused loop;
        return outputs_.act(place);
    }
    case Operation::Opacity:
    case Operation::Position:
    case Operation::Scale:
    case Operation::Rotate:
    case Operation::Volume: return motion_.act(*this, place, steady_clock::now(), id);
    case Operation::Count: return Code::Unsupported;
    }
    return Code::Unsupported;
}

} // namespace charmy

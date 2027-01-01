// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/scenes.h"

#include "plugin/guard.h"
#include "plugin/inventory.h"

#include <obs.hpp>

#include <QApplication>
#include <QEvent>
#include <QMainWindow>

#include <chrono>
#include <string>
#include <utility>

namespace charmy {

namespace {

using std::chrono::steady_clock;
using wire::Code;

constexpr std::chrono::milliseconds kLook{100};

std::string nameOf(const obs_source_t *source) {
    const char *name = source ? obs_source_get_name(source) : nullptr;
    return name ? name : "";
}

TransitionChoice choice() {
    const OBSSourceAutoRelease now = obs_frontend_get_current_transition();
    return {nameOf(now), obs_frontend_get_transition_duration()};
}

// find gives the one transition with a name, or null for none and for two.
OBSSourceAutoRelease find(const std::string &name) {
    const TransitionList all;
    OBSSourceAutoRelease found;
    for (std::size_t i = 0; i < all.list.sources.num; ++i) {
        obs_source_t *source = all.list.sources.array[i];
        if (name.empty() || nameOf(source) != name) continue;
        if (found) return nullptr;
        found = obs_source_get_ref(source);
    }
    return found;
}

// Output is what OBS shows the program scene with.
struct Output {
    OBSSourceAutoRelease transition;
    OBSSourceAutoRelease to; // what it goes to, until its sound has stopped too
    bool running = false;

    Output() : transition(obs_get_output_source(0)) {
        if (transition && obs_source_get_type(transition) != OBS_SOURCE_TYPE_TRANSITION) transition = nullptr;
        if (!transition) return;
        to = obs_transition_get_source(transition, OBS_TRANSITION_SOURCE_B);
        const float time = obs_transition_get_time(transition);
        running = to || (time > 0.0f && time < 1.0f);
    }
};

} // namespace

std::string takeUuid(obs_source_t *scene) {
    const OBSSourceAutoRelease held = scene;
    const char *uuid = held ? obs_source_get_uuid(held) : nullptr;
    return uuid ? uuid : "";
}

Scenes::Scenes() {
    timer_.setInterval(kLook);
    connect(&timer_, &QTimer::timeout, this, slot("the transition's timer", [this] { tick(); }));
    if (auto *window = static_cast<QMainWindow *>(obs_frontend_get_main_window())) window->installEventFilter(this);
}

std::optional<Code> Scenes::switchTo(const Place &place) {
    const OBSSourceAutoRelease scene = obs_get_source_by_uuid(place->source.c_str());
    if (!scene || obs_source_removed(scene)) return Code::NotFound;
    const bool studio = obs_frontend_preview_program_mode_active();
    // In studio mode the program may be a copy that the switch renews.
    if (!studio && takeUuid(obs_frontend_get_current_scene()) == place->source) return std::nullopt;
    settle();

    const Output output;
    if (!output.transition || (studio && output.running)) return Code::Failed; // OBS would ignore it
    const TransitionChoice now = choice();
    std::optional<std::string> name;
    if (!place->transition.empty()) {
        if (!find(place->transition)) return Code::NotFound;
        if (place->transition != now.name && !find(now.name)) return Code::Failed; // it could not be put back
        name = place->transition;
    }
    std::optional<int> duration;
    if (place->over) duration = static_cast<int>(place->over->count());
    const auto set = restore_.begin(now, name, duration, output.running, steady_clock::now());
    if (!set) return Code::Failed;
    watch();
    apply(*set, !output.running);
    if (const TransitionChoice got = choice(); (set->name && got.name != *set->name) || (set->duration && got.duration != *set->duration)) {
        restore(restore_.finish(got), !output.running);
        return Code::Failed;
    }
    obs_frontend_set_current_scene(scene);
    settle(); // at once, when OBS had nothing to start
    return std::nullopt;
}

std::optional<Code> Scenes::preview(const Place &place) {
    if (!obs_frontend_preview_program_mode_active()) return Code::Failed;
    const OBSSourceAutoRelease scene = obs_get_source_by_uuid(place->source.c_str());
    if (!scene || obs_source_removed(scene)) return Code::NotFound;
    obs_frontend_set_current_preview_scene(scene);
    return std::nullopt;
}

std::optional<Code> Scenes::transition(const Place &place) {
    if (!obs_frontend_preview_program_mode_active()) return Code::Failed;
    settle();
    const Output output;
    if (!output.transition || output.running) return Code::Failed;
    // The scene that was cleared, and no other. OBS takes it from the same place.
    if (takeUuid(obs_frontend_get_current_preview_scene()) != place->source) return Code::Failed;
    obs_frontend_preview_program_trigger_transition();
    return std::nullopt;
}

void Scenes::event(obs_frontend_event event, bool whole) {
    if (!restore_.pending()) return;
    if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP) restore_.cleared();
    if (!whole) return;
    if (event == OBS_FRONTEND_EVENT_TRANSITION_STOPPED || event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED) settle();
    else if (event == OBS_FRONTEND_EVENT_TRANSITION_CHANGED) restore_.nameChanged(choice().name);
    else if (event == OBS_FRONTEND_EVENT_TRANSITION_DURATION_CHANGED) restore_.durationChanged(choice().duration);
    else if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING) {
        finishNow();
        restore_.changing(); // what could not be put back has no place in another collection
    }
    watch();
}

void Scenes::stop() noexcept {
    timer_.stop();
    restore_ = {};
    if (auto *window = static_cast<QMainWindow *>(obs_frontend_get_main_window())) window->removeEventFilter(this);
}

// OBS saves the collection when it closes, and before it tells of that. Until it
// is known to stay open, no command may change what is saved.
bool Scenes::eventFilter(QObject *, QEvent *event) {
    if (event->type() != QEvent::Close) return false;
    exit_.close();
    guarded("closing", [this] { finishNow(); });
    guarded("closing's timer", [this] { watch(); }); // or it would stay closing
    return false;
}

// tick runs in OBS's event loop, so never while it closes.
void Scenes::tick() {
    if (exit_.closing()) exit_.tick(QApplication::activeModalWidget() != nullptr);
    settle();
}

// While OBS clears a collection it has no transition, so what is held waits for
// the collection to be there again, as after a rename.
void Scenes::settle() {
    const TransitionChoice now = choice();
    if (!now.name.empty()) {
        const bool running = Output().running;
        restore(restore_.check(now, running, steady_clock::now()), !running);
    }
    watch();
}

void Scenes::finishNow() {
    const TransitionChoice now = choice();
    if (!restore_.pending() || now.name.empty()) return;
    // A transition may not be changed while it runs, so it ends here.
    const Output output;
    if (output.to) {
        obs_transition_set(output.transition, output.to);
        obs_transition_force_stop(output.transition);
    }
    restore(restore_.finish(now), output.to || !output.running);
    watch();
}

// apply leaves the transition as it is while one runs: OBS 33 ignores a change,
// and OBS 31 would show the scene it came from again.
void Scenes::apply(const TransitionSet &set, bool still) {
    if (set.name && still) {
        const OBSSourceAutoRelease transition = find(*set.name);
        if (transition) obs_frontend_set_current_transition(transition);
    }
    if (set.duration) obs_frontend_set_transition_duration(*set.duration);
}

// restore puts back what it can. A transition the streamer has deleted or
// renamed cannot be, and is let go.
void Scenes::restore(const TransitionSet &set, bool still) {
    if (set.empty()) return;
    apply(set, still);
    if (!set.name || find(*set.name)) restore_.missed(set, choice(), steady_clock::now());
}

void Scenes::watch() {
    const bool needed = restore_.pending() || exit_.closing();
    if (!needed) timer_.stop();
    else if (!timer_.isActive()) timer_.start();
}

} // namespace charmy

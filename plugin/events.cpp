// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/events.h"

#include "plugin/guard.h"
#include "plugin/scenes.h"
#include "plugin/sources.h"
#include "plugin/transform.h"

#include <cstring>
#include <utility>

namespace charmy {

using std::chrono::steady_clock;
using What = Raised::What;

namespace {

// It outlives every Events: a source that is being destroyed may still raise a
// signal, and can no longer be disconnected from. It is then closed.
EventQueue queue;

constexpr std::size_t kMostText = 64 * 1024; // bytes read; an event says far less

std::string text(const char *s) { return s ? std::string(s) : std::string(); }
std::string uuidOf(const obs_source_t *source) { return source ? text(obs_source_get_uuid(source)) : std::string(); }

// raise queues a signal. fill copies from the calldata, and from the source or
// item only what OBS gives without a lock: its UUID, its ID, and its source.
template <class F> void raise(What what, F fill) noexcept {
    guarded("a signal", [&] {
        Raised r;
        r.what = what;
        r.at = steady_clock::now();
        r.scope = CauseScope::current();
        fill(r);
        queue.push(std::move(r));
    });
}

template <What what> void onSource(void *, calldata_t *data) {
    raise(what, [&](Raised &r) { r.source = uuidOf(static_cast<obs_source_t *>(calldata_ptr(data, "source"))); });
}

void onMute(void *, calldata_t *data) {
    raise(What::Muted, [&](Raised &r) {
        r.source = uuidOf(static_cast<obs_source_t *>(calldata_ptr(data, "source")));
        r.on = calldata_bool(data, "muted");
    });
}

// OBS raises it before it sets the volume, so a drain may not see it yet.
void onVolume(void *, calldata_t *data) {
    raise(What::Volume, [&](Raised &r) {
        r.source = uuidOf(static_cast<obs_source_t *>(calldata_ptr(data, "source")));
        r.value = calldata_float(data, "volume");
    });
}

void onEnable(void *, calldata_t *data) {
    raise(What::Enabled, [&](Raised &r) {
        r.source = uuidOf(static_cast<obs_source_t *>(calldata_ptr(data, "source")));
        r.on = calldata_bool(data, "enabled");
    });
}

void fillItem(Raised &r, calldata_t *data) {
    const auto *item = static_cast<obs_sceneitem_t *>(calldata_ptr(data, "item"));
    r.holder = uuidOf(obs_scene_get_source(static_cast<obs_scene_t *>(calldata_ptr(data, "scene"))));
    r.item = obs_sceneitem_get_id(item);
    r.source = uuidOf(obs_sceneitem_get_source(item));
}

void onVisible(void *, calldata_t *data) {
    raise(What::Visible, [&](Raised &r) {
        fillItem(r, data);
        r.on = calldata_bool(data, "visible");
    });
}

void onTransform(void *, calldata_t *data) {
    raise(What::Transform, [&](Raised &r) { fillItem(r, data); });
}

void onReorder(void *, calldata_t *data) {
    raise(What::Order, [&](Raised &r) { r.source = uuidOf(obs_scene_get_source(static_cast<obs_scene_t *>(calldata_ptr(data, "scene")))); });
}

enum : unsigned { kAudio = 1, kText = 2, kMedia = 4, kFilter = 8, kHolder = 16 };

struct Signal {
    unsigned what;
    const char *name;
    signal_callback_t handler;
};

constexpr Signal kSignals[] = {
    {kAudio, "mute", onMute},
    {kAudio, "volume", onVolume},
    {kText, "update", onSource<What::Settings>},
    {kMedia, "media_started", onSource<What::MediaStarted>},
    {kMedia, "media_play", onSource<What::MediaPlayed>},
    {kMedia, "media_restart", onSource<What::MediaPlayed>},
    {kMedia, "media_stopped", onSource<What::MediaStopped>},
    {kMedia, "media_ended", onSource<What::MediaEnded>},
    {kFilter, "enable", onEnable},
    {kHolder, "item_visible", onVisible},
    {kHolder, "item_transform", onTransform},
    {kHolder, "reorder", onReorder},
};

std::optional<EventKind> outputOf(obs_frontend_event event) {
    switch (event) {
    case OBS_FRONTEND_EVENT_STREAMING_STARTED: return EventKind::StreamStarted;
    case OBS_FRONTEND_EVENT_STREAMING_STOPPED: return EventKind::StreamStopped;
    case OBS_FRONTEND_EVENT_RECORDING_STARTED: return EventKind::RecordingStarted;
    case OBS_FRONTEND_EVENT_RECORDING_STOPPED: return EventKind::RecordingStopped;
    case OBS_FRONTEND_EVENT_RECORDING_PAUSED: return EventKind::RecordingPaused;
    case OBS_FRONTEND_EVENT_RECORDING_UNPAUSED: return EventKind::RecordingResumed;
    case OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED: return EventKind::ReplaySaved;
    case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED: return EventKind::VirtualCamStarted;
    case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED: return EventKind::VirtualCamStopped;
    case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED: return EventKind::StudioEnabled;
    case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED: return EventKind::StudioDisabled;
    default: return std::nullopt;
    }
}

} // namespace

Events::Events(Host host) : host_(std::move(host)) {
    timer_.setSingleShot(true);
    timer_.setTimerType(Qt::PreciseTimer);
    QObject::connect(&timer_, &QTimer::timeout, &timer_, slot("telling events", [this] { host_.drain(); }));
    queue.open(host_.post);
}

void Events::frontend(obs_frontend_event event) noexcept {
    if (stopped_) return;
    if (event == OBS_FRONTEND_EVENT_SCENE_CHANGED) return raise(What::Program, [](Raised &) {});
    if (const auto kind = outputOf(event)) raise(What::Output, [&](Raised &r) { r.kind = *kind; });
}

void Events::take(MonotonicTime now) { watcher_.raised(queue.take(), now); }

// guardedTake: what throws on the way has lost some of what was raised, so all
// that is watched is looked up.
template <class F> void Events::guardedTake(const char *where, F f) noexcept {
    if (stopped_) return;
    if (!guarded(where, f)) {
        guarded("looking for what was lost", [this] {
            const auto now = steady_clock::now();
            watcher_.sync(now);
            watcher_.recover(now);
        });
    }
    arm();
}

void Events::drain() noexcept {
    guardedTake("telling events", [this] {
        const auto now = steady_clock::now();
        take(now);
        watcher_.tick(now);
    });
}

void Events::later(std::chrono::milliseconds by) noexcept {
    if (!stopped_) timer_.start(by);
}

void Events::sync() noexcept {
    guardedTake("watching OBS", [this] {
        const auto now = steady_clock::now();
        take(now);
        watcher_.sync(now);
    });
}

void Events::anew(bool outputs) noexcept {
    guardedTake("watching OBS anew", [&] {
        const auto now = steady_clock::now();
        watcher_.drop(queue.take(), outputs, now);
        watcher_.sync(now);
    });
}

void Events::happened(Motion::Event event) noexcept {
    guardedTake("watching OBS anew", [&] {
        const auto now = steady_clock::now();
        watcher_.event(event, queue.take(), now);
        watcher_.sync(now);
    });
}

// stop holds no lock while it disconnects: OBS holds a signal's own while its
// handlers run, so each disconnect waits for those.
void Events::stop() noexcept {
    if (std::exchange(stopped_, true)) return;
    for (const auto &[uuid, connection] : connections_) disconnect(connection);
    connections_.clear();
    queue.close();
    timer_.stop();
    guarded("the last of the events", [this] { watcher_.event(Motion::Event::Exit, {}, steady_clock::now()); });
}

void Events::arm() noexcept {
    const auto now = steady_clock::now();
    const auto next = watcher_.next(now);
    if (!next) return timer_.stop();
    // Never early, or it would only wait again.
    timer_.start(std::chrono::ceil<std::chrono::milliseconds>(*next - now));
}

void Events::disconnect(const Connection &connection) noexcept {
    // A source that is gone took its handlers with it.
    const OBSSourceAutoRelease source = obs_weak_source_get_source(connection.source);
    if (!source) return;
    signal_handler_t *handler = obs_source_get_signal_handler(source);
    for (const Signal &s : kSignals)
        if (connection.what & s.what) signal_handler_disconnect(handler, s.name, s.handler, nullptr);
}

void Events::connect(const Wanted &wanted) {
    if (stopped_) return;
    std::map<std::string, unsigned> all;
    std::map<std::string, std::string> parents; // of the filters
    for (const auto &uuid : wanted.audio) all[uuid] |= kAudio;
    for (const auto &uuid : wanted.text) all[uuid] |= kText;
    for (const auto &uuid : wanted.media) all[uuid] |= kMedia;
    for (const auto &uuid : wanted.holders) all[uuid] |= kHolder;
    for (const auto &[source, filter] : wanted.filters) {
        all[filter] |= kFilter;
        parents.emplace(filter, source);
    }
    for (auto it = connections_.begin(); it != connections_.end();) {
        const auto at = all.find(it->first);
        // OBS may give a destroyed source's UUID to one it loads anew.
        const OBSSourceAutoRelease held = obs_weak_source_get_source(it->second.source);
        if (held && !obs_source_removed(held) && at != all.end() && at->second == it->second.what) {
            all.erase(at);
            ++it;
            continue;
        }
        disconnect(it->second);
        it = connections_.erase(it);
    }
    for (const auto &[uuid, what] : all) {
        const auto parent = parents.find(uuid);
        OBSSourceAutoRelease source;
        if (parent == parents.end()) {
            source = sourceOf(uuid);
        } else if (const OBSSourceAutoRelease of = sourceOf(parent->second)) {
            source = filterOf(of, uuid);
        }
        if (!source) continue;
        // Held before anything is connected, so that all of it is disconnected.
        connections_.insert_or_assign(uuid, Connection{obs_source_get_weak_source(source), what});
        signal_handler_t *handler = obs_source_get_signal_handler(source);
        for (const Signal &s : kSignals)
            if (what & s.what) signal_handler_connect(handler, s.name, s.handler, nullptr);
    }
}

std::string Events::program() { return takeUuid(obs_frontend_get_current_scene()); }

std::optional<bool> Events::muted(const std::string &uuid) {
    const OBSSourceAutoRelease source = sourceOf(uuid);
    return source ? std::optional(obs_source_muted(source)) : std::nullopt;
}

std::optional<double> Events::volume(const std::string &uuid) {
    const OBSSourceAutoRelease source = sourceOf(uuid);
    return source ? std::optional<double>(obs_source_get_volume(source)) : std::nullopt;
}

// A text from a file is not read.
std::optional<Watcher::TextNow> Events::text(const std::string &uuid) {
    const OBSSourceAutoRelease source = sourceOf(uuid);
    if (!source) return std::nullopt;
    const OBSDataAutoRelease now = obs_source_get_settings(source);
    if (obs_data_get_bool(now, "read_from_file") || obs_data_get_bool(now, "from_file")) return Watcher::TextNow{true, {}};
    const char *all = obs_data_get_string(now, "text");
    if (!all) return std::nullopt;
    return Watcher::TextNow{false, std::string(all, strnlen(all, kMostText))};
}

std::optional<bool> Events::playing(const std::string &uuid) {
    const OBSSourceAutoRelease source = sourceOf(uuid);
    return source ? std::optional(mediaGoes(source, true)) : std::nullopt;
}

std::optional<bool> Events::enabled(const std::string &uuid, const std::string &filterUuid) {
    const OBSSourceAutoRelease source = sourceOf(uuid);
    if (!source) return std::nullopt;
    const OBSSourceAutoRelease filter = filterOf(source, filterUuid);
    return filter ? std::optional(obs_source_enabled(filter)) : std::nullopt;
}

std::vector<Watcher::ItemNow> Events::items(const std::string &holder) {
    std::vector<Watcher::ItemNow> out;
    const OBSSourceAutoRelease source = sourceOf(holder);
    if (!source) return out;
    for (const OBSSceneItem &item : itemsOf(obs_group_or_scene_from_source(source)))
        out.push_back({obs_sceneitem_get_id(item), uuidOf(obs_sceneitem_get_source(item)), obs_sceneitem_visible(item), whereIs(item)});
    return out;
}

std::optional<ItemPlace> Events::place(const std::string &holder, std::int64_t id, const std::string &source) {
    const Item at(holder, id, source);
    return at.item ? std::optional(whereIs(at.item)) : std::nullopt;
}

void Events::full() { blog(LOG_WARNING, "[charmy-obs] too many changes at once, so some were not told"); }

} // namespace charmy

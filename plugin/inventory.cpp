// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/inventory.h"

#include "plugin/guard.h"

#include <obs-frontend-api.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <set>
#include <tuple>
#include <utility>

namespace charmy {

namespace {

std::atomic<bool> stale{true};
std::atomic<std::uint64_t> marks{0};

void onSignal(void *, calldata_t *) { Watch::mark(); }

constexpr const char *kGlobalSignals[] = {
    "source_create", "source_destroy", "source_remove", "source_rename", "source_filter_add", "source_filter_remove",
};
constexpr const char *kSceneSignals[] = {"item_add", "item_remove", "refresh", "reorder"};

std::string text(const char *s) { return s ? std::string(s) : std::string(); }

using Sources = std::vector<OBSSourceAutoRelease>;
using Canvases = std::vector<OBSCanvasAutoRelease>;

// Walk is what OBS's callbacks add to while it walks a list of its own. OBS is
// C, so nothing may be thrown through it.
template <class T> struct Walk {
    std::vector<T> found;
    bool failed = false;

    template <class F> bool add(F f) noexcept {
        failed = failed || !guarded("reading OBS's lists", [&] { f(found); });
        return !failed;
    }
    // done gives what was found, and notes a failure.
    std::vector<T> done(bool &any) {
        any = any || failed;
        return std::move(found);
    }
};

// The lists OBS walks are locked while it calls these, so they only take a
// reference, and everything is read after.
bool keep(void *to, obs_source_t *source) {
    return static_cast<Walk<OBSSourceAutoRelease> *>(to)->add([&](Sources &found) {
        if (obs_source_removed(source)) return;
        OBSSourceAutoRelease ref = obs_source_get_ref(source);
        if (ref) found.push_back(std::move(ref));
    });
}

bool keepCanvas(void *to, obs_canvas_t *canvas) {
    return static_cast<Walk<OBSCanvasAutoRelease> *>(to)->add([&](Canvases &found) {
        OBSCanvasAutoRelease ref = obs_canvas_get_ref(canvas);
        if (ref) found.push_back(std::move(ref));
    });
}

struct Held {
    std::int64_t id;
    std::string uuid;
};

std::vector<Held> itemsOf(obs_source_t *holder, bool &failed) {
    Walk<Held> walk;
    obs_scene_t *scene = obs_group_or_scene_from_source(holder); // borrowed
    obs_scene_enum_items(
        scene,
        [](obs_scene_t *, obs_sceneitem_t *item, void *to) {
            return static_cast<Walk<Held> *>(to)->add([&](std::vector<Held> &found) {
                if (const obs_source_t *source = obs_sceneitem_get_source(item))
                    found.push_back({obs_sceneitem_get_id(item), text(obs_source_get_uuid(source))});
            });
        },
        &walk);
    return walk.done(failed);
}

std::vector<Inventory::Filter> filtersOf(obs_source_t *source, bool &failed) {
    Walk<Inventory::Filter> walk;
    obs_source_enum_filters(
        source,
        [](obs_source_t *, obs_source_t *filter, void *to) {
            static_cast<Walk<Inventory::Filter> *>(to)->add([&](std::vector<Inventory::Filter> &found) {
                found.push_back({text(obs_source_get_uuid(filter)), text(obs_source_get_name(filter))});
            });
        },
        &walk);
    std::vector<Inventory::Filter> out = walk.done(failed);
    // A filter moved in its list makes no signal here, so its order is not
    // reported.
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return std::tie(a.name, a.uuid) < std::tie(b.name, b.uuid); });
    return out;
}

Inventory::Item describe(obs_source_t *source, bool &failed) {
    Inventory::Item item;
    item.uuid = text(obs_source_get_uuid(source));
    item.name = text(obs_source_get_name(source));
    item.kind = text(obs_source_get_unversioned_id(source));
    if (obs_source_is_scene(source)) item.form = Inventory::Form::Scene;
    else if (obs_source_is_group(source)) item.form = Inventory::Form::Group;
    const std::uint32_t flags = obs_source_get_output_flags(source);
    item.audio = (flags & OBS_SOURCE_AUDIO) != 0;
    item.media = (flags & OBS_SOURCE_CONTROLLABLE_MEDIA) != 0;
    item.filters = filtersOf(source, failed);
    return item;
}

std::vector<std::string> transitionNames() {
    const TransitionList all;
    std::vector<std::string> out;
    for (std::size_t i = 0; i < all.list.sources.num; ++i) out.push_back(text(obs_source_get_name(all.list.sources.array[i])));
    std::sort(out.begin(), out.end()); // OBS gives them in no order
    return out;
}

} // namespace

void Watch::mark() {
    stale.store(true);
    marks.fetch_add(1);
}
bool Watch::take() { return stale.exchange(false); }
bool Watch::marked() { return stale.load(); }
std::uint64_t Watch::generation() { return marks.load(); }

void Watch::start() {
    if (std::exchange(started_, true)) return;
    for (const char *signal : kGlobalSignals) signal_handler_connect(obs_get_signal_handler(), signal, onSignal, nullptr);
}

void Watch::disconnect(obs_weak_source_t *scene) noexcept {
    // A source that is gone took its handlers with it.
    const OBSSourceAutoRelease source = obs_weak_source_get_source(scene);
    if (!source) return;
    signal_handler_t *handler = obs_source_get_signal_handler(source);
    for (const char *signal : kSceneSignals) signal_handler_disconnect(handler, signal, onSignal, nullptr);
}

void Watch::forgetScenes() noexcept {
    for (const auto &[uuid, weak] : scenes_) disconnect(weak);
    scenes_.clear();
}

void Watch::stop() noexcept {
    forgetScenes();
    if (!std::exchange(started_, false)) return;
    for (const char *signal : kGlobalSignals) signal_handler_disconnect(obs_get_signal_handler(), signal, onSignal, nullptr);
}

void Watch::scenes(const std::vector<OBSSourceAutoRelease> &now) {
    std::map<std::string, obs_source_t *> wanted;
    for (obs_source_t *source : now) wanted.emplace(text(obs_source_get_uuid(source)), source);
    for (auto it = scenes_.begin(); it != scenes_.end();) {
        const auto at = wanted.find(it->first);
        // OBS may give a destroyed scene's UUID to one it loads anew.
        if (at != wanted.end() && obs_weak_source_references_source(it->second, at->second)) {
            wanted.erase(at);
            ++it;
            continue;
        }
        disconnect(it->second);
        it = scenes_.erase(it);
    }
    for (const auto &[uuid, source] : wanted) {
        scenes_.emplace(uuid, obs_source_get_weak_source(source)); // before anything is connected
        signal_handler_t *handler = obs_source_get_signal_handler(source);
        for (const char *signal : kSceneSignals) signal_handler_connect(handler, signal, onSignal, nullptr);
    }
}

std::optional<Inventory> collect(const std::string &collection, Watch &watch) {
    Inventory out;
    out.collection = collection;
    bool failed = false;

    const OBSCanvasAutoRelease main = obs_get_main_canvas();
    Walk<OBSSourceAutoRelease> mainWalk, allWalk;
    obs_canvas_enum_scenes(main, keep, &mainWalk);
    obs_enum_sources(keep, &allWalk); // inputs, and the groups of every canvas
    Sources first = mainWalk.done(failed), others = allWalk.done(failed);

    std::set<std::string> seen;
    Sources holders, inputs, away; // the main canvas's scenes and groups, then the rest
    const auto add = [&](Sources &to, OBSSourceAutoRelease &source) {
        if (seen.insert(text(obs_source_get_uuid(source))).second) to.push_back(std::move(source));
    };
    for (OBSSourceAutoRelease &source : first) add(holders, source);
    for (OBSSourceAutoRelease &source : others) {
        if (!obs_source_is_group(source)) continue;
        const OBSCanvasAutoRelease canvas = obs_source_get_canvas(source);
        add(canvas.Get() == main.Get() ? holders : away, source);
    }
    // Connected before anything is read, so no change is missed.
    watch.scenes(holders);

    std::map<std::string, std::vector<Inventory::Place>> places;
    for (obs_source_t *holder : holders)
        for (Held &held : itemsOf(holder, failed)) places[held.uuid].push_back({text(obs_source_get_uuid(holder)), held.id});

    Walk<OBSCanvasAutoRelease> canvasWalk;
    obs_enum_canvases(keepCanvas, &canvasWalk);
    const Canvases canvases = canvasWalk.done(failed);
    for (obs_canvas_t *canvas : canvases) {
        if (canvas == main.Get()) continue;
        Walk<OBSSourceAutoRelease> walk;
        obs_canvas_enum_scenes(canvas, keep, &walk);
        for (OBSSourceAutoRelease &scene : walk.done(failed)) add(away, scene);
    }
    std::set<std::string> elsewhere; // held in another canvas
    for (obs_source_t *holder : away)
        for (Held &held : itemsOf(holder, failed)) elsewhere.insert(std::move(held.uuid));

    for (OBSSourceAutoRelease &source : others) {
        if (!source || obs_source_is_group(source)) continue;
        const std::string uuid = text(obs_source_get_uuid(source));
        if (places.contains(uuid) || !elsewhere.contains(uuid)) add(inputs, source);
    }

    for (const Sources *list : {&holders, &inputs})
        for (obs_source_t *source : *list) {
            Inventory::Item item = describe(source, failed);
            if (const auto in = places.find(item.uuid); in != places.end()) item.in = std::move(in->second);
            out.items.push_back(std::move(item));
        }
    out.transitions = transitionNames();
    if (failed) return std::nullopt;
    return out;
}

} // namespace charmy

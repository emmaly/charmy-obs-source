// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/sources.h"

#include "core/run.h"
#include "plugin/guard.h"

#include <obs.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace charmy {

namespace {

using wire::Code;

bool is(const obs_source_t *source, std::string_view uuid) {
    const char *own = source ? obs_source_get_uuid(source) : nullptr;
    return own && uuid == own;
}

} // namespace

OBSSourceAutoRelease filterOf(obs_source_t *source, const std::string &uuid) {
    struct Walk {
        const std::string &uuid;
        OBSSourceAutoRelease found;
    } walk{uuid, nullptr};
    obs_source_enum_filters(
        source,
        [](obs_source_t *, obs_source_t *filter, void *to) {
            Walk &w = *static_cast<Walk *>(to);
            if (!w.found && is(filter, w.uuid)) w.found = obs_source_get_ref(filter);
        },
        &walk);
    return std::move(walk.found);
}

OBSSourceAutoRelease sourceOf(const std::string &uuid) {
    OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.c_str());
    if (source && obs_source_removed(source)) return nullptr;
    return source;
}

// OBS is C, so nothing may be thrown through its walk.
std::vector<OBSSceneItem> itemsOf(obs_scene_t *holder) {
    struct Walk {
        std::vector<OBSSceneItem> found;
        bool ok = true;
    } walk;
    obs_scene_enum_items(
        holder,
        [](obs_scene_t *, obs_sceneitem_t *item, void *to) {
            Walk &w = *static_cast<Walk *>(to);
            w.ok = w.ok && guarded("reading a scene", [&] { w.found.emplace_back(item); });
            return w.ok;
        },
        &walk);
    if (!walk.ok) walk.found.clear();
    return std::move(walk.found);
}

Item::Item(const Place &place) : Item(place->item ? place->holder : std::string(), place->item.value_or(0), place->source) {}

Item::Item(const std::string &holderUuid, std::int64_t id, const std::string &source) : holder(sourceOf(holderUuid)) {
    if (!holder) return;
    // The walk holds the scene's locks, so the item cannot go before it is held.
    // OBS's own search by ID gives one that can. Nothing here throws, and no
    // other item is held, so none is let go under the locks.
    struct Walk {
        const std::string &source;
        const std::int64_t id;
        OBSSceneItem &found;
    } walk{source, id, item};
    obs_scene_enum_items(
        obs_group_or_scene_from_source(holder), // borrowed
        [](obs_scene_t *, obs_sceneitem_t *at, void *to) {
            Walk &w = *static_cast<Walk *>(to);
            if (obs_sceneitem_get_id(at) != w.id) return true;
            if (is(obs_sceneitem_get_source(at), w.source)) w.found = at;
            return false; // an ID is one item's
        },
        &walk);
}

std::optional<Code> setShown(const Place &place, std::optional<bool> shown) {
    const Item at(place);
    if (!at.item) return Code::NotFound;
    const bool now = obs_sceneitem_visible(at.item), wanted = shown.value_or(!now);
    if (now == wanted) return std::nullopt;
    obs_sceneitem_set_visible(at.item, wanted);
    return std::nullopt;
}

std::optional<Code> setLocked(const Place &place, bool locked) {
    const Item at(place);
    if (!at.item) return Code::NotFound;
    obs_sceneitem_set_locked(at.item, locked);
    return std::nullopt;
}

std::optional<Code> moveInOrder(const Place &place) {
    const Item at(place);
    if (!at.item) return Code::NotFound;
    if (place->op == Operation::OrderAbove || place->op == Operation::OrderBelow) {
        std::vector<std::int64_t> ids;
        for (const OBSSceneItem &i : itemsOf(obs_group_or_scene_from_source(at.holder))) ids.push_back(obs_sceneitem_get_id(i));
        const auto to = orderPosition(ids, *place->item, place->otherItem.value_or(0), place->op == Operation::OrderAbove);
        if (!to) return Code::NotFound;
        obs_sceneitem_set_order_position(at.item, *to);
    } else if (place->op == Operation::OrderTop) {
        obs_sceneitem_set_order(at.item, OBS_ORDER_MOVE_TOP);
    } else if (place->op == Operation::OrderBottom) {
        obs_sceneitem_set_order(at.item, OBS_ORDER_MOVE_BOTTOM);
    } else if (place->op == Operation::OrderUp) {
        obs_sceneitem_set_order(at.item, OBS_ORDER_MOVE_UP);
    } else if (place->op == Operation::OrderDown) {
        obs_sceneitem_set_order(at.item, OBS_ORDER_MOVE_DOWN);
    } else {
        return Code::Unsupported;
    }
    return std::nullopt;
}

std::optional<Code> setText(const Place &place) {
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return Code::NotFound;
    const OBSDataAutoRelease now = obs_source_get_settings(source);
    // text_gdiplus's and text_ft2_source's. A file would replace the text.
    if (obs_data_get_bool(now, "read_from_file") || obs_data_get_bool(now, "from_file")) return Code::BadValue;
    const OBSDataAutoRelease only = obs_data_create();
    obs_data_set_string(only, "text", place->text.c_str());
    obs_source_update(source, only);
    return std::nullopt;
}

std::optional<Code> setMuted(const Place &place, std::optional<bool> muted) {
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return Code::NotFound;
    const bool now = obs_source_muted(source), wanted = muted.value_or(!now);
    if (now != wanted) obs_source_set_muted(source, wanted);
    return std::nullopt;
}

std::optional<Code> setFilter(const Place &place, std::optional<bool> on) {
    const OBSSourceAutoRelease source = sourceOf(place->source);
    const OBSSourceAutoRelease filter = source ? filterOf(source, place->filter) : OBSSourceAutoRelease();
    if (!filter) return Code::NotFound;
    const bool now = obs_source_enabled(filter), wanted = on.value_or(!now);
    if (now != wanted) obs_source_set_enabled(filter, wanted);
    return std::nullopt;
}

namespace {

bool mediaGoes(obs_media_state state, bool orPaused) {
    return state == OBS_MEDIA_STATE_PLAYING || state == OBS_MEDIA_STATE_OPENING || state == OBS_MEDIA_STATE_BUFFERING ||
           (orPaused && state == OBS_MEDIA_STATE_PAUSED);
}

} // namespace

bool mediaGoes(obs_source_t *source, bool orPaused) { return mediaGoes(obs_source_media_get_state(source), orPaused); }

// As OBS's own media controls do it: what has stopped or ended plays from its
// start, and only what plays is paused.
std::optional<Code> controlMedia(const Place &place) {
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return Code::NotFound;
    const obs_media_state state = obs_source_media_get_state(source);
    const bool going = mediaGoes(state, false);
    if (place->op == Operation::MediaPlay) {
        if (state == OBS_MEDIA_STATE_PAUSED) obs_source_media_play_pause(source, false);
        else if (!going) obs_source_media_restart(source);
    } else if (place->op == Operation::MediaPause) {
        if (going) obs_source_media_play_pause(source, true);
    } else if (place->op == Operation::MediaStop) {
        obs_source_media_stop(source);
    } else if (place->op == Operation::MediaRestart) {
        obs_source_media_restart(source);
    } else {
        return Code::Unsupported;
    }
    return std::nullopt;
}

// The browser source's own "Refresh cache of current page" button.
std::optional<Code> refreshBrowser(const Place &place) {
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return Code::NotFound;
    // OBSProperties of obs.hpp is newer than OBS 31.1.
    const std::unique_ptr<obs_properties_t, decltype(&obs_properties_destroy)> all(obs_source_properties(source), obs_properties_destroy);
    obs_property_t *button = all ? obs_properties_get(all.get(), "refreshnocache") : nullptr;
    if (!button || obs_property_get_type(button) != OBS_PROPERTY_BUTTON) return Code::Failed;
    obs_property_button_clicked(button, source.Get());
    return std::nullopt;
}

} // namespace charmy

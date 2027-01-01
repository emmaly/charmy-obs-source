// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/watchstate.h"

#include "core/event.h"

#include <algorithm>
#include <cmath>

namespace charmy {

namespace {

// hold puts the value in, and gives the one that was held when it is another.
template <class K, class V> std::optional<V> hold(std::map<K, V> &all, const K &key, V value) {
    const auto it = all.find(key);
    if (it == all.end()) {
        if (all.size() < WatchState::kMost) all.emplace(key, std::move(value));
        return std::nullopt;
    }
    if (it->second == value) return std::nullopt;
    return std::exchange(it->second, std::move(value));
}

// holdItem also takes an item that is now another source's as a baseline: OBS
// may give an ID again.
template <class K, class V> std::optional<V> holdItem(std::map<K, V> &all, const K &key, V value) {
    const std::string source = value.source;
    auto before = hold(all, key, std::move(value));
    if (before && before->source != source) return std::nullopt;
    return before;
}

} // namespace

std::optional<std::string> WatchState::scene(const std::string &uuid) {
    if (!scene_) {
        scene_ = uuid;
        return std::nullopt;
    }
    if (*scene_ == uuid) return std::nullopt;
    return std::exchange(*scene_, uuid);
}

bool WatchState::mute(const std::string &source, bool muted) { return hold(mute_, source, muted).has_value(); }

std::optional<double> WatchState::volume(const std::string &source, double percent) {
    if (!std::isfinite(percent)) return std::nullopt;
    return hold(volume_, source, percent);
}

std::optional<std::string> WatchState::text(const std::string &source, std::string_view text) {
    return hold(text_, source, eventText(text));
}

bool WatchState::shown(const std::string &holder, std::int64_t item, const std::string &source, bool shown) {
    return holdItem(shown_, Item(holder, item), Of<bool>{source, shown}).has_value();
}

std::optional<ItemPlace> WatchState::place(const std::string &holder, std::int64_t item, const std::string &source,
                                           const ItemPlace &place) {
    if (!std::all_of(place.begin(), place.end(), [](double v) { return std::isfinite(v); })) return std::nullopt;
    const auto before = holdItem(place_, Item(holder, item), Of<ItemPlace>{source, place});
    return before ? std::optional(before->value) : std::nullopt;
}

std::optional<std::vector<std::string>> WatchState::order(const std::string &holder, std::vector<std::string> sources) {
    return hold(order_, holder, std::move(sources));
}

bool WatchState::filter(const std::string &source, const std::string &filter, bool enabled) {
    return hold(filter_, std::pair(source, filter), enabled).has_value();
}

bool WatchState::mediaStarted(const std::string &source) {
    const bool held = media_.contains(source);
    media(source, true);
    return held;
}

bool WatchState::mediaEnded(const std::string &source) { return hold(media_, source, false).has_value(); }

void WatchState::media(const std::string &source, bool playing) { hold(media_, source, playing); }

void WatchState::baseline() { *this = WatchState(); }

void WatchState::forget(const std::string &uuid, Row row) {
    const auto ofItem = [&](const auto &e) { return e.second.source == uuid; };
    switch (row) {
    case Row::SeeScenes:
        if (scene_ == uuid) scene_ = "";
        return;
    case Row::SeeSources:
        std::erase_if(shown_, ofItem);
        std::erase_if(place_, ofItem);
        for (auto &[holder, sources] : order_) std::erase(sources, uuid);
        return;
    case Row::SeeAudio:
        mute_.erase(uuid);
        volume_.erase(uuid);
        return;
    case Row::SeeText: text_.erase(uuid); return;
    case Row::SeeFilters: std::erase_if(filter_, [&](const auto &e) { return e.first.first == uuid; }); return;
    case Row::SeeMedia: media_.erase(uuid); return;
    default: return; // the outputs hold nothing, and a Change row is not about what is seen
    }
}

void WatchState::keep(const std::set<std::string> &uuids) {
    const auto gone = [&](const auto &e) { return !uuids.contains(e.first); };
    const auto placeGone = [&](const auto &e) { return !uuids.contains(e.first.first) || !uuids.contains(e.second.source); };
    std::erase_if(mute_, gone);
    std::erase_if(volume_, gone);
    std::erase_if(text_, gone);
    std::erase_if(shown_, placeGone);
    std::erase_if(place_, placeGone);
    std::erase_if(order_, gone);
    std::erase_if(filter_, [&](const auto &e) { return !uuids.contains(e.first.first); });
    std::erase_if(media_, gone);
}

void WatchState::keepOnly(const std::set<Item> &places, const std::set<std::pair<std::string, std::string>> &filters) {
    const auto gone = [&](const auto &e) { return !places.contains(e.first); };
    std::erase_if(shown_, gone);
    std::erase_if(place_, gone);
    std::erase_if(filter_, [&](const auto &e) { return !filters.contains(e.first); });
}

} // namespace charmy

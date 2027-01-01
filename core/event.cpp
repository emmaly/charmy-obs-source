// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/event.h"

#include "core/command.h"
#include "core/json.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace charmy {

namespace {

constexpr std::array<std::string_view, kEventKindCount> kEventKeys{
    "scene_changed", "source_shown", "source_hidden", "muted", "unmuted", "volume_changed", "text_changed", "moved",
    "order_changed", "filter_enabled", "filter_disabled", "media_started", "media_ended", "stream_started", "stream_stopped",
    "recording_started", "recording_stopped", "recording_paused", "recording_resumed", "replay_saved",
    "virtualcam_started", "virtualcam_stopped", "studio_enabled", "studio_disabled",
};
static_assert(!kEventKeys.back().empty(), "every EventKind needs a key");

constexpr double kMaxVolume = 100;
constexpr double kMaxPlace = 1'000'000;

// lineBreaks makes U+2028 and U+2029 line breaks.
std::string lineBreaks(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const std::string_view three = s.substr(i, 3);
        if (three == "\xE2\x80\xA8" || three == "\xE2\x80\xA9") {
            out += '\n';
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

// bidi holds for one well-formed sequence that is a bidirectional control:
// U+061C, U+200E, U+200F, U+202A to U+202E, or U+2066 to U+2069.
bool bidi(std::string_view s) {
    if (s.size() == 2) return s == "\xD8\x9C";
    if (s.size() != 3 || s[0] != '\xE2') return false;
    const auto last = static_cast<unsigned char>(s[2]);
    if (s[1] == '\x80') return last == 0x8E || last == 0x8F || (last >= 0xAA && last <= 0xAE);
    return s[1] == '\x81' && last >= 0xA6 && last <= 0xA9;
}

void addName(json::Object &o, const char *key, const std::string &name) {
    if (std::string clean = wire::cleanName(name); !clean.empty()) o.push_back({key, std::move(clean)});
}

bool addNumber(json::Object &o, const char *key, std::optional<double> v, double low, double high) {
    if (!v || !std::isfinite(*v)) return false;
    o.push_back({key, static_cast<std::int64_t>(std::round(std::clamp(*v, low, high)))});
    return true;
}

// Gate is the permissions, the inventory, and the collection that an item's
// event is checked against.
struct Gate {
    const Permissions &live;
    const ResolvedInventory &inventory;
    const std::string &collection;

    // item is the item when the row is about it and allows it, or null.
    const InventoryItem *item(Row row, const std::string &uuid) const {
        const InventoryItem *found = inventory.find(uuid);
        return found && fits(row, *found) && live.allowed(collection, row, uuid) ? found : nullptr;
    }

    // allowedIn leaves the sources that See sources allows and the holder holds.
    std::vector<std::string> allowedIn(const std::string &holder, const std::vector<std::string> &sources) const {
        std::vector<std::string> out;
        for (const std::string &uuid : sources) {
            const InventoryItem *found = item(Row::SeeSources, uuid);
            if (found && std::any_of((*found)->in.begin(), (*found)->in.end(),
                                     [&](const Inventory::Place &p) { return p.sceneUuid == holder; }))
                out.push_back(uuid);
        }
        return out;
    }
};

// fill puts in what the kind says of its item, or gives false for nothing to
// tell. With no default, the build fails when a kind is missing here.
bool fill(const Seen &seen, const Gate &gate, wire::Event &out) {
    json::Object &values = out.values;
    if (seen.kind == EventKind::OrderChanged) {
        // The row is about the sources in it, and their grant tells its name.
        const InventoryItem *holder = gate.inventory.find(seen.source);
        if (!holder || (*holder)->form == Inventory::Form::Source) return false;
        if (!orderTold(gate.allowedIn(seen.source, seen.before), gate.allowedIn(seen.source, seen.after))) return false;
        addName(values, "scene", (*holder)->name);
        return true;
    }

    const InventoryItem *item = gate.item(rowFor(seen.kind), seen.source);
    if (!item) return false;
    const Inventory::Item &source = **item;
    addName(values, seen.kind == EventKind::SceneChanged ? "scene" : "source", source.name);
    switch (seen.kind) {
    case EventKind::SceneChanged:
        if (const InventoryItem *from = gate.item(Row::SeeScenes, seen.from)) {
            out.fromUuid = seen.from;
            addName(values, "from_scene", (*from)->name);
        }
        return true;
    case EventKind::SourceShown:
    case EventKind::SourceHidden:
    case EventKind::Moved: {
        const InventoryItem *holder = gate.inventory.find(seen.holder);
        const bool there = std::any_of(source.in.begin(), source.in.end(), [&](const Inventory::Place &p) {
            return p.sceneUuid == seen.holder && p.itemId == seen.item;
        });
        if (!holder || !there) return false;
        out.sceneUuid = seen.holder;
        addName(values, "scene", (*holder)->name);
        return seen.kind != EventKind::Moved || (addNumber(values, "x", seen.x, -kMaxPlace, kMaxPlace) &&
                                                 addNumber(values, "y", seen.y, -kMaxPlace, kMaxPlace));
    }
    case EventKind::VolumeChanged:
        if (!addNumber(values, "volume", seen.volume, 0, kMaxVolume) || !addNumber(values, "previous", seen.previousVolume, 0, kMaxVolume))
            return false;
        return values[values.size() - 1].value.integer() != values[values.size() - 2].value.integer();
    case EventKind::TextChanged: {
        std::string text = eventText(seen.text), previous = eventText(seen.previous);
        if (text == previous) return false;
        values.push_back({"text", std::move(text)});
        values.push_back({"previous", std::move(previous)});
        return true;
    }
    case EventKind::FilterEnabled:
    case EventKind::FilterDisabled: {
        const auto is = [&](const Inventory::Filter &f) { return f.uuid == seen.filter; };
        if (!wire::usableId(seen.filter) || std::count_if(source.filters.begin(), source.filters.end(), is) != 1) return false;
        addName(values, "filter", std::find_if(source.filters.begin(), source.filters.end(), is)->name);
        return true;
    }
    case EventKind::Muted:
    case EventKind::Unmuted:
    case EventKind::MediaStarted:
    case EventKind::MediaEnded: return true;
    case EventKind::OrderChanged:
    case EventKind::StreamStarted:
    case EventKind::StreamStopped:
    case EventKind::RecordingStarted:
    case EventKind::RecordingStopped:
    case EventKind::RecordingPaused:
    case EventKind::RecordingResumed:
    case EventKind::ReplaySaved:
    case EventKind::VirtualCamStarted:
    case EventKind::VirtualCamStopped:
    case EventKind::StudioEnabled:
    case EventKind::StudioDisabled:
    case EventKind::Count: return false;
    }
    return false;
}

} // namespace

std::string_view key(EventKind kind) {
    const auto i = static_cast<std::size_t>(kind);
    return i < kEventKindCount ? kEventKeys[i] : std::string_view();
}

std::string eventText(std::string_view s) {
    // All of it is cleaned, and then cut, but from its start, and only as much as
    // it takes. A character that the window cuts is not UTF-8, so it is left out.
    for (std::size_t window = 16 * 1024;; window *= 2) {
        const std::string clean = cleanText(lineBreaks(s.substr(0, window)));
        std::string out;
        std::size_t kept = 0;
        for (std::size_t i = 0; i < clean.size() && kept < kMaxText;) {
            const std::size_t n = std::max(json::utf8Length(clean, i), std::size_t{1}); // clean is UTF-8, so never 0
            const std::string_view one = std::string_view(clean).substr(i, n);
            if (!bidi(one)) {
                out += one;
                ++kept;
            }
            i += n;
        }
        if (kept == kMaxText || window >= s.size()) return out;
    }
}

std::vector<std::string> supportedEvents() { return {kEventKeys.begin(), kEventKeys.end()}; }

std::optional<wire::Event> tellable(const Seen &seen, const Permissions &live, const ResolvedInventory &inventory,
                                    const std::string &collection) {
    const Row row = rowFor(seen.kind);
    if (!validRow(row) || live.paused() || !live.bound()) return std::nullopt;
    // Without its cause a change would be taken for the streamer's.
    if (!seen.cause.empty() && !wire::usableId(seen.cause)) return std::nullopt;
    wire::Event out;
    out.kind = key(seen.kind);
    out.cause = seen.cause;
    if (!itemised(row)) {
        if (!live.allowed({}, row, {})) return std::nullopt;
        return out;
    }
    const Gate gate{live, inventory, collection};
    if (!isOf(inventory, live, collection)) return std::nullopt;
    out.collection = collection;
    out.uuid = seen.source;
    if (!fill(seen, gate, out)) return std::nullopt;
    return out;
}

bool orderTold(const std::vector<std::string> &before, const std::vector<std::string> &after) {
    std::map<std::string_view, std::pair<std::size_t, std::size_t>> times;
    for (const std::string &uuid : before) ++times[uuid].first;
    for (const std::string &uuid : after) ++times[uuid].second;
    const auto kept = [&](const std::vector<std::string> &list) {
        std::vector<std::string_view> out;
        for (const std::string &uuid : list)
            if (const auto &[was, is] = times[uuid]; was == is) out.push_back(uuid);
        return out;
    };
    return kept(before) != kept(after);
}

} // namespace charmy

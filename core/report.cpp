// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/report.h"

#include "core/json.h"
#include "core/wire.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace charmy {

namespace {

using Item = Inventory::Item;
using Form = Inventory::Form;
using Holders = std::map<std::string_view, std::string>; // cleaned names of scenes and groups, by UUID

constexpr bool isFilterRow(Row r) { return r == Row::SeeFilters || r == Row::Filters; }
constexpr bool isSceneRow(Row r) { return r == Row::SeeScenes || r == Row::SwitchScenes; }


std::string_view choiceKey(Choice c) {
    switch (c) {
    case Choice::Off: return "off";
    case Choice::Chosen: return "chosen";
    case Choice::All: return "all";
    }
    return "off";
}

// places is every holder of the item, which the scene rows alone do not tell.
json::Array places(const Item &item, const std::vector<Row> &rows, const Holders &holders) {
    std::vector<std::tuple<std::string_view, std::string_view, std::int64_t>> found; // name, UUID, item ID
    if (!std::all_of(rows.begin(), rows.end(), isSceneRow))
        for (const Inventory::Place &p : item.in)
            if (const auto holder = holders.find(p.sceneUuid); holder != holders.end())
                found.emplace_back(holder->second, p.sceneUuid, p.itemId);
    std::sort(found.begin(), found.end());
    if (found.size() > wire::kMaxPlaces) found.resize(wire::kMaxPlaces);
    json::Array out;
    for (const auto &[name, uuid, id] : found) {
        json::Object place;
        place.push_back({"scene_uuid", std::string(uuid)});
        if (!name.empty()) place.push_back({"scene", std::string(name)});
        place.push_back({"item_id", id});
        out.emplace_back(std::move(place));
    }
    return out;
}

json::Array filters(const Item &item) {
    json::Array out;
    for (const Inventory::Filter &f : item.filters) {
        if (!wire::usableId(f.uuid) || out.size() == wire::kMaxFilters) continue;
        json::Object filter;
        filter.push_back({"uuid", f.uuid});
        filter.push_back({"name", wire::cleanName(f.name)});
        out.emplace_back(std::move(filter));
    }
    return out;
}

// Candidate is an item at least one row allows.
struct Candidate {
    const Item *item;
    std::string name; // cleaned
    std::vector<Row> rows;
};

json::Value itemValue(const Candidate &c, const Holders &holders) {
    json::Object out;
    out.push_back({"uuid", c.item->uuid});
    out.push_back({"name", c.name});
    if (std::string kind = wire::cleanName(c.item->kind); !kind.empty()) out.push_back({"kind", std::move(kind)});
    json::Array rows;
    for (const Row r : c.rows) rows.emplace_back(std::string(key(r)));
    out.push_back({"rows", std::move(rows)});
    if (json::Array in = places(*c.item, c.rows, holders); !in.empty()) out.push_back({"in", std::move(in)});
    if (std::any_of(c.rows.begin(), c.rows.end(), isFilterRow))
        if (json::Array f = filters(*c.item); !f.empty()) out.push_back({"filters", std::move(f)});
    return out;
}

} // namespace

ResolvedInventory resolve(Inventory inventory) {
    std::map<std::string, std::size_t> seen;
    for (const Item &item : inventory.items) ++seen[item.uuid];
    std::erase_if(inventory.items, [&](const Item &item) { return !wire::usableId(item.uuid) || seen[item.uuid] > 1; });

    std::set<std::string> holders;
    for (const Item &item : inventory.items)
        if (item.form != Form::Source) holders.insert(item.uuid);

    static std::atomic<std::uint64_t> last{0};
    ResolvedInventory out;
    out.id_ = ++last;
    out.collection_ = std::move(inventory.collection);
    out.transitions_ = std::move(inventory.transitions);
    for (Item &item : inventory.items) {
        std::erase_if(item.in, [&](const Inventory::Place &p) { return p.sceneUuid == item.uuid || !holders.contains(p.sceneUuid); });
        out.items_.push_back(InventoryItem(std::move(item)));
    }
    return out;
}

const InventoryItem *ResolvedInventory::find(std::string_view uuid) const {
    const auto it = std::find_if(items_.begin(), items_.end(), [&](const InventoryItem &item) { return item->uuid == uuid; });
    return it == items_.end() ? nullptr : &*it;
}

bool fits(Row row, const InventoryItem &resolved) {
    const Item &item = *resolved;
    const bool scene = item.form == Form::Scene, source = item.form == Form::Source;
    switch (row) {
    case Row::SeeScenes:
    case Row::SwitchScenes: return scene;
    case Row::SeeSources:
    case Row::SeeFilters:
    case Row::Show:
    case Row::Transform:
    case Row::Order:
    case Row::Lock:
    case Row::Filters: return !scene || !item.in.empty(); // resolve kept only real holders
    case Row::SeeAudio:
    case Row::Audio: return !scene && item.audio;
    case Row::SeeText:
    case Row::Text: return source && (item.kind == "text_gdiplus" || item.kind == "text_ft2_source");
    case Row::SeeMedia:
    case Row::Media: return !scene && item.media;
    case Row::Refresh: return source && item.kind == "browser_source";
    case Row::SeeOutputs:
    case Row::Studio:
    case Row::Record:
    case Row::Replay:
    case Row::VirtualCam:
    case Row::StreamStart:
    case Row::StreamStop:
    case Row::Count: return false;
    }
    return false;
}

std::optional<std::string> buildReport(const ResolvedInventory &inventory, const Permissions &permissions, const std::string &coll) {
    if (permissions.paused() || !permissions.bound()) return std::nullopt;
    const std::string *known = permissions.collectionName(coll);
    if (!known || *known != inventory.collection()) return std::nullopt;

    Holders holders;
    for (const InventoryItem &item : inventory.items())
        if (item->form != Form::Source) holders.emplace(item->uuid, wire::cleanName(item->name));

    std::vector<Candidate> candidates;
    for (const InventoryItem &item : inventory.items()) {
        Candidate c{&*item, {}, {}};
        for (std::size_t i = 0; i < kRowCount; ++i) {
            const Row row = static_cast<Row>(i);
            if (itemised(row) && fits(row, item) && permissions.allowed(coll, row, item->uuid)) c.rows.push_back(row);
        }
        if (c.rows.empty()) continue;
        c.name = wire::cleanName(item->name);
        candidates.push_back(std::move(c));
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        return std::tie(a.name, a.item->uuid) < std::tie(b.name, b.item->uuid);
    });

    const auto switches = [](const Candidate &c) { return std::find(c.rows.begin(), c.rows.end(), Row::SwitchScenes) != c.rows.end(); };
    json::Array transitions;
    std::set<std::string_view> given;
    if (std::any_of(candidates.begin(), candidates.end(), switches))
        for (const std::string &t : inventory.transitions())
            if (transitions.size() < wire::kMaxTransitions && given.insert(t).second) transitions.emplace_back(wire::cleanName(t));

    std::array<json::Array, kRowCount> chosen; // UUIDs of reported items, by row
    json::Array items;
    const auto frame = [&](std::size_t dropped) {
        json::Object collection;
        collection.push_back({"id", coll});
        if (std::string name = wire::cleanName(inventory.collection()); !name.empty()) collection.push_back({"name", std::move(name)});
        json::Array rows;
        for (std::size_t i = 0; i < kRowCount; ++i) {
            const Row row = static_cast<Row>(i);
            json::Object out;
            out.push_back({"key", std::string(key(row))});
            out.push_back({"choice", std::string(choiceKey(permissions.choice(coll, row)))});
            if (!chosen[i].empty()) out.push_back({"items", chosen[i]});
            rows.emplace_back(std::move(out));
        }
        json::Object report;
        report.push_back({"collection", std::move(collection)});
        report.push_back({"rows", std::move(rows)});
        if (!items.empty()) report.push_back({"items", items});
        if (!transitions.empty()) report.push_back({"transitions", transitions});
        if (dropped > 0) report.push_back({"dropped", static_cast<std::int64_t>(std::min(dropped, wire::kMaxDropped))});
        json::Object root;
        root.push_back({"type", "report"});
        root.push_back({"report", std::move(report)});
        return json::write(root);
    };

    // size is the most the frame can come to: everything but the items, then
    // each item and its place in the Chosen lists. The limits above keep the
    // first part well under a frame.
    constexpr std::string_view list = R"(,"items":[])";
    const std::size_t base = frame(wire::kMaxDropped).size() + list.size() * (kRowCount + 1);
    std::size_t size = base;
    std::size_t kept = 0;
    bool switching = false; // an item in the report can be switched to
    for (const Candidate &c : candidates) {
        if (kept == wire::kMaxItems) break;
        json::Value item = itemValue(c, holders);
        const std::size_t quoted = json::write(c.item->uuid).size() + 1;
        std::size_t cost = json::write(item).size() + 1;
        for (const Row row : c.rows)
            if (permissions.choice(coll, row) == Choice::Chosen) cost += quoted;
        if (base + cost > wire::kMaxFrame) continue; // too big on its own, so it must not hide the rest
        if (size + cost > wire::kMaxFrame) break;
        size += cost;
        for (const Row row : c.rows)
            if (permissions.choice(coll, row) == Choice::Chosen) chosen[static_cast<std::size_t>(row)].emplace_back(c.item->uuid);
        items.push_back(std::move(item));
        switching = switching || switches(c);
        ++kept;
    }
    if (!switching) transitions.clear();
    return frame(candidates.size() - kept);
}

} // namespace charmy

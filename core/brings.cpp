// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/brings.h"

#include <set>
#include <utility>

namespace charmy {

namespace {

using Form = Inventory::Form;

struct Brings {
    const ResolvedInventory *inventory;
    const std::string &id;
    const MonotonicTime now;
    std::vector<Expected> out;

    void add(EventKind kind, std::string source, MonotonicTime until, std::optional<std::string> value = {}) {
        out.push_back({kind, std::move(source), {}, std::move(value), id, until, 0, now});
    }

    // media is of a source, or of all that a scene or group holds, however deep.
    void media(EventKind kind, const std::string &root, MonotonicTime until) {
        if (!inventory) return;
        std::set<std::string> in{root};
        std::vector<std::string> level{root};
        std::size_t found = 0;
        Expected rest{kind, {}, {}, std::nullopt, id, until, 0, now, true}; // past the most, one for all
        while (!level.empty()) {
            const std::set<std::string> holders(level.begin(), level.end());
            level.clear();
            for (const InventoryItem &item : inventory->items()) {
                bool at = item->uuid == root && item->form == Form::Source;
                for (const auto &place : item->in) at = at || (holders.contains(place.sceneUuid) && in.insert(item->uuid).second);
                if (!at) continue;
                if (item->form != Form::Source) level.push_back(item->uuid);
                if (!item->media) continue;
                if (found++ < kMostMedia) add(kind, item->uuid, until);
                else rest.among.push_back(item->uuid);
            }
        }
        // Only a start is found by its source among others: an end of those is
        // the clip's.
        if (!rest.among.empty() && kind == EventKind::MediaStarted) out.push_back(std::move(rest));
    }

    // group is for a change in a group, which then moves its children so that
    // the first is at its edge, and itself the other way.
    void group(const std::string &holder, MonotonicTime until) {
        const InventoryItem *found = inventory ? inventory->find(holder) : nullptr;
        if (!found || (*found)->form != Form::Group) return;
        out.push_back({EventKind::Moved, {}, holder, std::nullopt, id, until, 0, now, true});
        out.push_back({EventKind::Moved, holder, {}, std::nullopt, id, until, 0, now, true});
    }
};

} // namespace

std::vector<Expected> bringsOf(const Command &c, const ResolvedInventory *inventory, const std::string &id, MonotonicTime now,
                               MonotonicTime scene) {
    Brings b{inventory, id, now, {}};
    const MonotonicTime soon = now + kExpectSoon;
    for (const EventKind kind : outputKinds(c.op)) b.add(kind, {}, now + kExpectOutput);
    // A start that fails stops what OBS started with it, and tells of no start.
    if (c.op == Operation::StreamStart)
        for (const EventKind kind : outputKinds(Operation::StreamStop)) {
            b.add(kind, {}, now + kExpectOutput);
            b.out.back().failed = true;
        }
    switch (c.op) {
    case Operation::SwitchScene:
    case Operation::Transition:
        b.media(EventKind::MediaStarted, c.source, soon); // as the transition begins
        b.add(EventKind::SceneChanged, c.source, scene);
        break;
    case Operation::Show:
    case Operation::Hide:
    case Operation::ToggleShow:
        if (c.op != Operation::Hide) b.media(EventKind::MediaStarted, c.source, soon);
        if (c.op != Operation::Show) b.media(EventKind::MediaEnded, c.source, soon);
        for (const EventKind kind : {EventKind::SourceShown, EventKind::SourceHidden})
            if (c.op == Operation::ToggleShow || (kind == EventKind::SourceShown) == (c.op == Operation::Show))
                b.out.push_back({kind, c.source, c.holder, std::nullopt, id, soon, c.item.value_or(0), now});
        break;
    // These come inside the call, with its scope. They are expected too, for when
    // their signals are lost on the way.
    case Operation::Mute:
    case Operation::Unmute:
    case Operation::ToggleMute:
        if (c.op != Operation::Unmute) b.add(EventKind::Muted, c.source, soon);
        if (c.op != Operation::Mute) b.add(EventKind::Unmuted, c.source, soon);
        break;
    case Operation::FilterOn:
    case Operation::FilterOff:
    case Operation::FilterToggle:
        if (c.op != Operation::FilterOff) b.add(EventKind::FilterEnabled, c.source, soon, c.filter);
        if (c.op != Operation::FilterOn) b.add(EventKind::FilterDisabled, c.source, soon, c.filter);
        break;
    case Operation::OrderTop:
    case Operation::OrderBottom:
    case Operation::OrderUp:
    case Operation::OrderDown:
    case Operation::OrderAbove:
    case Operation::OrderBelow: b.add(EventKind::OrderChanged, c.holder, soon); break;
    case Operation::Text:
        if (const InventoryItem *source = inventory ? inventory->find(c.source) : nullptr)
            for (const auto &place : (*source)->in) b.group(place.sceneUuid, soon);
        b.add(EventKind::TextChanged, c.source, soon, c.text);
        break;
    case Operation::Position:
    case Operation::Scale:
    case Operation::Rotate: b.group(c.holder, soon); break;
    case Operation::MediaPlay:
    case Operation::MediaRestart: b.add(EventKind::MediaStarted, c.source, soon); break;
    case Operation::MediaStop: b.add(EventKind::MediaEnded, c.source, soon); break;
    default: break; // its signals come inside the call, or say nothing that is told
    }
    return std::move(b.out);
}

} // namespace charmy

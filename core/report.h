// SPDX-License-Identifier: GPL-2.0-or-later
// What leaves the streamer's PC: buildReport is the only way a name does, but
// for an event's.
#pragma once

#include "core/permissions.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace charmy {

// Inventory is one scene collection as OBS has it now, before resolve. It holds no settings,
// states, paths, or URLs, so none can be reported by mistake.
struct Inventory {
    // Place is one scene item: the scene or group that holds it directly, and
    // the item's ID in that holder's own list. The two together name the item.
    struct Place {
        std::string sceneUuid; // or the group's
        std::int64_t itemId = 0;
    };
    struct Filter {
        std::string uuid;
        std::string name;
    };
    enum class Form { Source, Scene, Group };
    struct Item {
        std::string uuid;
        std::string name;
        std::string kind; // OBS's unversioned source ID
        Form form = Form::Source;
        bool audio = false; // OBS_SOURCE_AUDIO
        bool media = false; // OBS_SOURCE_CONTROLLABLE_MEDIA
        std::vector<Place> in; // every one, for scenes and groups too
        std::vector<Filter> filters;
    };
    std::string collection; // its name, as OBS has it
    std::vector<Item> items;
    std::vector<std::string> transitions; // a name as often as OBS has it
};

class ResolvedInventory;

// InventoryItem is an item that has passed resolve.
class InventoryItem {
public:
    const Inventory::Item &operator*() const { return item_; }
    const Inventory::Item *operator->() const { return &item_; }

private:
    friend ResolvedInventory resolve(Inventory inventory);
    explicit InventoryItem(Inventory::Item item) : item_(std::move(item)) {}
    Inventory::Item item_;
};

// ResolvedInventory is an inventory that has passed resolve. Only resolve
// makes one, so nothing unresolved reaches the report or a command.
class ResolvedInventory {
public:
    const std::string &collection() const { return collection_; }
    const std::vector<InventoryItem> &items() const { return items_; }
    const std::vector<std::string> &transitions() const { return transitions_; }
    const InventoryItem *find(std::string_view uuid) const; // null when not here
    std::uint64_t id() const { return id_; }                // a copy's is the same, and no other resolve gives it

private:
    friend ResolvedInventory resolve(Inventory inventory);
    ResolvedInventory() = default;
    std::uint64_t id_ = 0;
    std::string collection_;
    std::vector<InventoryItem> items_;
    std::vector<std::string> transitions_;
};

// resolve leaves out an item whose UUID is not usable or is given twice, and
// then every place whose holder is not another item here that is a scene or a
// group.
ResolvedInventory resolve(Inventory inventory);

// fits tells whether a row is about this kind of item, whatever the choice. A
// scene fits the scene rows and, when another scene or group holds it, the
// rows for any source (but not audio, text, media, or refresh). No item fits
// an on/off row. The report and commands share this: a command on an item must
// pass both Permissions::allowed and fits, since allowed knows nothing of
// kinds.
bool fits(Row row, const InventoryItem &item);

// buildReport gives the report frame, or nothing while paused or unbound, and
// when coll is not the ID of the inventory's collection. Equal inventories
// give equal bytes. An item is in it only when a row that fits it allows it.
// The names of the scenes and groups that hold it come with it, but for a
// scene that only the scene rows allow. The transitions come only with an item
// that has Switch scenes in its rows. An item too big for any report is
// skipped, the rest past 500 items or 256 KiB drop from the end, and all of
// them are counted. A Chosen row lists only the UUIDs of items in the report.
std::optional<std::string> buildReport(const ResolvedInventory &inventory, const Permissions &permissions, const std::string &coll);

} // namespace charmy

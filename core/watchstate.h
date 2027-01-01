// SPDX-License-Identifier: GPL-2.0-or-later
// What OBS was like when the plugin last looked, to tell a change from a signal
// that changes nothing. In memory only. Nothing here calls OBS.
#pragma once

#include "core/permissions.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace charmy {

// ItemPlace is all that a move may change: x, y, scale x, scale y, rotation, the
// kind of bounding box, and its width and height, in this order.
using ItemPlace = std::array<double, 8>;

// WatchState holds the last value of each thing it is told of. The first value
// of a thing is its baseline, and equals what is held: neither is a change. A
// number that is not finite is neither held nor a change. It does not lock: the
// UI thread owns it.
//
// The ones that give a value give the one before, or nothing when there is no
// change to tell.
class WatchState {
public:
    static constexpr std::size_t kMost = 16'384; // things of each kind; one more is not held, so it is never told

    std::optional<std::string> scene(const std::string &uuid); // the program scene
    bool mute(const std::string &source, bool muted);
    std::optional<double> volume(const std::string &source, double percent);
    // text compares what an event would say. One from a file is never given to
    // it: forget the source's SeeText instead, so that the next is a baseline.
    std::optional<std::string> text(const std::string &source, std::string_view text);
    bool shown(const std::string &holder, std::int64_t item, const std::string &source, bool shown);
    std::optional<ItemPlace> place(const std::string &holder, std::int64_t item, const std::string &source, const ItemPlace &place);
    std::optional<std::vector<std::string>> order(const std::string &holder, std::vector<std::string> sources);
    bool filter(const std::string &source, const std::string &filter, bool enabled);

    // mediaStarted is always a change, but for the first. OBS says nothing when a
    // scene switch stops a clip, so a start after a start is a new one.
    // mediaEnded is one only when no end is held.
    bool mediaStarted(const std::string &source);
    bool mediaEnded(const std::string &source);
    void media(const std::string &source, bool playing); // tells nothing: a baseline, a play, or a stop

    void baseline(); // clears all
    // forget is for a row that no longer allows the item. The program scene is
    // then one that is not known, so that the next one is still a change.
    void forget(const std::string &uuid, Row row);
    // keep forgets all that is about an item which is not one of these.
    void keep(const std::set<std::string> &uuids);

    using Item = std::pair<std::string, std::int64_t>; // the holder and the item
    // keepOnly forgets the items that are not in these places, and the filters
    // that are not these: the source and the filter.
    void keepOnly(const std::set<Item> &places, const std::set<std::pair<std::string, std::string>> &filters);

private:
    template <class V> struct Of {
        std::string source;
        V value;
        bool operator==(const Of &) const = default;
    };

    std::optional<std::string> scene_;
    std::map<std::string, bool> mute_;
    std::map<std::string, double> volume_;
    std::map<std::string, std::string> text_; // as eventText gives it
    std::map<Item, Of<bool>> shown_;
    std::map<Item, Of<ItemPlace>> place_;
    std::map<std::string, std::vector<std::string>> order_;      // by holder
    std::map<std::pair<std::string, std::string>, bool> filter_; // by source and filter
    std::map<std::string, bool> media_;                          // it plays
};

} // namespace charmy

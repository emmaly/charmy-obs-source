// SPDX-License-Identifier: GPL-2.0-or-later
// What a command does to a source, an item, or a filter. It is called on the UI
// thread, and no OBS reference outlives a call.
#pragma once

#include "core/command.h"

#include <obs.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace charmy {

// sourceOf gives null when the source is gone, or on its way out.
OBSSourceAutoRelease sourceOf(const std::string &uuid);

// Item is the one item a place names, in its holder's own list (a group's too),
// held for the call.
struct Item {
    OBSSourceAutoRelease holder;
    OBSSceneItem item; // null when it is not there

    Item(const std::string &holder, std::int64_t id, const std::string &source);
    explicit Item(const Place &place);
};

// filterOf gives null when the source has no such filter.
OBSSourceAutoRelease filterOf(obs_source_t *source, const std::string &uuid);

// mediaGoes is whether a media source plays, or is paused when that counts.
bool mediaGoes(obs_source_t *source, bool orPaused);

// itemsOf is a holder's own items, from the bottom to the top, and none when
// they could not all be read.
std::vector<OBSSceneItem> itemsOf(obs_scene_t *holder);

// Each gives why nothing was done, or nothing for ok.
std::optional<wire::Code> setShown(const Place &place, std::optional<bool> shown); // nothing toggles, here and below
std::optional<wire::Code> setLocked(const Place &place, bool locked);
std::optional<wire::Code> moveInOrder(const Place &place);
std::optional<wire::Code> setText(const Place &place);
std::optional<wire::Code> setMuted(const Place &place, std::optional<bool> muted);
std::optional<wire::Code> setFilter(const Place &place, std::optional<bool> on);
std::optional<wire::Code> controlMedia(const Place &place);
std::optional<wire::Code> refreshBrowser(const Place &place);

} // namespace charmy

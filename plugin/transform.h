// SPDX-License-Identifier: GPL-2.0-or-later
// Reading and setting what Motion moves. It is called on the UI thread, and no
// OBS reference outlives a call. As in OBS's own API, a lock does not hold an
// item: it is there for the mouse.
#pragma once

#include "core/cause.h"
#include "core/motion.h"
#include "core/watchstate.h"

#include <obs.hpp>

#include <optional>
#include <variant>
#include <vector>

namespace charmy {

std::variant<Readings, wire::Code> readPlace(const Place &place);
std::optional<wire::Code> preparePlace(const Place &place);
bool setPlace(const Place &place, const Motion::Values &values);

// whereIs is all that a move may change.
ItemPlace whereIs(const obs_sceneitem_t *item);

// NowSet is what a settled event is of, and what is set there now.
struct NowSet {
    Thing thing;
    std::vector<double> values;
};
// nowSet is nothing for what no event tells of.
std::optional<NowSet> nowSet(const Place &place);

} // namespace charmy

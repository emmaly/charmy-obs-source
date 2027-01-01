// SPDX-License-Identifier: GPL-2.0-or-later
// What a command brings in OBS after its call has returned, for Causes. Nothing
// here calls OBS.
#pragma once

#include "core/cause.h"
#include "core/command.h"
#include "core/report.h"

#include <string>
#include <vector>

namespace charmy {

// How many media a command may bring, so that one leaves room for others.
inline constexpr std::size_t kMostMedia = 64;

// bringsOf is what to expect before a command is done. What comes inside the
// call has its CauseScope, and is not here. The inventory may be null. scene is
// expectScene's, for a command that may change the program scene.
//
// - A scene brings itself, and starts what plays in it.
// - What is shown may start to play, and what is hidden may end.
// - A text, or a place, scale, or rotation in a group, may move all of the
//   group's children, and the group itself.
std::vector<Expected> bringsOf(const Command &command, const ResolvedInventory *inventory, const std::string &id, MonotonicTime now,
                               MonotonicTime scene);

} // namespace charmy

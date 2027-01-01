// SPDX-License-Identifier: GPL-2.0-or-later
// The filter that holds a source's opacity. It is called on the UI thread, and
// no OBS reference outlives a call.
#pragma once

#include "core/wire.h"

#include <obs.h>

#include <optional>
#include <variant>

namespace charmy {

// readOpacity gives the opacity that can be seen, from 0 to 100, or why there
// can be none.
std::variant<double, wire::Code> readOpacity(obs_source_t *source);

// prepareOpacity makes the filter, or sets it to 100 and turns it on. OBS takes
// a setting in at its next frame, so that one frame may still be drawn with the
// opacity the filter had when it was turned off.
std::optional<wire::Code> prepareOpacity(obs_source_t *source);

// setOpacity is false when the filter is not there. It makes none.
bool setOpacity(obs_source_t *source, double opacity);

} // namespace charmy

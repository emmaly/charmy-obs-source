// SPDX-License-Identifier: GPL-2.0-or-later
// What a command is held to before anything else sees it.
#pragma once

#include "core/coalesce.h"

namespace charmy {

// CommandRate holds the server to 20 commands a second, with a burst of 40. It
// permits nothing: the gate is clear, in command.h. It does not lock: the
// network thread owns it, so a flood never gets further.
class CommandRate {
public:
    [[nodiscard]] bool take(MonotonicTime now) { return limit_.take(now); }
    // tell holds what the window is told of the rest to one a second.
    [[nodiscard]] bool tell(MonotonicTime now) { return told_.take(now); }

private:
    RateLimit limit_{20, 40};
    RateLimit told_{1, 1};
};

} // namespace charmy

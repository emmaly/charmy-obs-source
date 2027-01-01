// SPDX-License-Identifier: GPL-2.0-or-later
// When a message came, for its TTL.
#pragma once

#include "core/coalesce.h"

#include <chrono>
#include <optional>

namespace charmy {

// Came is when a command may have come, which is earlier than now when OBS was
// stopped for a while, and how long the computer had slept when its session
// began (suspend.h).
struct Came {
    MonotonicTime at{};
    std::chrono::nanoseconds asleep{};
};

// Arrival tells when what is read now may have come. A process that was stopped,
// or a thread that was held up, finds what came meanwhile only later. Once
// longer than kLook has passed since the socket was last seen empty, what is
// read counts from then. It does not lock: the network thread owns it.
class Arrival {
public:
    // kLook is the most the thread may wait without a look at the socket.
    static constexpr std::chrono::milliseconds kLook{500};

    // empty is after a read that found nothing, with the time from before it.
    void empty(MonotonicTime at) { empty_ = at; }
    MonotonicTime of(MonotonicTime now) const { return empty_ && now - *empty_ > kLook + kSlack ? *empty_ : now; }

private:
    static constexpr std::chrono::milliseconds kSlack{250};
    std::optional<MonotonicTime> empty_;
};

} // namespace charmy

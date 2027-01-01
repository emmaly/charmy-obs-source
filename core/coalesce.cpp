// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/coalesce.h"

namespace charmy {

// A rate or burst that is not a positive number gives nothing.
RateLimit::RateLimit(double perSecond, double burst)
    : rate_(perSecond > 0 ? perSecond : 0), burst_(burst > 0 ? burst : 0), tokens_(burst_) {}

bool RateLimit::take(MonotonicTime now) {
    if (last_ && now > *last_)
        tokens_ = std::min(burst_, tokens_ + std::chrono::duration<double>(now - *last_).count() * rate_);
    if (!last_ || now > *last_) last_ = now;
    if (!(tokens_ >= 1)) return false;
    tokens_ -= 1;
    return true;
}

MonotonicTime RateLimit::when(MonotonicTime now) const {
    if (tokens_ >= 1 || rate_ <= 0 || !last_) return now;
    // A millisecond more, since the last of it may be lost to rounding.
    const std::chrono::duration<double> wait((1 - tokens_) / rate_);
    const auto at = *last_ + std::chrono::duration_cast<std::chrono::milliseconds>(wait) + std::chrono::milliseconds(1);
    return std::max(now, at);
}

} // namespace charmy

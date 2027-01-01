// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <util/base.h>

#include <exception>
#include <utility>

namespace charmy {

// guarded runs f, and returns false when it threw. No exception may reach OBS
// or Qt, so it stands at every place they call in.
template <class F> bool guarded(const char *where, F &&f) noexcept {
    try {
        std::forward<F>(f)();
        return true;
    } catch (const std::exception &e) {
        blog(LOG_ERROR, "[charmy-obs] %s: %s", where, e.what());
    } catch (...) {
        blog(LOG_ERROR, "[charmy-obs] %s: an unknown error", where);
    }
    return false;
}

// slot makes f safe to connect to a signal.
template <class F> auto slot(const char *where, F f) {
    return [where, f = std::move(f)]() mutable { guarded(where, f); };
}

} // namespace charmy

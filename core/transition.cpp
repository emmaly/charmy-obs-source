// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/transition.h"

#include <utility>

namespace charmy {

namespace {

// theirs is the streamer's own, now that a half may be held.
template <class Half, class T> T theirs(const std::optional<Half> &half, const T &current) {
    return half && half->ours == current ? half->theirs : current;
}

// hold makes wanted the one set, and gives it when it is to be set.
template <class Half, class T> std::optional<T> hold(std::optional<Half> &half, const T &own, const T &wanted, const T &current) {
    if (wanted == own) half.reset();
    else half = Half{own, wanted};
    return wanted == current ? std::nullopt : std::optional<T>(wanted);
}

template <class Half, class T> auto take(std::optional<Half> &half, const T &current) {
    const auto held = std::exchange(half, std::nullopt);
    return held && held->ours == current ? std::optional<T>(held->theirs) : std::nullopt;
}

} // namespace

std::optional<TransitionSet> TransitionRestore::begin(const TransitionChoice &current, const std::optional<std::string> &name,
                                                      std::optional<int> duration, bool running, MonotonicTime now) {
    const std::string ownName = theirs(name_, current.name);
    const int ownDuration = theirs(duration_, current.duration);
    const std::string wanted = name.value_or(running ? current.name : ownName);
    if (running && wanted != current.name) return std::nullopt;
    until_ = now + kMost;
    changing_ = false;
    TransitionSet set;
    set.name = hold(name_, ownName, wanted, current.name);
    set.duration = hold(duration_, ownDuration, duration.value_or(ownDuration), current.duration);
    return set;
}

void TransitionRestore::nameChanged(const std::string &name) {
    if (name_ && !name.empty() && name != name_->ours) name_.reset();
}

void TransitionRestore::durationChanged(int duration) {
    if (duration_ && duration != duration_->ours) duration_.reset();
}

TransitionSet TransitionRestore::check(const TransitionChoice &current, bool running, MonotonicTime now) {
    changing_ = false;
    if (!pending() || (running && now < until_)) return {};
    return finish(current);
}

void TransitionRestore::cleared() {
    if (changing_) *this = {};
}

TransitionSet TransitionRestore::finish(const TransitionChoice &current) {
    TransitionSet set;
    set.name = take(name_, current.name);
    set.duration = take(duration_, current.duration);
    return set;
}

void TransitionRestore::missed(const TransitionSet &set, const TransitionChoice &current, MonotonicTime now) {
    if (set.name && *set.name != current.name) name_ = Half<std::string>{*set.name, current.name};
    if (set.duration && *set.duration != current.duration) duration_ = Half<int>{*set.duration, current.duration};
    until_ = now + kMost;
}

} // namespace charmy

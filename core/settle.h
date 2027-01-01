// SPDX-License-Identifier: GPL-2.0-or-later
// Telling of a value once it has been still. Nothing here locks: the UI thread
// owns it. The time is passed in, and comes from a steady clock.
#pragma once

#include "core/coalesce.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace charmy {

// What RateLimit holds all events to.
inline constexpr double kEventsPerSecond = 30;
inline constexpr double kEventBurst = 30;

inline constexpr std::chrono::milliseconds kStill{500};

// Settle holds the latest value of each key until it has not been put for
// kStill, with the value from before the first put. A held value was read before
// now: check it against the live permissions when it leaves, and clear on
// everything that clears WatchState, but forget on narrowing.
//
// Drain the signals that wait before ready and take.
template <class V> class Settle {
public:
    static constexpr std::size_t kMost = 256;

    struct Settled {
        std::string key;
        V previous, value;
        std::string cause; // what Cause gave
    };
    // Cause is asked once a value is due, with when it was last put, and not once
    // the rate lets it out. After another put it is asked again.
    using Cause = std::function<std::string(const Settled &, MonotonicTime raised)>;
    // Apart tells that a new value is by another hand than the one held: then
    // the held one leaves as it is, and the new one starts from it.
    using Apart = std::function<bool(const V &held, const V &value)>;
    // Join is what a value by another hand becomes when it may not leave apart:
    // an entry that came of a parting parts again only after kStill, so that two
    // hands at once make an event each half second and not one each.
    using Join = std::function<V(const V &held, V value)>;

    Settle() = default;
    explicit Settle(Cause cause, Apart apart = {}, Join join = {})
        : cause_(std::move(cause)), apart_(std::move(apart)), join_(std::move(join)) {}

    // put gives a value that has to leave now: the one held by another hand, or,
    // to make room, the one that has been still the longest. It is told, since
    // nothing else would say it. The time is when the signal was raised.
    [[nodiscard]] std::optional<Settled> put(const std::string &key, V previous, V value, MonotonicTime raised) {
        const auto it = std::find_if(held_.begin(), held_.end(), [&](const Entry &e) { return e.settled.key == key; });
        if (it != held_.end() && apart_ && apart_(it->settled.value, value)) {
            if (!it->parted || raised - it->begun >= kStill) {
                Entry old = std::move(*it);
                held_.erase(it);
                held_.push_back({{key, old.settled.value, std::move(value), {}}, raised, false, raised, true});
                if (same(old)) return std::nullopt;
                decide(old);
                return std::move(old.settled);
            }
            if (join_) value = join_(it->settled.value, std::move(value));
        }
        if (it != held_.end()) {
            it->settled.value = std::move(value);
            it->at = raised;
            it->decided = false;
            std::rotate(it, it + 1, held_.end());
            return std::nullopt;
        }
        std::optional<Settled> out;
        if (held_.size() >= kMost) {
            if (!same(held_.front())) {
                decide(held_.front());
                out = std::move(held_.front().settled);
            }
            held_.erase(held_.begin());
        }
        held_.push_back({{key, std::move(previous), std::move(value), {}}, raised, false, raised, false});
        return out;
    }

    // ready tells whether take has something to give. Ask the rate between the
    // two, so that what the rate refuses waits and still says its last value.
    bool ready(MonotonicTime now) {
        for (Entry &e : held_) e.at = std::min(e.at, now); // of a clock that went back
        std::erase_if(held_, [&](const Entry &e) { return due(e, now) && same(e); });
        bool any = false;
        for (Entry &e : held_) {
            if (!due(e, now)) continue;
            decide(e);
            any = true;
        }
        return any;
    }

    // take gives one that is due, the oldest first. One that came back to where
    // it began is no change, and is not given.
    std::optional<Settled> take(MonotonicTime now) {
        if (!ready(now)) return std::nullopt;
        const auto it = std::find_if(held_.begin(), held_.end(), [&](const Entry &e) { return due(e, now); });
        std::optional<Settled> out = std::move(it->settled);
        held_.erase(it);
        return out;
    }

    // next is when one is due, or nothing when empty. While the rate refuses
    // that is past, so wait for RateLimit::when too.
    std::optional<MonotonicTime> next() const {
        std::optional<MonotonicTime> at;
        for (const Entry &e : held_) at = at ? std::min(*at, e.at + kStill) : e.at + kStill;
        return at;
    }

    // forget drops those that the predicate holds for. The rest go on.
    template <class P> void forget(P gone) {
        std::erase_if(held_, [&](const Entry &e) { return gone(e.settled); });
    }
    void clear() { held_.clear(); }
    std::size_t size() const { return held_.size(); }
    bool holds(const std::string &key) const {
        return std::any_of(held_.begin(), held_.end(), [&](const Entry &e) { return e.settled.key == key; });
    }

private:
    struct Entry {
        Settled settled;
        MonotonicTime at; // of the last put
        bool decided = false;
        MonotonicTime begun{}; // its first put
        bool parted = false;   // it began when another hand's left
    };

    static bool due(const Entry &e, MonotonicTime now) { return now - e.at >= kStill; }
    static bool same(const Entry &e) { return e.settled.previous == e.settled.value; }

    void decide(Entry &e) {
        if (std::exchange(e.decided, true)) return;
        e.settled.cause = cause_ ? cause_(e.settled, e.at) : std::string();
    }

    Cause cause_;
    Apart apart_;
    Join join_;
    std::vector<Entry> held_; // by the last put
};

} // namespace charmy

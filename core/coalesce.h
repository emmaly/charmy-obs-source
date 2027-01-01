// SPDX-License-Identifier: GPL-2.0-or-later
// Holding the plugin to its own rates. Neither class locks: one thread owns
// each. The time is passed in, and comes from a steady clock.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace charmy {

using MonotonicTime = std::chrono::steady_clock::time_point;

// RateLimit is a token bucket that starts full.
class RateLimit {
public:
    RateLimit(double perSecond, double burst);
    // take spends one token, or returns false when there is none.
    [[nodiscard]] bool take(MonotonicTime now);
    // when is the time from which take gives one, for a timer.
    MonotonicTime when(MonotonicTime now) const;

private:
    double rate_;
    double burst_;
    double tokens_;
    std::optional<MonotonicTime> last_;
};

// Coalesce holds the latest value of each key until an interval has passed
// since the key was first put, so a key leaves at most once an interval. A
// held value was read before now: check it against the live permissions again
// when it leaves, and clear on a pause or a disconnect.
template <class V> class Coalesce {
public:
    Coalesce(std::chrono::milliseconds interval, std::size_t most) : interval_(interval), most_(most) {}

    // put returns false, and holds nothing new, when a new key is one too many.
    [[nodiscard]] bool put(const std::string &key, V value, MonotonicTime now) {
        for (Entry &e : held_) {
            if (e.key != key) continue;
            e.value = std::move(value);
            return true;
        }
        if (held_.size() >= most_) return false;
        held_.push_back({key, std::move(value), now + interval_});
        return true;
    }

    // flush takes out every value that is due, in the order the keys came.
    std::vector<V> flush(MonotonicTime now) {
        std::vector<V> out;
        std::vector<Entry> keep;
        for (Entry &e : held_) {
            if (e.due <= now) out.push_back(std::move(e.value));
            else keep.push_back(std::move(e));
        }
        held_ = std::move(keep);
        return out;
    }

    // next is when flush has something to give, or nothing when empty.
    std::optional<MonotonicTime> next() const {
        std::optional<MonotonicTime> at;
        for (const Entry &e : held_) at = at ? std::min(*at, e.due) : e.due;
        return at;
    }

    void clear() { held_.clear(); }
    std::size_t size() const { return held_.size(); }

private:
    struct Entry {
        std::string key;
        V value;
        MonotonicTime due;
    };

    std::chrono::milliseconds interval_;
    std::size_t most_;
    std::vector<Entry> held_;
};

} // namespace charmy

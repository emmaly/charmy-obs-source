// SPDX-License-Identifier: GPL-2.0-or-later
// What OBS's signals say, on the way from whichever thread raises them to the
// UI thread. Nothing here calls OBS.
#pragma once

#include "core/coalesce.h"
#include "core/event.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <utility>

namespace charmy {

// Raised is one signal: plain values, and no reference to anything in OBS.
struct Raised {
    enum class What {
        Muted,        // source, on
        Volume,       // source, value: the multiplier
        Settings,     // source
        MediaStarted, // source, as the rest of the media
        MediaPlayed,
        MediaStopped,
        MediaEnded,
        Enabled,   // source: the filter, on
        Visible,   // holder, item, source, on
        Transform, // holder, item, source
        Order,     // source: the holder
        Program,
        Output, // kind
    };
    What what = What::Program;
    std::string source, holder; // UUIDs
    std::int64_t item = 0;
    bool on = false;
    double value = 0;
    EventKind kind = EventKind::Count;
    std::string scope; // the CauseScope of the thread that raised it
    MonotonicTime at;  // when
    MonotonicTime first = MonotonicTime::min(); // when the first of those in one was; the queue sets it
};

// EventQueue holds kMost. Transforms of one item are held as one. When it is full
// it is emptied, but for what reading OBS again would not tell: the outputs, the
// media, and what came inside a command's call. Until it is taken it then holds
// only those.
//
// push is for any thread, also inside OBS's locks: its own is held for no more
// than what is here and the post, and the post may call nothing that waits or
// that comes back here. The rest is the UI thread's.
class EventQueue {
public:
    static constexpr std::size_t kMost = 1024;

    struct Taken {
        std::deque<Raised> all; // in the order they came
        bool full = false;      // what is not here was dropped, from since on
        MonotonicTime since = MonotonicTime::max();
    };

    // open takes what posts one take to the UI thread.
    void open(std::function<void()> post) {
        const std::lock_guard lock(m_);
        post_ = std::move(post);
        posted_ = false;
    }

    void push(Raised raised) noexcept {
        const std::lock_guard lock(m_);
        if (!post_) return;
        raised.first = raised.at;
        try {
            hold(std::move(raised));
        } catch (...) { // no room
            held_.full = true;
            held_.since = std::min(held_.since, raised.at);
        }
        if (posted_) return;
        try {
            post_();
            posted_ = true;
        } catch (...) { // the next one posts
        }
    }

    Taken take() {
        const std::lock_guard lock(m_);
        posted_ = false;
        return std::exchange(held_, {});
    }

    // close ends it: nothing is posted once this has returned.
    void close() noexcept {
        const std::lock_guard lock(m_);
        post_ = nullptr;
        held_ = {};
    }

private:
    static bool kept(const Raised &r) {
        switch (r.what) {
        case Raised::What::Output:
        case Raised::What::MediaStarted:
        case Raised::What::MediaPlayed:
        case Raised::What::MediaStopped:
        case Raised::What::MediaEnded: return true;
        default: return !r.scope.empty();
        }
    }

    void drop(const Raised &r) { held_.since = std::min(held_.since, r.first); }

    void hold(Raised raised) {
        std::deque<Raised> &all = held_.all;
        if (raised.what == Raised::What::Transform) {
            const auto it = std::find_if(all.rbegin(), all.rend(), [&](const Raised &r) {
                return r.what == raised.what && r.item == raised.item && r.source == raised.source && r.holder == raised.holder &&
                       r.scope == raised.scope;
            });
            if (it != all.rend()) {
                it->at = raised.at;
                return;
            }
        }
        if (!held_.full && all.size() >= kMost) {
            held_.full = true;
            for (const Raised &r : all)
                if (!kept(r)) drop(r);
            std::erase_if(all, [](const Raised &r) { return !kept(r); });
        }
        if (held_.full && !kept(raised)) return drop(raised);
        if (all.size() >= kMost) {
            drop(all.front());
            all.pop_front();
        }
        all.push_back(std::move(raised));
    }

    std::mutex m_;
    std::function<void()> post_; // none while closed
    bool posted_ = false;        // and not taken since
    Taken held_;
};

} // namespace charmy

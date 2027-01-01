// SPDX-License-Identifier: GPL-2.0-or-later
// Putting the streamer's transition back after a scene switch used another.
// Nothing here calls OBS.
#pragma once

#include "core/coalesce.h"

#include <chrono>
#include <optional>
#include <string>

namespace charmy {

struct TransitionChoice {
    std::string name; // empty when OBS has none, as between two collections
    int duration = 0; // in milliseconds
};

// TransitionSet is what to set in OBS. What is empty is left as it is.
struct TransitionSet {
    std::optional<std::string> name;
    std::optional<int> duration;
    bool empty() const { return !name && !duration; }
};

// TransitionRestore remembers what the streamer had. A name or a duration that
// is no longer the one set here is the streamer's, and is kept. It does not
// lock: the UI thread owns it.
class TransitionRestore {
public:
    static constexpr std::chrono::seconds kMost{25};

    // begin gives what to set before a switch, or nothing when the switch needs
    // another transition while one runs: OBS cannot change it then. What the
    // switch does not name is the streamer's own, but a running transition
    // stays. Set it at once: the events it makes are not the streamer's.
    [[nodiscard]] std::optional<TransitionSet> begin(const TransitionChoice &current, const std::optional<std::string> &name,
                                                     std::optional<int> duration, bool running, MonotonicTime now);

    // OBS says that one changed.
    void nameChanged(const std::string &name);
    void durationChanged(int duration);

    // check gives what to put back once no transition runs, and after 25
    // seconds in any case. It gives it once.
    [[nodiscard]] TransitionSet check(const TransitionChoice &current, bool running, MonotonicTime now);
    // finish gives it now.
    [[nodiscard]] TransitionSet finish(const TransitionChoice &current);
    // missed takes a name or duration that OBS did not take, to try again
    // later, and what OBS has.
    void missed(const TransitionSet &set, const TransitionChoice &current, MonotonicTime now);

    // OBS goes to another collection, and then has cleared this one, in one turn
    // of its event loop. What is held is dropped then, but a clearing without a
    // change is of a collection that OBS loads again.
    void changing() { changing_ = true; }
    void cleared();

    bool pending() const { return name_ || duration_; }

private:
    template <class T> struct Half {
        T theirs, ours;
    };
    std::optional<Half<std::string>> name_;
    std::optional<Half<int>> duration_;
    MonotonicTime until_{};
    bool changing_ = false;
};

} // namespace charmy

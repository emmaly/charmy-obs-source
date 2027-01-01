// SPDX-License-Identifier: GPL-2.0-or-later
// Where an output of OBS is, and what a start or a stop then does, and holding
// commands back while OBS closes. Nothing here calls OBS. The time is passed
// in, and comes from a steady clock.
#pragma once

#include "core/coalesce.h"

#include <chrono>
#include <optional>

namespace charmy {

// OutputState follows one output by OBS's events. An event can be missing, as
// when a start fails in OBS before it has begun, so each decision also looks at
// the output itself, which is all there is to go by at first. It does not lock:
// the UI thread owns it.
class OutputState {
public:
    static constexpr std::chrono::seconds kStart{30}; // the most a start takes to show or fail
    static constexpr std::chrono::seconds kStop{5};   // for STOPPED, once the output itself has ended
    // What a command waits for. Nothing holds the streamer back.
    static constexpr std::chrono::seconds kAfterFailed{15}; // after the call to a start that failed
    static constexpr std::chrono::seconds kAfterStop{2};    // after a stop a command asked for, and after its end
    static constexpr std::chrono::seconds kBetweenSaves{3};

    enum class Event { Starting, Started, Stopping, Stopped };
    // Asked is after a start that OBS has told of nothing yet: it may get ready
    // in the background, or have given up in a dialog.
    enum class Phase { Off, Asked, Starting, On, Stopping };
    enum class Do { Call, Nothing, Refuse };
    // Seen is the output as it is now.
    struct Seen {
        bool settled = false; // the frontend says it is active, so OBS has told that it started
        bool active = false;  // the output is
        bool error = false;   // the output has one, from its last start
        bool idle = false;    // OBS's own button offers a start
    };

    void event(Event event, MonotonicTime now);
    void asked(MonotonicTime now);              // a start is about to be called
    void returned(MonotonicTime now);           // and the call to it has returned
    void stopAsked(MonotonicTime now);          // a stop is about to be called
    [[nodiscard]] bool save(MonotonicTime now); // whether a replay may be saved now, and then it is
    // called is after the call to start returned, for an output that shows at
    // once whether it starts. false is that it does not.
    [[nodiscard]] bool called(const Seen &seen, MonotonicTime now);

    Phase phase(const Seen &seen, MonotonicTime now) const;
    // start says Nothing only of an output that is active, or on.
    Do start(const Seen &seen, MonotonicTime now) const;
    // stop never says Nothing of an output that may yet start. One that neither
    // showed nor failed in kStart is Refuse until OBS tells of something.
    Do stop(const Seen &seen, MonotonicTime now) const;

private:
    void to(Phase phase, MonotonicTime now);
    bool waits(MonotonicTime now) const;

    Phase phase_ = Phase::Off; // as told; phase also looks
    MonotonicTime since_{};
    std::optional<MonotonicTime> tried_; // a command's start that has not been seen to work
    std::optional<MonotonicTime> ended_; // the last stop a command asked for
    bool ending_ = false;                // and it has not ended
    std::optional<MonotonicTime> saved_;
};

// ExitGuard holds commands back from the moment OBS is asked to close. A tick
// comes from OBS's own event loop. OBS stays open when there have been enough
// of them in a row without a question on the screen: an OBS that goes on to
// close runs none.
class ExitGuard {
public:
    static constexpr int kTicks = 10; // of 100 ms

    void close() {
        closing_ = true;
        quiet_ = 0;
    }
    void tick(bool asking);
    bool closing() const { return closing_; }

private:
    bool closing_ = false;
    int quiet_ = 0;
};

} // namespace charmy

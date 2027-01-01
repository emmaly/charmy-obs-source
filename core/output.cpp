// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/output.h"

#include <utility>

namespace charmy {

void OutputState::to(Phase phase, MonotonicTime now) {
    phase_ = phase;
    since_ = now;
}

void OutputState::event(Event event, MonotonicTime now) {
    switch (event) {
    case Event::Starting: return to(Phase::Starting, now);
    case Event::Started: // one told of late does not undo a stop
        tried_.reset();
        if (phase_ == Phase::Stopping) return;
        ending_ = false;
        return to(Phase::On, now);
    case Event::Stopping: return to(Phase::Stopping, now);
    case Event::Stopped:
        if (std::exchange(ending_, false)) ended_ = now;
        return to(Phase::Off, now);
    }
}

void OutputState::asked(MonotonicTime now) {
    tried_ = now;
    to(Phase::Asked, now);
}

void OutputState::returned(MonotonicTime now) {
    if (tried_) tried_ = now;
}

void OutputState::stopAsked(MonotonicTime now) {
    ended_ = now;
    ending_ = true;
    to(Phase::Stopping, now);
}

bool OutputState::save(MonotonicTime now) {
    if (saved_ && now - *saved_ < kBetweenSaves) return false;
    saved_ = now;
    return true;
}

bool OutputState::waits(MonotonicTime now) const {
    return (tried_ && now - *tried_ < kAfterFailed) || (ended_ && now - *ended_ < kAfterStop);
}

bool OutputState::called(const Seen &seen, MonotonicTime now) {
    if (seen.settled) tried_.reset();
    if (phase_ == Phase::Asked) {
        if (seen.settled) to(Phase::On, now);
        else to(seen.active ? Phase::Starting : Phase::Off, now);
    }
    if (phase(seen, now) != Phase::Off) return true;
    to(Phase::Off, now);
    return false;
}

OutputState::Phase OutputState::phase(const Seen &seen, MonotonicTime now) const {
    const bool alive = seen.settled || seen.active;
    const Phase up = seen.settled ? Phase::On : Phase::Starting;
    const auto passed = now - since_;
    switch (phase_) {
    case Phase::Off: return alive ? up : Phase::Off;
    case Phase::Asked: // its error is of an earlier start
        if (alive) return up;
        return seen.idle || passed >= kStart ? Phase::Off : Phase::Asked;
    case Phase::Starting:
        if (alive) return up;
        return seen.error || seen.idle || passed >= kStart ? Phase::Off : Phase::Starting;
    case Phase::On: return alive ? Phase::On : Phase::Off;
    case Phase::Stopping: return !alive && passed >= kStop ? Phase::Off : Phase::Stopping;
    }
    return Phase::Off;
}

OutputState::Do OutputState::start(const Seen &seen, MonotonicTime now) const {
    switch (phase(seen, now)) {
    case Phase::Off: return waits(now) ? Do::Refuse : Do::Call;
    case Phase::Starting: return seen.settled || seen.active ? Do::Nothing : Do::Refuse;
    case Phase::On: return Do::Nothing;
    case Phase::Asked:
    case Phase::Stopping: return Do::Refuse;
    }
    return Do::Refuse;
}

OutputState::Do OutputState::stop(const Seen &seen, MonotonicTime now) const {
    switch (phase(seen, now)) {
    case Phase::Off: // by its time alone, it may yet start
        if (seen.idle) return Do::Nothing;
        return phase_ == Phase::Asked || (phase_ == Phase::Starting && !seen.error) ? Do::Refuse : Do::Nothing;
    case Phase::Stopping: return Do::Nothing; // a second stop would force it
    case Phase::Asked:
    case Phase::Starting: return seen.active ? Do::Call : Do::Refuse; // OBS's own would do nothing
    case Phase::On: return Do::Call;
    }
    return Do::Refuse;
}

void ExitGuard::tick(bool asking) {
    quiet_ = asking ? 0 : quiet_ + 1;
    if (quiet_ < kTicks) return;
    closing_ = false;
    quiet_ = 0;
}

} // namespace charmy

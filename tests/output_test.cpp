// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/output.h"
#include "tests/check.h"

#include <utility>

using namespace charmy;
using namespace std::chrono_literals;
using E = OutputState::Event;
using P = OutputState::Phase;
using Do = OutputState::Do;
using Seen = OutputState::Seen;

static const MonotonicTime t0{std::chrono::hours(1)};

static const Seen kOff{false, false, false};
static const Seen kError{false, false, true};
static const Seen kOn{true, true, false};
static const Seen kBusy{false, true, false}; // active, and the frontend has not heard of it yet, as in a delay

TEST(a_whole_run) {
    OutputState s;
    CHECK(s.phase(kOff, t0) == P::Off && s.start(kOff, t0) == Do::Call && s.stop(kOff, t0) == Do::Nothing);
    s.event(E::Starting, t0);
    CHECK(s.phase(kOff, t0) == P::Starting);
    s.event(E::Started, t0 + 1s);
    CHECK(s.phase(kOn, t0 + 1s) == P::On && s.start(kOn, t0 + 1s) == Do::Nothing && s.stop(kOn, t0 + 1s) == Do::Call);
    s.event(E::Stopping, t0 + 9s);
    CHECK(s.phase(kOn, t0 + 9s) == P::Stopping);
    s.event(E::Stopped, t0 + 10s);
    CHECK(s.phase(kOff, t0 + 10s) == P::Off && s.start(kOff, t0 + 10s) == Do::Call);
}

TEST(while_starting) {
    OutputState s;
    s.event(E::Starting, t0);
    CHECK(s.start(kOff, t0 + 1s) == Do::Refuse); // it is not known to start
    CHECK(s.stop(kOff, t0 + 1s) == Do::Refuse);  // OBS's own stop would do nothing yet
    CHECK(s.start(kBusy, t0 + 1s) == Do::Nothing && s.stop(kBusy, t0 + 1s) == Do::Call);
    CHECK(s.phase(kOff, t0 + 1s) == P::Starting);
}

TEST(while_stopping) {
    OutputState s;
    s.event(E::Starting, t0);
    s.event(E::Started, t0);
    s.event(E::Stopping, t0);
    for (const Seen &seen : {kOn, kOff, kBusy}) {
        CHECK(s.start(seen, t0 + 1s) == Do::Refuse);
        CHECK(s.stop(seen, t0 + 1s) == Do::Nothing); // a second one would force it
    }
    // A long delay: the output goes on, and so does the stop.
    CHECK(s.start(kOn, t0 + 1h) == Do::Refuse && s.stop(kOn, t0 + 1h) == Do::Nothing);
    // A start told of late does not undo it.
    s.event(E::Started, t0 + 1h);
    CHECK(s.phase(kOn, t0 + 1h) == P::Stopping);
    s.event(E::Starting, t0 + 2h); // and OBS starting again does
    CHECK(s.phase(kOff, t0 + 2h) == P::Starting);
}

TEST(a_failed_start_is_over) {
    { // OBS says so
        OutputState s;
        s.event(E::Starting, t0);
        s.event(E::Stopped, t0 + 1s);
        CHECK(s.phase(kOff, t0 + 1s) == P::Off && s.start(kOff, t0 + 1s) == Do::Call && s.stop(kOff, t0 + 1s) == Do::Nothing);
    }
    { // only the output does
        OutputState s;
        s.event(E::Starting, t0);
        CHECK(s.start(kError, t0 + 1s) == Do::Call && s.stop(kError, t0 + 1s) == Do::Nothing);
    }
    { // nothing does
        OutputState s;
        s.event(E::Starting, t0);
        CHECK(s.start(kOff, t0 + 29s) == Do::Refuse);
        CHECK(s.start(kOff, t0 + 30s) == Do::Call);
        // It may yet start, so a stop has not been done, until OBS says more.
        CHECK(s.stop(kOff, t0 + 30s) == Do::Refuse && s.stop(kOff, t0 + 24h) == Do::Refuse);
        CHECK(s.stop(kOn, t0 + 60s) == Do::Call && s.stop(kError, t0 + 60s) == Do::Nothing);
        s.event(E::Stopped, t0 + 61s);
        CHECK(s.stop(kOff, t0 + 61s) == Do::Nothing);
    }
    { // an error of an output that is active is no failed start
        OutputState s;
        s.event(E::Starting, t0);
        CHECK(s.start({false, true, true}, t0 + 60s) == Do::Nothing);
    }
}

// A stream that gets ready in the background, or was given up in a dialog.
TEST(asked_and_not_told_of) {
    OutputState s;
    s.asked(t0);
    CHECK(s.phase(kOff, t0) == P::Asked);
    CHECK(s.start(kOff, t0 + 1s) == Do::Refuse && s.stop(kOff, t0 + 1s) == Do::Refuse); // neither is known to be so
    CHECK(s.start(kError, t0 + 1s) == Do::Refuse);                                      // an earlier start's
    CHECK(s.stop(kBusy, t0 + 1s) == Do::Call);
    CHECK(s.start(kOff, t0 + 30s) == Do::Call);
    for (const Seen &seen : {kOff, kError}) CHECK(s.stop(seen, t0 + 30s) == Do::Refuse && s.stop(seen, t0 + 24h) == Do::Refuse);
    CHECK(s.stop(kOn, t0 + 30s) == Do::Call);
    s.asked(t0 + 60s);
    s.event(E::Starting, t0 + 70s);
    CHECK(s.phase(kOff, t0 + 95s) == P::Starting); // its own time
    s.event(E::Started, t0 + 96s);
    CHECK(s.phase(kOn, t0 + 500s) == P::On);
}

// OBS's own button offers a start again.
TEST(what_obs_has_visibly_given_up_is_over) {
    const Seen idle{false, false, false, true};
    OutputState asked;
    asked.asked(t0);
    CHECK(asked.phase(idle, t0 + 1s) == P::Off && asked.stop(idle, t0 + 1s) == Do::Nothing);
    asked.returned(t0 + 1s);
    CHECK(asked.start(idle, t0 + 15s) == Do::Refuse && asked.start(idle, t0 + 16s) == Do::Call);
    CHECK(asked.start(kOff, t0 + 16s) == Do::Refuse); // it may yet start
    OutputState starting;
    starting.event(E::Starting, t0);
    CHECK(starting.start(idle, t0 + 1s) == Do::Call && starting.stop(idle, t0 + 1s) == Do::Nothing);
    // The output itself comes first, and a button says nothing of a stop.
    for (const Seen &seen : {Seen{true, true, false, true}, Seen{false, true, false, true}}) CHECK(asked.phase(seen, t0 + 1s) != P::Off);
    OutputState stopping;
    stopping.event(E::Stopping, t0);
    CHECK(stopping.phase(idle, t0 + 1s) == P::Stopping);
}

// The server may not make OBS fail over and over.
TEST(a_failed_start_is_not_tried_again_for_a_while) {
    { // at once, with a dialog that was open for a minute
        OutputState s;
        s.asked(t0);
        s.returned(t0 + 60s);
        CHECK(!s.called(kOff, t0 + 60s));
        CHECK(s.start(kOff, t0 + 60s) == Do::Refuse && s.start(kOff, t0 + 74s) == Do::Refuse && s.start(kOff, t0 + 75s) == Do::Call);
        CHECK(s.stop(kOff, t0 + 61s) == Do::Nothing && s.start(kOn, t0 + 61s) == Do::Nothing);
    }
    for (const bool early : {true, false}) { // told of while the call runs, and later
        OutputState s;
        s.asked(t0);
        s.event(E::Starting, t0);
        if (early) s.event(E::Stopped, t0 + 1s);
        s.returned(t0 + 2s);
        if (!early) s.event(E::Stopped, t0 + 5s);
        CHECK(s.start(kOff, t0 + 16s) == Do::Refuse && s.start(kOff, t0 + 17s) == Do::Call);
    }
    { // only the output tells
        OutputState s;
        s.asked(t0);
        s.event(E::Starting, t0);
        s.returned(t0);
        CHECK(s.start(kError, t0 + 14s) == Do::Refuse && s.start(kError, t0 + 15s) == Do::Call);
    }
    { // each one anew
        OutputState s;
        for (const auto at : {0s, 15s, 30s}) {
            CHECK(s.start(kOff, t0 + at) == Do::Call);
            s.asked(t0 + at);
            s.returned(t0 + at);
            CHECK(!s.called(kOff, t0 + at) && s.start(kOff, t0 + at + 14s) == Do::Refuse);
        }
    }
    { // one that worked is none, however soon it ends
        OutputState s;
        s.asked(t0);
        s.event(E::Starting, t0);
        s.event(E::Started, t0);
        s.returned(t0);
        s.event(E::Stopped, t0 + 1s);
        CHECK(s.start(kOff, t0 + 1s) == Do::Call);
        OutputState untold;
        untold.asked(t0);
        untold.returned(t0);
        CHECK(untold.called(kOn, t0) && untold.start(kOff, t0 + 1s) == Do::Call);
    }
    { // nor is one the streamer made
        OutputState s;
        s.event(E::Starting, t0);
        s.event(E::Stopped, t0 + 1s);
        CHECK(s.start(kOff, t0 + 1s) == Do::Call);
    }
}

TEST(a_start_waits_after_a_stop) {
    OutputState s;
    s.event(E::Started, t0);
    s.stopAsked(t0 + 1s);
    s.event(E::Stopping, t0 + 1s);
    s.event(E::Stopped, t0 + 1s);
    CHECK(s.start(kOff, t0 + 2s) == Do::Refuse && s.start(kOff, t0 + 3s) == Do::Call);
    CHECK(s.stop(kOff, t0 + 2s) == Do::Nothing && s.start(kOn, t0 + 2s) == Do::Nothing); // the streamer's
    OutputState slow; // from its end
    slow.event(E::Started, t0);
    slow.stopAsked(t0);
    slow.event(E::Stopped, t0 + 20s);
    CHECK(slow.start(kOff, t0 + 21s) == Do::Refuse && slow.start(kOff, t0 + 22s) == Do::Call);
    slow.event(E::Started, t0 + 30s);
    slow.event(E::Stopped, t0 + 40s); // the streamer's own
    CHECK(slow.start(kOff, t0 + 40s) == Do::Call);
}

TEST(a_replay_is_saved_every_3_seconds_at_most) {
    OutputState s;
    CHECK(s.save(t0) && !s.save(t0) && !s.save(t0 + 2999ms));
    CHECK(s.save(t0 + 3s)); // a refused one does not count
    CHECK(!s.save(t0 + 5s) && s.save(t0 + 6s));
}

TEST(an_output_that_shows_at_once) {
    { // refused by OBS, in a dialog or without
        OutputState s;
        s.asked(t0);
        CHECK(!s.called(kOff, t0 + 4s) && s.phase(kOff, t0 + 4s) == P::Off);
    }
    { // started, and then failed
        OutputState s;
        s.asked(t0);
        s.event(E::Starting, t0);
        CHECK(!s.called(kError, t0 + 4s) && s.phase(kError, t0 + 4s) == P::Off);
        OutputState stopped;
        stopped.asked(t0);
        stopped.event(E::Starting, t0);
        stopped.event(E::Stopped, t0 + 1s);
        CHECK(!stopped.called(kOff, t0 + 1s));
    }
    { // on its way, or there
        OutputState s;
        s.asked(t0);
        s.event(E::Starting, t0);
        CHECK(s.called(kOff, t0) && s.phase(kOff, t0) == P::Starting);
        OutputState on;
        on.asked(t0);
        CHECK(on.called(kOn, t0) && on.phase(kOn, t0) == P::On);
        OutputState cam; // which tells of no STARTING
        cam.asked(t0);
        CHECK(cam.called(kBusy, t0) && cam.phase(kBusy, t0) == P::Starting && cam.start(kBusy, t0) == Do::Nothing);
    }
}

TEST(a_stop_asked_for_is_stopping) {
    OutputState s;
    s.event(E::Started, t0);
    s.stopAsked(t0 + 1s);
    CHECK(s.stop(kOn, t0 + 2s) == Do::Nothing && s.start(kOn, t0 + 2s) == Do::Refuse);
    CHECK(s.start(kOff, t0 + 2s) == Do::Refuse); // OBS has not told of the end
    CHECK(s.start(kOff, t0 + 6s) == Do::Call);   // and will not
}

// What the streamer did while no event was heard.
TEST(the_output_itself_comes_first) {
    OutputState s;
    CHECK(s.start(kOn, t0) == Do::Nothing && s.stop(kOn, t0) == Do::Call);
    CHECK(s.start(kOff, t0) == Do::Call); // and off again
    s.event(E::Started, t0);
    CHECK(s.phase(kOff, t0) == P::Off);
    OutputState busy;
    CHECK(busy.phase(kBusy, t0) == P::Starting && busy.stop(kBusy, t0) == Do::Call);
}

TEST(at_first_it_is_as_it_looks) {
    const std::pair<Seen, P> cases[] = {{kOff, P::Off}, {kError, P::Off}, {kOn, P::On}, {kBusy, P::Starting}};
    for (const auto &[seen, phase] : cases) CHECK(OutputState().phase(seen, t0) == phase);
    OutputState s; // that OBS was already streaming, and then stops
    CHECK(s.start(kOn, t0) == Do::Nothing);
    s.event(E::Stopping, t0);
    CHECK(s.start(kOn, t0) == Do::Refuse);
}

TEST(no_start_while_stopping_and_no_silent_stop) {
    const Seen all[] = {kOff, kError, kOn, kBusy, {true, false, false}, {true, false, true}, {false, true, true}, {true, true, true}};
    for (const Seen &seen : all)
        for (const E first : {E::Starting, E::Started, E::Stopping, E::Stopped})
            for (const E second : {E::Starting, E::Started, E::Stopping, E::Stopped})
                for (const auto wait : {0s, 1s, 40s}) {
                    const auto make = [&] {
                        OutputState s;
                        s.event(first, t0);
                        s.event(second, t0);
                        return s;
                    };
                    const P phase = make().phase(seen, t0 + wait);
                    const Do start = make().start(seen, t0 + wait), stop = make().stop(seen, t0 + wait);
                    CHECK((start == Do::Call) == (phase == P::Off));
                    const bool alive = seen.settled || seen.active;
                    CHECK((start == Do::Refuse) == (phase == P::Stopping || (phase == P::Starting && !alive)));
                    const bool untold = second == E::Starting && !seen.error; // gone by its time alone
                    CHECK((stop == Do::Nothing) == ((phase == P::Off && !untold) || phase == P::Stopping));
                    if (seen.active) CHECK(phase != P::Off);
                }
}

TEST(nothing_runs_while_obs_closes) {
    ExitGuard g;
    CHECK(!g.closing());
    g.tick(false);
    CHECK(!g.closing());
    g.close();
    CHECK(g.closing());
    for (int i = 0; i < 100; ++i) g.tick(true); // a question, however long
    CHECK(g.closing());
    for (int i = 0; i < 9; ++i) g.tick(false);
    CHECK(g.closing());
    g.tick(true); // another
    for (int i = 0; i < 9; ++i) g.tick(false);
    CHECK(g.closing());
    g.close(); // OBS tries again
    for (int i = 0; i < 9; ++i) g.tick(false);
    CHECK(g.closing());
    g.tick(false);
    CHECK(!g.closing());
}

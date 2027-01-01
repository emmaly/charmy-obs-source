// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/transition.h"
#include "tests/check.h"

#include <optional>
#include <string>

using namespace charmy;
using namespace std::chrono_literals;

static const MonotonicTime t0{std::chrono::hours(1)};

// Obs is OBS's side: what it has, and the events of each change.
struct Obs {
    TransitionChoice now{"Fade", 300};
    bool running = false;
    bool refuses = false; // as OBS 33 does while a transition runs
    TransitionRestore r;

    void apply(const TransitionSet &set) {
        if (set.name && !refuses) {
            now.name = *set.name;
            r.nameChanged(now.name);
        }
        if (set.duration) {
            now.duration = *set.duration;
            r.durationChanged(now.duration);
        }
    }
    bool begin(std::optional<std::string> name, std::optional<int> duration, MonotonicTime at) {
        const auto set = r.begin(now, name, duration, running, at);
        if (!set) return false;
        apply(*set);
        running = true;
        return true;
    }
    TransitionSet check(MonotonicTime at) {
        const TransitionSet set = r.check(now, running, at);
        apply(set);
        return set;
    }
    void streamer(const std::string &name) {
        now.name = name;
        r.nameChanged(name);
    }
    void streamer(int duration) {
        now.duration = duration;
        r.durationChanged(duration);
    }
    bool is(const std::string &name, int duration) const { return now.name == name && now.duration == duration; }
};

TEST(restores_after_stop) {
    Obs o;
    CHECK(o.begin("Stinger", 2000, t0) && o.is("Stinger", 2000) && o.r.pending());
    CHECK(o.check(t0 + 1ms).empty() && o.is("Stinger", 2000));
    CHECK(o.check(t0 + 1999ms).empty());
    o.running = false;
    CHECK(!o.check(t0 + 2s).empty() && o.is("Fade", 300) && !o.r.pending());
    CHECK(o.check(t0 + 3s).empty() && o.check(t0 + 60s).empty() && o.r.finish(o.now).empty()); // once
}

TEST(restores_only_what_was_set) {
    {
        Obs o;
        CHECK(o.begin("Stinger", std::nullopt, t0) && o.is("Stinger", 300));
        o.running = false;
        const auto set = o.check(t0 + 1s);
        CHECK(set.name == "Fade" && !set.duration);
    }
    {
        Obs o;
        CHECK(o.begin(std::nullopt, 900, t0) && o.is("Fade", 900));
        o.running = false;
        const auto set = o.check(t0 + 1s);
        CHECK(!set.name && set.duration == 300);
    }
    for (const bool same : {true, false}) { // nothing to set, and nothing to put back
        Obs o;
        CHECK(o.begin(same ? std::optional<std::string>("Fade") : std::nullopt, same ? std::optional(300) : std::nullopt, t0));
        CHECK(o.is("Fade", 300) && !o.r.pending());
        o.running = false;
        CHECK(o.check(t0 + 1s).empty());
    }
}

TEST(a_switch_that_starts_nothing_restores_at_once) {
    Obs o;
    CHECK(o.begin("Stinger", 2000, t0));
    o.running = false;
    CHECK(!o.check(t0).empty() && o.is("Fade", 300));
}

TEST(keeps_streamer_change) {
    { // the transition
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.streamer("Swipe");
        o.running = false;
        o.check(t0 + 2s);
        CHECK(o.is("Swipe", 300));
    }
    { // the duration
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.streamer(450);
        o.running = false;
        o.check(t0 + 2s);
        CHECK(o.is("Fade", 450));
    }
    { // both
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.streamer("Swipe");
        o.streamer(450);
        CHECK(!o.r.pending());
        o.running = false;
        CHECK(o.check(t0 + 2s).empty() && o.is("Swipe", 450));
    }
    { // away, and back to the ones set here, is the streamer's choice too
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.streamer("Swipe");
        o.streamer("Stinger");
        o.streamer(450);
        o.streamer(2000);
        o.running = false;
        CHECK(o.check(t0 + 2s).empty() && o.is("Stinger", 2000));
    }
    { // with no event told of
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.now = {"Swipe", 450};
        o.running = false;
        CHECK(o.check(t0 + 2s).empty() && o.is("Swipe", 450) && !o.r.pending());
    }
    { // with none told of, at the end
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        CHECK(o.r.finish({"Swipe", 450}).empty() && !o.r.pending());
    }
}

// OBS tells of no transition while it clears a collection.
TEST(no_transition_at_all_is_not_a_choice) {
    Obs o;
    CHECK(o.begin("Stinger", 2000, t0));
    o.r.nameChanged("");
    CHECK(o.r.pending());
    o.running = false;
    o.check(t0 + 1s);
    CHECK(o.is("Fade", 300));
}

// A change of collection is CHANGING, then CLEANUP. A rename or a duplicate has
// no CHANGING, and loads the same transitions again.
TEST(another_collection_gets_nothing_put_back) {
    { // what could not be put back at CHANGING
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.r.changing();
        o.r.cleared();
        CHECK(!o.r.pending());
        o.running = false;
        CHECK(o.check(t0 + 1s).empty() && o.is("Stinger", 2000)); // which the other may have too
    }
    { // a rename
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.r.cleared();
        o.running = false;
        o.check(t0 + 1s);
        CHECK(o.is("Fade", 300));
    }
    { // a change that OBS gave up, and then a rename
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.r.changing();
        CHECK(o.check(t0 + 1ms).empty());
        o.r.cleared();
        CHECK(o.r.pending());
    }
    { // or then another switch
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.r.changing();
        CHECK(o.begin("Stinger", 900, t0 + 1ms));
        o.r.cleared();
        CHECK(o.r.pending());
    }
}

TEST(restores_on_timeout) {
    Obs o;
    CHECK(o.begin("Stinger", 20'000, t0));
    CHECK(o.check(t0 + 24'999ms).empty());
    CHECK(!o.check(t0 + 25s).empty() && o.is("Fade", 300) && !o.r.pending());
}

TEST(finish_restores_now) {
    Obs o;
    CHECK(o.begin("Stinger", 2000, t0));
    const auto set = o.r.finish(o.now);
    CHECK(set.name == "Fade" && set.duration == 300 && !o.r.pending());
}

// OBS 33 ignores a new transition while one runs.
TEST(what_obs_did_not_take_is_tried_again) {
    Obs o;
    CHECK(o.begin("Stinger", 2000, t0));
    o.refuses = true;
    const auto set = o.check(t0 + 25s);
    CHECK(set.name == "Fade" && o.is("Stinger", 300));
    o.r.missed(set, o.now, t0 + 25s);
    CHECK(o.r.pending());
    CHECK(o.check(t0 + 26s).empty());
    o.refuses = false;
    o.running = false;
    const auto again = o.check(t0 + 27s);
    CHECK(again.name == "Fade" && !again.duration && o.is("Fade", 300) && !o.r.pending());
    // What it took is done.
    Obs p;
    CHECK(p.begin("Stinger", 2000, t0));
    p.running = false;
    const auto done = p.check(t0 + 1s);
    p.r.missed(done, p.now, t0 + 1s);
    CHECK(!p.r.pending());
}

TEST(second_switch_restores_first_choice) {
    { // after the first has stopped, and before anything was put back
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.running = false;
        CHECK(o.begin("Swipe", 700, t0 + 2s) && o.is("Swipe", 700));
        o.running = false;
        o.check(t0 + 3s);
        CHECK(o.is("Fade", 300));
    }
    { // of the same transition, while the first runs, with a new time to put back
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        CHECK(o.begin("Stinger", 700, t0 + 20s) && o.is("Stinger", 700));
        CHECK(o.check(t0 + 44s).empty());
        CHECK(!o.check(t0 + 45s).empty() && o.is("Fade", 300));
    }
    { // naming nothing: it is the streamer's own
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.running = false;
        CHECK(o.begin(std::nullopt, std::nullopt, t0 + 2s) && o.is("Fade", 300) && !o.r.pending());
    }
    { // naming nothing, while the first runs: the duration is, and the transition stays until it stops
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        CHECK(o.begin(std::nullopt, std::nullopt, t0 + 1s) && o.is("Stinger", 300) && o.r.pending());
        o.running = false;
        o.check(t0 + 2s);
        CHECK(o.is("Fade", 300));
    }
    { // the streamer's change between the two is the choice to put back
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.streamer("Wipe");
        o.streamer(450);
        o.running = false;
        CHECK(o.begin("Swipe", 700, t0 + 2s) && o.is("Swipe", 700));
        o.running = false;
        o.check(t0 + 3s);
        CHECK(o.is("Wipe", 450));
    }
    { // and with no event told of
        Obs o;
        CHECK(o.begin("Stinger", 2000, t0));
        o.now = {"Wipe", 450};
        o.running = false;
        CHECK(o.begin("Swipe", 700, t0 + 2s));
        o.running = false;
        o.check(t0 + 3s);
        CHECK(o.is("Wipe", 450));
    }
}

TEST(another_transition_waits_for_none) {
    Obs o;
    o.running = true;
    CHECK(!o.begin("Stinger", 2000, t0) && o.is("Fade", 300) && !o.r.pending());
    CHECK(o.begin("Fade", 2000, t0) && o.is("Fade", 2000)); // the same one can
    CHECK(!o.begin("Stinger", 900, t0) && o.is("Fade", 2000)); // and nothing of it is done
    o.running = false;
    o.check(t0 + 1s);
    CHECK(o.is("Fade", 300));
}

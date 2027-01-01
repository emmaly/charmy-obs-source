// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/settle.h"
#include "core/watchstate.h"
#include "tests/check.h"

#include <chrono>
#include <limits>
#include <string>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;

static const MonotonicTime t0{};
static const ItemPlace kHere{10, 20, 1, 1, 0, 0, 0, 0};

static std::string uuid(int i) { return "u" + std::to_string(i); }

TEST(settle_one_after_stillness) {
    Settle<double> s;
    CHECK(!s.next() && !s.ready(t0));
    for (int ms = 0; ms <= 10000; ms += 20) {
        CHECK(!s.put("mic", ms, ms + 20, t0 + std::chrono::milliseconds(ms)));
        CHECK(!s.ready(t0 + std::chrono::milliseconds(ms)));
    }
    CHECK(s.next() == t0 + 10500ms);
    CHECK(!s.take(t0 + 10499ms));
    CHECK(s.ready(t0 + 10500ms));
    const auto got = s.take(t0 + 10500ms);
    CHECK(got && got->key == "mic" && got->value == 10020);
    CHECK(!s.take(t0 + 1h) && s.size() == 0);
}

TEST(settle_previous_is_before) {
    Settle<double> s;
    CHECK(!s.put("mic", 50, 60, t0));
    CHECK(!s.put("mic", 60, 70, t0 + 100ms));
    const auto got = s.take(t0 + 600ms);
    CHECK(got && got->previous == 50 && got->value == 70);
    CHECK(!s.put("mic", 70, 80, t0 + 700ms)); // a new change
    const auto next = s.take(t0 + 1200ms);
    CHECK(next && next->previous == 70 && next->value == 80);
}

TEST(settle_back_where_it_began_is_nothing) {
    Settle<double> s;
    CHECK(!s.put("mic", 50, 60, t0));
    CHECK(!s.put("mic", 60, 50, t0 + 100ms));
    CHECK(!s.put("cam", 1, 2, t0 + 150ms));
    CHECK(s.ready(t0 + 1s));
    const auto got = s.take(t0 + 1s);
    CHECK(got && got->key == "cam");
    CHECK(!s.ready(t0 + 1s) && s.size() == 0);
}

TEST(settle_is_bounded) {
    Settle<int> s;
    for (int i = 0; i < 256; ++i) CHECK(!s.put(uuid(i), 0, 1, t0 + std::chrono::milliseconds(i)));
    CHECK(!s.put(uuid(0), 1, 2, t0 + 300ms)); // no longer the stillest
    const auto out = s.put("more", 0, 1, t0 + 301ms);
    CHECK(out && out->key == uuid(1) && out->previous == 0 && out->value == 1);
    CHECK(s.size() == 256);
    CHECK(!s.put(uuid(2), 1, 0, t0 + 2ms)); // back where it began
    for (int i = 3; i < 256; ++i) CHECK(!s.put(uuid(i), 1, 2, t0 + 400ms));
    CHECK(!s.put(uuid(0), 2, 3, t0 + 400ms) && !s.put("more", 1, 2, t0 + 400ms));
    CHECK(!s.put("yet more", 0, 1, t0 + 401ms)); // it left, and there is nothing to tell of it
    CHECK(s.size() == 256);
    s.clear();
    CHECK(s.size() == 0 && !s.take(t0 + 1h));
}

TEST(settle_forgets_only_what_it_is_told_to) {
    Settle<int> s;
    CHECK(!s.put("mic", 50, 60, t0));
    CHECK(!s.put("cam", 1, 2, t0));
    s.forget([](const auto &one) { return one.key == "cam"; });
    CHECK(s.size() == 1 && s.holds("mic") && !s.holds("cam"));
    const auto got = s.take(t0 + 500ms);
    CHECK(got && got->key == "mic" && !s.take(t0 + 1s));
}

TEST(rate_30) {
    RateLimit r(kEventsPerSecond, kEventBurst);
    int taken = 0;
    for (int ms = 0; ms < 1000; ++ms)
        for (int i = 0; i < 5; ++i) taken += r.take(t0 + std::chrono::milliseconds(ms));
    CHECK(taken >= 59 && taken <= 60); // the burst, and a second of the rate

    // What the rate refuses waits, and still says its last value.
    RateLimit one(1, 1);
    Settle<int> s;
    CHECK(!s.put("a", 0, 1, t0));
    CHECK(!s.put("b", 0, 1, t0 + 1ms));
    const auto send = [&](MonotonicTime now) {
        std::vector<std::string> out;
        while (s.ready(now) && one.take(now)) out.push_back(s.take(now)->key);
        return out;
    };
    CHECK(send(t0 + 1s) == std::vector<std::string>{"a"});
    CHECK(!s.put("b", 1, 2, t0 + 1s));
    CHECK(s.size() == 1);
    CHECK(send(t0 + 2s) == std::vector<std::string>{"b"});
}

TEST(no_change_is_nothing) {
    WatchState w;
    w.scene("s1");
    w.mute("mic", false);
    w.volume("mic", 50);
    w.text("txt", "a");
    w.shown("s1", 1, "cam", true);
    w.place("s1", 1, "cam", kHere);
    w.order("s1", {"cam", "mic"});
    w.filter("cam", "f", true);
    for (int i = 0; i < 2; ++i) {
        CHECK(!w.scene("s1"));
        CHECK(!w.mute("mic", false));
        CHECK(!w.volume("mic", 50));
        CHECK(!w.text("txt", "a"));
        CHECK(!w.shown("s1", 1, "cam", true));
        CHECK(!w.place("s1", 1, "cam", kHere));
        CHECK(!w.order("s1", {"cam", "mic"}));
        CHECK(!w.filter("cam", "f", true));
    }
    CHECK(w.scene("s2") == "s1");
    CHECK(w.mute("mic", true));
    CHECK(w.volume("mic", 60) == 50.0);
    CHECK(w.text("txt", "b") == "a");
    CHECK(w.shown("s1", 1, "cam", false));
    ItemPlace turned = kHere;
    turned[4] = 90;
    CHECK(w.place("s1", 1, "cam", turned) == kHere);
    CHECK(w.order("s1", {"mic", "cam"}) == std::vector<std::string>{"cam", "mic"});
    CHECK(w.filter("cam", "f", false));
    CHECK(!w.mute("mic", true) && !w.volume("mic", 60) && !w.text("txt", "b"));

    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(!w.volume("mic", nan));
    CHECK(w.volume("mic", 61) == 60.0);
    turned[0] = nan;
    CHECK(!w.place("s1", 1, "cam", turned));
}

TEST(media_starts_again_is_a_change) {
    WatchState w;
    w.media("clip", false);
    CHECK(w.mediaStarted("clip"));
    CHECK(w.mediaStarted("clip")); // after a scene switch that OBS said nothing of
    CHECK(w.mediaEnded("clip"));
    CHECK(!w.mediaEnded("clip"));
    w.media("clip", true);
    CHECK(w.mediaEnded("clip"));
}

TEST(baseline_tells_nothing) {
    WatchState w;
    w.mute("mic", false);
    w.text("txt", "a");
    w.media("clip", true);
    w.scene("s1");
    w.baseline();
    CHECK(!w.scene("s2"));
    CHECK(!w.mute("mic", true));
    CHECK(!w.volume("mic", 1));
    CHECK(!w.text("txt", "b"));
    CHECK(!w.shown("s1", 1, "cam", true));
    CHECK(!w.place("s1", 1, "cam", kHere));
    CHECK(!w.order("s1", {"cam"}));
    CHECK(!w.filter("cam", "f", true));
    CHECK(!w.mediaEnded("clip"));
    CHECK(!WatchState().mediaStarted("clip"));
    CHECK(w.text("txt", "c") == "b"); // but the next one is told
}

TEST(narrow_forgets_text) {
    WatchState w;
    w.text("txt", "secret");
    w.text("other", "o");
    w.mute("txt", false);
    w.forget("txt", Row::SeeText);
    CHECK(!w.text("txt", "new"));
    CHECK(w.text("other", "p") == "o");
    CHECK(w.mute("txt", true));
    w.forget("txt", Row::SeeAudio);
    CHECK(!w.mute("txt", false));
    CHECK(w.text("txt", "newer") == "new");
}

// Allowed again before anything left: what it was before is not known.
TEST(narrow_and_regrant_tell_nothing_from_before) {
    WatchState w;
    Settle<double> s;
    w.volume("mic", 50);
    CHECK(!s.put("mic", *w.volume("mic", 60), 60, t0));
    w.text("txt", "secret");
    w.forget("mic", Row::SeeAudio);
    w.forget("txt", Row::SeeText);
    s.clear();
    CHECK(!s.take(t0 + 1s));
    CHECK(!w.volume("mic", 70) && !w.text("txt", "new"));
    CHECK(w.volume("mic", 80) == 70.0 && w.text("txt", "newer") == "new");
}

TEST(narrow_forgets_each_row) {
    WatchState w;
    w.scene("s1");
    w.volume("cam", 1);
    w.shown("s1", 1, "cam", true);
    w.place("s1", 1, "cam", kHere);
    w.shown("s1", 2, "mic", true);
    w.order("s1", {"cam", "mic", "txt"});
    w.filter("cam", "f", true);
    w.media("cam", true);
    for (const Row row : {Row::SeeScenes, Row::SeeSources, Row::SeeAudio, Row::SeeFilters, Row::SeeMedia}) w.forget("cam", row);
    CHECK(!w.volume("cam", 2));
    CHECK(!w.shown("s1", 1, "cam", false));
    ItemPlace moved = kHere;
    moved[0] = 11;
    CHECK(!w.place("s1", 1, "cam", moved));
    CHECK(w.shown("s1", 2, "mic", false));
    CHECK(w.order("s1", {"txt", "cam", "mic"}) == std::vector<std::string>{"mic", "txt"});
    CHECK(!w.filter("cam", "f", false));
    CHECK(!w.mediaEnded("cam"));
    w.forget("s1", Row::SeeScenes);
    CHECK(w.scene("s2") == ""); // a change still, from a scene it does not say
    w.forget("s2", Row::Count);
    CHECK(w.scene("s3") == "s2");
}

TEST(keep_forgets_what_is_gone) {
    WatchState w;
    w.mute("a", false);
    w.mute("b", false);
    w.shown("s1", 1, "a", true);
    w.shown("gone", 1, "a", true);
    w.filter("b", "f", true);
    w.keep({"a", "s1"});
    CHECK(w.mute("a", true));
    CHECK(!w.mute("b", true));
    CHECK(w.shown("s1", 1, "a", false));
    CHECK(!w.shown("gone", 1, "a", false));
    CHECK(!w.filter("b", "f", false));
}

TEST(keep_forgets_every_kind) {
    const std::vector<std::string> ab{"a", "b"}, ba{"b", "a"};
    ItemPlace there = kHere;
    there[0] = 11;
    for (const std::string id : {"a", "gone"}) {
        const bool kept = id == "a";
        WatchState w;
        w.volume(id, 1);
        w.text(id, "x");
        w.media(id, true);
        w.order(id, ab);
        w.place(id, 1, "a", kHere); // the holder goes
        w.shown("s1", 2, id, true); // and here the source does
        w.place("s1", 2, id, kHere);
        w.keep({"a", "s1"});
        CHECK(w.volume(id, 2).has_value() == kept);
        CHECK(w.text(id, "y").has_value() == kept);
        CHECK(w.mediaEnded(id) == kept);
        CHECK(w.order(id, ba).has_value() == kept);
        CHECK(w.place(id, 1, "a", there).has_value() == kept);
        CHECK(w.shown("s1", 2, id, false) == kept);
        CHECK(w.place("s1", 2, id, there).has_value() == kept);
    }
}

TEST(keep_only_what_is_in_its_place) {
    WatchState w;
    ItemPlace there = kHere;
    there[0] = 11;
    for (const std::int64_t item : {1, 2}) {
        w.shown("s1", item, "cam", true);
        w.place("s1", item, "cam", kHere);
    }
    w.filter("cam", "f1", true);
    w.filter("cam", "f2", true);
    w.keepOnly({{"s1", 1}}, {{"cam", "f1"}});
    CHECK(w.shown("s1", 1, "cam", false) && !w.shown("s1", 2, "cam", false));
    CHECK(w.place("s1", 1, "cam", there) && !w.place("s1", 2, "cam", there));
    CHECK(w.filter("cam", "f1", false) && !w.filter("cam", "f2", false));
}

TEST(narrowing_another_scene_leaves_the_program) {
    WatchState w;
    w.scene("s1");
    w.forget("s9", Row::SeeScenes);
    CHECK(w.scene("s2") == "s1");
}

// OBS gave an item's ID to another source's.
TEST(another_source_in_an_item_is_a_baseline) {
    WatchState w;
    ItemPlace there = kHere;
    there[0] = 11;
    w.shown("s1", 1, "cam", true);
    w.place("s1", 1, "cam", kHere);
    CHECK(!w.shown("s1", 1, "mic", false) && !w.place("s1", 1, "mic", there));
    CHECK(w.shown("s1", 1, "mic", true) && w.place("s1", 1, "mic", kHere) == there);
}

TEST(watchstate_is_bounded) {
    WatchState w;
    for (std::size_t i = 0; i < WatchState::kMost; ++i) w.mute(uuid(static_cast<int>(i)), false);
    CHECK(!w.mute("more", false));
    CHECK(!w.mute("more", true)); // it is not held
    CHECK(w.mute(uuid(0), true));

    // A text is held as an event says it.
    std::string text(1'000'000, 'a');
    w.text("txt", text);
    text.back() = 'b';
    CHECK(!w.text("txt", text));
    CHECK(!w.text("txt", std::string(100'000, '\x01') + text));
    CHECK(w.text("txt", "x") == std::string(2000, 'a'));
}

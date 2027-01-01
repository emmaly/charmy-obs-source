// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/animate.h"
#include "tests/check.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;
using wire::Code;
using Form = Inventory::Form;
using Moves = std::vector<Animator::Move>;

static const MonotonicTime t0{std::chrono::hours(1)};

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

struct Rig {
    Permissions p;
    std::string coll, other;
    Inventory raw;
    Animator a;

    Rig() {
        p.bindChannel("https://ch.army", "42");
        coll = p.collectionId("Main");
        other = p.collectionId("Other");
        for (const Row r : {Row::Show, Row::Transform, Row::Audio}) CHECK(p.set(coll, r, Choice::All));
        raw.collection = "Main";
        raw.items = {
            {"u-live", "Live", "scene", Form::Scene, false, false, {}, {}},
            {"u-next", "Next", "scene", Form::Scene, false, false, {}, {}},
            {"u-a", "A", "ffmpeg_source", Form::Source, true, true, {{"u-live", 1}, {"u-next", 1}}, {}},
            {"u-b", "B", "ffmpeg_source", Form::Source, true, true, {{"u-live", 2}}, {}},
        };
        for (int i = 0; i < 70; ++i)
            raw.items.push_back({"u-" + std::to_string(i), "N", "image_source", Form::Source, false, false, {{"u-live", 100 + i}}, {}});
    }

    std::optional<Place> place(Operation op, const std::string &source, const std::string &holder = "", std::int64_t item = 0,
                               const std::string &program = "u-live") const {
        Command c;
        c.op = op;
        c.collection = coll;
        c.source = source;
        c.holder = holder;
        if (item) c.item = item;
        const ResolvedInventory inv = resolve(raw);
        const auto cleared = charmy::clear(c, p, inv, coll);
        if (!std::holds_alternative<Cleared>(cleared)) return std::nullopt;
        auto found = placeOf(inv, std::get<Cleared>(cleared), program);
        if (Place *at = std::get_if<Place>(&found)) return std::move(*at);
        return std::nullopt;
    }
    std::optional<Code> start(Operation op, const std::string &source, const Moves &moves, std::chrono::milliseconds over,
                              MonotonicTime now = t0, const std::string &id = "c-1") {
        const auto at = place(op, source);
        CHECK(at.has_value());
        if (!at) return Code::NotFound;
        return a.start(*at, moves, over, now, id);
    }
    std::vector<Animator::Value> tick(MonotonicTime now) {
        const ResolvedInventory inv = resolve(raw);
        return a.tick(now, {p, inv, coll});
    }
    // one gives the only value of a tick.
    double one(MonotonicTime now) {
        const auto values = tick(now);
        CHECK(values.size() == 1);
        return values.empty() ? std::numeric_limits<double>::quiet_NaN() : values[0].value;
    }
    void stopRefused() {
        const ResolvedInventory inv = resolve(raw);
        a.stopRefused({p, inv, coll});
    }
};

TEST(ends_on_target) {
    Rig r;
    const double target = 33.3; // not a sum of the steps
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 100, target}}, 1000ms));
    CHECK(r.one(t0) == 100);
    CHECK(near(r.one(t0 + 250ms), 100 - 66.7 * 0.25));
    CHECK(near(r.one(t0 + 500ms), 100 - 66.7 * 0.5));
    CHECK(r.one(t0 + 999ms) != target && !r.a.empty());
    const auto values = r.tick(t0 + 1000ms);
    CHECK(values.size() == 1 && values[0].value == target && values[0].property == Property::Opacity);
    CHECK(values.size() == 1 && values[0].place->source == "u-a" && values[0].place->op == Operation::Opacity);
    CHECK(r.a.empty() && r.tick(t0 + 1001ms).empty());
    // Every frame of one, whatever the ticks.
    for (const auto step : {1ms, 7ms, 16ms, 333ms}) {
        CHECK(!r.start(Operation::Rotate, "u-a", {{Property::Rotation, -0.1, 360}}, 1000ms));
        double last = -1;
        for (MonotonicTime now = t0; !r.a.empty(); now += step) {
            const double v = r.one(now);
            CHECK(v >= last && v <= 360);
            last = v;
        }
        CHECK(last == 360);
    }
}

TEST(no_time_gives_the_target_at_the_next_tick) {
    for (const auto over : {0ms, -5ms}) {
        Rig r;
        CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 1, 2}}, over));
        CHECK(r.one(t0) == 2 && r.a.empty());
    }
}

TEST(a_clock_going_back_stays_at_the_start) {
    Rig r;
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 10, 20}}, 1000ms));
    CHECK(r.one(t0 - 5s) == 10);
    CHECK(r.one(t0 + 500ms) == 15);
}

TEST(newer_replaces) {
    Rig r;
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
    CHECK(r.one(t0 + 400ms) == 40);
    // From what the last tick gave, not from what the caller read, or the time.
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 77, 0}}, 1000ms, t0 + 500ms));
    CHECK(r.a.size() == 1);
    CHECK(r.one(t0 + 500ms) == 40);
    CHECK(r.one(t0 + 1000ms) == 20); // the older one's end is not given
    CHECK(r.one(t0 + 1500ms) == 0 && r.a.empty());

    // Before any tick, from where the older one was to start.
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 5, 100}}, 1000ms));
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 77, 0}}, 1000ms));
    CHECK(r.one(t0) == 5);
    r.a.clear();
    // One that has ended is not there to go on from.
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 77, 0}}, 1000ms));
    CHECK(r.one(t0) == 77);
}

TEST(a_value_is_its_commands) {
    Rig r;
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 100}, {Property::Y, 0, 200}}, 1000ms));
    CHECK(!r.start(Operation::Position, "u-a", {{Property::Y, 0, 50}}, 1000ms, t0, "c-2")); // replaces that one
    const auto values = r.tick(t0 + 500ms);
    CHECK(values.size() == 2);
    for (const auto &v : values) CHECK(v.id == (v.property == Property::X ? "c-1" : "c-2"));
}

// A key is the property and the source, or the holder and item.
TEST(other_keys_go_on) {
    Rig r;
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
    CHECK(!r.start(Operation::Opacity, "u-b", {{Property::Opacity, 0, 100}}, 1000ms));
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, 0, 1}}, 1000ms));
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 100}, {Property::Y, 0, 200}}, 1000ms));
    const auto copy = r.place(Operation::Position, "u-a", "u-next", 1); // the same item ID elsewhere
    CHECK(copy && !r.a.start(*copy, {{Property::X, 0, 300}}, 1000ms, t0, "c-1"));
    CHECK(!r.start(Operation::Rotate, "u-a", {{Property::Rotation, 0, 90}}, 1000ms));
    CHECK(!r.start(Operation::Scale, "u-a", {{Property::ScaleX, 0, 1}, {Property::ScaleY, 1, 2}}, 1000ms));
    CHECK(r.a.size() == 9);

    // A newer x leaves y as it was.
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 9, 0}}, 100ms));
    CHECK(r.a.size() == 9);
    std::size_t xs = 0, ys = 0;
    for (const auto &v : r.tick(t0 + 500ms)) {
        if (v.property == Property::X && v.place->item == 1) xs += v.value == (v.place->holder == "u-live" ? 0 : 150);
        if (v.property == Property::Y) ys += v.value == 100 && v.place->holder == "u-live";
    }
    CHECK(xs == 2 && ys == 1);
}

TEST(narrow_stops_animation) {
    const auto started = [](Rig &r) {
        CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
        CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, 0, 1}}, 1000ms));
        CHECK(r.tick(t0 + 100ms).size() == 2);
    };
    const auto onlyVolume = [](const std::vector<Animator::Value> &v) { return v.size() == 1 && v[0].property == Property::Volume; };
    { // at the next tick, also when it would be the last
        Rig r;
        started(r);
        CHECK(r.p.set(r.coll, Row::Transform, Choice::Off));
        CHECK(onlyVolume(r.tick(t0 + 1000ms)));
        CHECK(r.p.set(r.coll, Row::Transform, Choice::All)); // it is gone, not held back
        CHECK(r.tick(t0 + 1001ms).empty());
    }
    { // at once, and allowing it again brings nothing back
        Rig r;
        started(r);
        CHECK(r.p.set(r.coll, Row::Transform, Choice::Off));
        r.stopRefused();
        CHECK(r.a.size() == 1);
        CHECK(r.p.set(r.coll, Row::Transform, Choice::All));
        CHECK(onlyVolume(r.tick(t0 + 200ms)));
    }
    { // chosen, and this one unticked
        Rig r;
        started(r);
        CHECK(r.p.choose(r.coll, Row::Transform, "u-a", true) && r.p.set(r.coll, Row::Transform, Choice::Chosen));
        r.stopRefused();
        CHECK(r.a.size() == 2);
        CHECK(r.p.choose(r.coll, Row::Transform, "u-a", false));
        r.stopRefused();
        CHECK(r.a.size() == 1);
    }
    { // of a kind that no longer fits
        Rig r;
        started(r);
        r.raw.items[2].audio = false;
        CHECK(r.tick(t0 + 200ms).size() == 1);
    }
}

TEST(pause_stops_all) {
    for (const bool tick : {true, false}) {
        Rig r;
        CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
        CHECK(!r.start(Operation::Position, "u-b", {{Property::X, 0, 100}, {Property::Y, 0, 100}}, 1000ms));
        CHECK(r.a.size() == 3);
        r.p.setPaused(true);
        if (tick) CHECK(r.tick(t0 + 100ms).empty());
        else r.stopRefused();
        CHECK(r.a.empty());
        r.p.setPaused(false);
        CHECK(r.tick(t0 + 200ms).empty());
    }
    Rig r;
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
    r.p.unbind();
    CHECK(r.tick(t0 + 100ms).empty() && r.a.empty());
    Rig c;
    CHECK(!c.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
    c.a.clear();
    CHECK(c.a.empty() && c.tick(t0 + 100ms).empty());
}

// Each tick is checked with what is there then.
TEST(what_is_gone_stops) {
    const auto started = [](Rig &r) {
        CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 100}}, 1000ms));
        CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
        CHECK(!r.start(Operation::Opacity, "u-b", {{Property::Opacity, 0, 100}}, 1000ms));
        CHECK(r.tick(t0 + 100ms).size() == 3);
    };
    { // the source
        Rig r;
        started(r);
        r.raw.items.erase(r.raw.items.begin() + 2);
        const auto v = r.tick(t0 + 200ms);
        CHECK(v.size() == 1 && v[0].place->source == "u-b" && r.a.size() == 1);
    }
    { // the item, and the source is in another scene still
        Rig r;
        started(r);
        r.raw.items[2].in = {{"u-next", 1}};
        for (const auto &v : r.tick(t0 + 200ms)) CHECK(v.property == Property::Opacity);
        CHECK(r.a.size() == 2);
    }
    { // the item's ID is another source's now
        Rig r;
        started(r);
        r.raw.items[2].in = {{"u-next", 1}};
        r.raw.items[3].in.push_back({"u-live", 1});
        r.stopRefused();
        CHECK(r.a.size() == 2);
    }
    { // the source is not the one by that name any more
        Rig r;
        started(r);
        r.raw.items[2].name = "A, renamed";
        const auto v = r.tick(t0 + 200ms);
        CHECK(v.size() == 1 && v[0].place->source == "u-b" && r.a.size() == 1);
        r.raw.items[2].name = "A"; // and back
        r.raw.items[0].name = "Live, renamed"; // its scene is not it
        CHECK(r.tick(t0 + 300ms).size() == 1);
        r.raw.items[3].name = "";
        r.stopRefused();
        CHECK(r.a.empty());
    }
    { // the collection
        Rig r;
        started(r);
        const ResolvedInventory inv = resolve(r.raw);
        CHECK(r.a.tick(t0 + 200ms, {r.p, inv, r.other}).empty() && r.a.empty());
    }
    { // the inventory is another collection's
        Rig r;
        started(r);
        r.raw.collection = "Other";
        r.stopRefused();
        CHECK(r.a.empty());
    }
}

// An item named by its source alone stays the one found at the start: when the
// program scene changes, or gets a second copy, it neither moves to another nor
// stops.
TEST(an_item_found_at_the_start_is_kept) {
    Rig r;
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 100}}, 1000ms)); // no holder or item
    r.raw.items[2].in.push_back({"u-live", 50});
    const auto v = r.tick(t0 + 500ms);
    CHECK(v.size() == 1 && v[0].place->holder == "u-live" && v[0].place->item == 1 && v[0].value == 50);
}

TEST(a_place_is_stopped_alone) {
    Rig r;
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 1}, {Property::Y, 0, 1}}, 1000ms));
    CHECK(!r.start(Operation::Rotate, "u-a", {{Property::Rotation, 0, 1}}, 1000ms));
    CHECK(!r.start(Operation::Position, "u-b", {{Property::X, 0, 1}}, 1000ms));
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 1}}, 1000ms));
    const auto at = r.place(Operation::Position, "u-a"), copy = r.place(Operation::Position, "u-a", "u-next", 1);
    const auto b = r.place(Operation::Position, "u-b");
    CHECK(at && copy && b && at->name() == "A");
    if (!at || !copy || !b) return;
    r.a.stop(*copy);
    r.a.stop(*at, Property::Rotation); // which the operation does not move
    CHECK(r.a.size() == 5);
    r.a.stop(*at);
    const auto left = r.tick(t0 + 500ms);
    CHECK(left.size() == 3 && left[0].property == Property::Rotation && left[1].property == Property::X &&
          left[1].place->source == "u-b" && left[2].property == Property::Opacity);
}

TEST(limit_64) {
    Rig r;
    for (int i = 0; i < 63; ++i)
        CHECK(!r.start(Operation::Opacity, "u-" + std::to_string(i), {{Property::Opacity, 0, 100}}, 1000ms));
    CHECK(r.start(Operation::Position, "u-a", {{Property::X, 0, 1}, {Property::Y, 0, 1}}, 1000ms) == Code::Failed);
    CHECK(r.a.size() == 63); // neither of the two
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 1}}, 1000ms));
    CHECK(r.a.size() == 64);
    CHECK(r.start(Operation::Opacity, "u-65", {{Property::Opacity, 0, 100}}, 1000ms) == Code::Failed);
    CHECK(r.start(Operation::Position, "u-a", {{Property::X, 0, 50}, {Property::Y, 0, 1}}, 1000ms) == Code::Failed);
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 0, 2}}, 1000ms)); // a key already held
    const auto v = r.tick(t0 + 1000ms);
    CHECK(v.size() == 64 && v.back().property == Property::X && v.back().value == 2);
    CHECK(r.a.empty());
    CHECK(!r.start(Operation::Opacity, "u-65", {{Property::Opacity, 0, 100}}, 1000ms));
}

TEST(clock_jump) {
    Rig r;
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 70}}, 30'000ms));
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, 0, 0.3}}, 50ms));
    CHECK(r.tick(t0 + 10ms).size() == 2);
    const auto v = r.tick(t0 + 10ms + 60s);
    CHECK(v.size() == 2 && v[0].value == 70 && v[1].value == 0.3);
    CHECK(r.a.empty());
}

TEST(only_the_operations_own_properties) {
    const std::pair<Operation, std::vector<Property>> own[] = {
        {Operation::Opacity, {Property::Opacity}}, {Operation::Volume, {Property::Volume}},
        {Operation::Position, {Property::X, Property::Y}}, {Operation::Scale, {Property::ScaleX, Property::ScaleY}},
        {Operation::Rotate, {Property::Rotation}}, {Operation::Show, {}}, {Operation::Mute, {}},
    };
    for (const auto &[op, properties] : own)
        for (int i = 0; i <= static_cast<int>(Property::Rotation) + 1; ++i) {
            Rig r;
            const auto property = static_cast<Property>(i);
            const bool ok = std::find(properties.begin(), properties.end(), property) != properties.end();
            CHECK(r.start(op, "u-a", {{property, 0, 1}}, 100ms) == (ok ? std::nullopt : std::optional(Code::Failed)));
            CHECK(r.a.empty() == !ok);
        }
    Rig r;
    CHECK(r.start(Operation::Position, "u-a", {{Property::X, 0, 1}, {Property::Volume, 0, 1}}, 100ms) == Code::Failed);
    CHECK(r.start(Operation::Position, "u-a", {}, 100ms) == Code::Failed);
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    for (const double d : {inf, -inf, nan}) {
        CHECK(r.start(Operation::Position, "u-a", {{Property::X, d, 1}}, 100ms) == Code::Failed);
        CHECK(r.start(Operation::Position, "u-a", {{Property::X, 0, 1}, {Property::Y, 1, d}}, 100ms) == Code::Failed);
    }
    CHECK(r.a.empty());
}

TEST(one_call_moves_a_property_once) {
    Rig r;
    CHECK(r.start(Operation::Position, "u-a", {{Property::X, 0, 1}, {Property::X, 0, 2}}, 100ms) == Code::Failed);
    CHECK(r.start(Operation::Position, "u-a", {{Property::X, 0, 1}, {Property::Y, 0, 1}, {Property::X, 0, 2}}, 100ms) == Code::Failed);
    CHECK(r.start(Operation::Opacity, "u-a", {{Property::Opacity, 5, 6}, {Property::Opacity, 5, 6}}, 100ms) == Code::Failed);
    CHECK(r.a.empty());
    // What was moving goes on as it was.
    CHECK(!r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 100}}, 1000ms));
    CHECK(r.start(Operation::Opacity, "u-a", {{Property::Opacity, 0, 5}, {Property::Opacity, 0, 6}}, 10ms) == Code::Failed);
    CHECK(r.one(t0 + 500ms) == 50);
}

TEST(far_numbers_stay_finite) {
    Rig r;
    const double most = std::numeric_limits<double>::max();
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, -most, most}}, 1000ms));
    CHECK(r.one(t0 + 500ms) == 0);
    CHECK(r.one(t0 + 1000ms) == most);
    CHECK(!r.start(Operation::Position, "u-a", {{Property::X, 1, 2}}, std::chrono::milliseconds::max()));
    CHECK(r.one(t0 + 1h) >= 1);
}

TEST(volume_percent_is_cubic) {
    CHECK(volumeFromPercent(0) == 0 && volumeFromPercent(50) == 0.125 && volumeFromPercent(100) == 1);
    CHECK(near(volumeFromPercent(25), 0.015625));
    CHECK(volumeFromDb(0) == 1 && near(volumeFromDb(-20), 0.1) && near(volumeFromDb(20), 10));
    CHECK(near(volumeFromDb(-6.5), std::pow(10, -6.5 / 20)));
    CHECK(volumeFromDb(-100) > 0);
}

TEST(a_volume_moves_along_the_fader) {
    Rig r;
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, 1, 0}}, 1000ms));
    CHECK(near(r.one(t0), 1));
    CHECK(near(r.one(t0 + 500ms), 0.125)); // half the fader
    CHECK(near(r.one(t0 + 750ms), 0.015625));
    CHECK(r.one(t0 + 1000ms) == 0);

    // A dB target is a place on the fader, and then exactly itself.
    const double target = volumeFromDb(-18);
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, 0, target}}, 1000ms));
    CHECK(near(r.one(t0 + 500ms), target / 8));
    CHECK(r.one(t0 + 1000ms) == target);

    // Above the top, only the last value is.
    const double loud = volumeFromDb(6);
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, 0.125, loud}}, 1000ms));
    CHECK(near(r.one(t0 + 500ms), 0.75 * 0.75 * 0.75));
    CHECK(r.one(t0 + 999ms) <= 1);
    CHECK(r.one(t0 + 1000ms) == loud && loud > 1);
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, loud, 0}}, 1000ms));
    CHECK(near(r.one(t0), 1));
    CHECK(near(r.one(t0 + 500ms), 0.125));
    // Two above the top: at the top while it moves.
    r.a.clear();
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, loud, 3}}, 1000ms));
    CHECK(r.one(t0 + 500ms) == 1 && r.one(t0 + 1000ms) == 3);
    CHECK(near(percentFromVolume(volumeFromPercent(37)), 37) && percentFromVolume(0) == 0 && percentFromVolume(loud) == 100);
    // OBS gives no volume under 0. One would be the bottom.
    CHECK(!r.start(Operation::Volume, "u-a", {{Property::Volume, -1, 1}}, 1000ms));
    CHECK(r.one(t0) == 0);
}

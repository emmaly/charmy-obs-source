// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/motion.h"
#include "tests/check.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;
using wire::Code;
using Form = Inventory::Form;
using E = Motion::Event;
using Values = std::vector<std::pair<Property, double>>;
using Moves = std::vector<Animator::Move>;

static const MonotonicTime t0{std::chrono::hours(1)};
static constexpr double kMost = std::numeric_limits<float>::max() / 4.0; // of a position
static const double kInf = std::numeric_limits<double>::infinity(), kNan = std::numeric_limits<double>::quiet_NaN();

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

// Group is a group as OBS has it. frame is what OBS does as it draws: the
// children move so that the leftmost is at 0, and the group the other way, so
// that nothing is seen to move.
struct Group {
    std::vector<double> x; // of the children; the first is the one that moves
    double at = 1000;
    void frame() {
        const double least = *std::min_element(x.begin(), x.end());
        for (double &child : x) child -= least;
        at += least;
    }
    double seen(std::size_t child) const { return at + x[child]; }
};

// Fake is a world that writes down what is set.
struct Fake final : Motion::World {
    struct Set {
        std::string source, holder;
        std::int64_t item;
        Values values;
        std::string id;
    };
    std::string id = "c-1"; // of the next act
    Permissions p;
    std::string coll;
    Inventory inventory;
    Motion m;
    Readings readings;
    std::uint64_t changes = 1;
    bool closing = false, blind = false, throwsLook = false, throwsSet = false;
    std::optional<Code> readFails, prepareFails;
    std::string unsettable; // a source
    int looks = 0, prepared = 0;
    std::vector<Set> sets;
    std::function<void()> whileSetting;
    std::optional<Group> group;

    // child is to move the group's first one.
    std::optional<Code> child(double x, bool by, std::optional<std::chrono::milliseconds> over, MonotonicTime now = t0) {
        Command c = command(Operation::Position, "u-a", x);
        c.xBy = by;
        c.holder = "u-group";
        c.item = 1;
        return act(c, over, now);
    }

    Fake() {
        p.bindChannel("https://ch.army", "42");
        coll = p.collectionId("Main");
        for (const Row r : {Row::Transform, Row::Audio}) CHECK(p.set(coll, r, Choice::All));
        inventory.collection = "Main";
        inventory.items = {
            {"u-live", "Live", "scene", Form::Scene, false, false, {}, {}},
            {"u-group", "Group", "group", Form::Group, false, false, {{"u-live", 9}}, {}},
            {"u-a", "A", "ffmpeg_source", Form::Source, true, true, {{"u-live", 1}, {"u-group", 1}}, {}},
            {"u-b", "B", "ffmpeg_source", Form::Source, true, true, {{"u-live", 2}}, {}},
        };
        for (int i = 0; i < 70; ++i)
            inventory.items.push_back({"u-" + std::to_string(i), "N", "image_source", Form::Source, false, false, {{"u-live", 100 + i}}, {}});
    }

    bool over() const override { return closing; }
    const Permissions &permissions() const override { return p; }
    std::uint64_t generation() const override { return changes; }
    std::optional<Look> look() override {
        ++looks;
        if (throwsLook) throw std::runtime_error("look");
        if (blind) return std::nullopt;
        return Look{resolve(inventory), coll, "u-live", {}, false};
    }
    std::variant<Readings, Code> read(const Place &place) override {
        if (readFails) return *readFails;
        Readings out = readings;
        if (group && place->holder == "u-group") {
            out.grouped = true;
            out.x = group->x[0];
        }
        return out;
    }
    std::optional<Code> prepare(const Place &) override {
        ++prepared;
        return prepareFails;
    }
    bool set(const Place &place, const Motion::Values &values, const std::string &of) override {
        Values all;
        for (const Change &c : values) all.emplace_back(c.property, c.value);
        sets.push_back({place->source, place->holder, place->item.value_or(0), all, of});
        if (group && place->holder == "u-group")
            for (const Change &c : values)
                if (c.property == Property::X) group->x[0] = positionAfter(group->x[0], c, true);
        if (whileSetting) whileSetting();
        if (throwsSet) throw std::runtime_error("set");
        return place->source != unsettable;
    }

    Command command(Operation op, const std::string &source, std::optional<double> value = {}) const {
        Command c;
        c.op = op;
        c.collection = coll;
        c.source = source;
        if (op == Operation::Position) c.x = value;
        else c.value = value;
        return c;
    }
    std::optional<Place> place(const Command &c) const {
        const ResolvedInventory inv = resolve(inventory);
        const auto cleared = charmy::clear(c, p, inv, coll);
        if (!std::holds_alternative<Cleared>(cleared)) return std::nullopt;
        auto found = placeOf(inv, std::get<Cleared>(cleared), "u-live");
        if (Place *at = std::get_if<Place>(&found)) return std::move(*at);
        return std::nullopt;
    }
    std::optional<Code> act(Command c, std::optional<std::chrono::milliseconds> over = {}, MonotonicTime now = t0) {
        c.over = over;
        const auto at = place(c);
        CHECK(at.has_value());
        return at ? m.act(*this, *at, now, id) : Code::NotFound;
    }
    std::optional<Code> act(Operation op, const std::string &source, double value, std::optional<std::chrono::milliseconds> over = {},
                            MonotonicTime now = t0) {
        return act(command(op, source, value), over, now);
    }
    std::vector<Set> tick(MonotonicTime now) {
        sets.clear();
        m.tick(*this, now);
        return std::exchange(sets, {});
    }
    // one gives the only value of a tick.
    double one(MonotonicTime now) {
        const auto all = tick(now);
        CHECK(all.size() == 1 && all[0].values.size() == 1);
        return all.size() == 1 && all[0].values.size() == 1 ? all[0].values[0].second : kNan;
    }
    // fading has an opacity and a volume going.
    void fading() {
        CHECK(!act(Operation::Opacity, "u-a", 0, 1000ms) && !act(Operation::Volume, "u-a", 0, 1000ms));
        CHECK(tick(t0 + 10ms).size() == 2);
    }
};

static Moves moves(const Command &c, const Readings &r) {
    const auto got = movesFor(c, r);
    CHECK(std::holds_alternative<Moves>(got));
    return std::holds_alternative<Moves>(got) ? std::get<Moves>(got) : Moves{};
}
static bool is(const Moves &got, const Moves &want) {
    return std::equal(got.begin(), got.end(), want.begin(), want.end(),
                      [](const auto &a, const auto &b) { return a.property == b.property && a.from == b.from && a.to == b.to; });
}
static bool is(const Command &c, const Readings &r, Code code) {
    const auto got = movesFor(c, r);
    return std::get_if<Code>(&got) && std::get<Code>(got) == code;
}

// What a command asks for

TEST(a_position_on_either_axis) {
    Readings r;
    r.x = 10;
    r.y = -20;
    Command c;
    c.op = Operation::Position;
    c.x = 100;
    CHECK(is(moves(c, r), {{Property::X, 10, 100}}));
    c.y = 5;
    CHECK(is(moves(c, r), {{Property::X, 10, 100}, {Property::Y, -20, 5}}));
    c.yBy = true;
    CHECK(is(moves(c, r), {{Property::X, 10, 100}, {Property::Y, -20, -15}}));
    c.x.reset();
    c.xBy = true; // of nothing
    CHECK(is(moves(c, r), {{Property::Y, -20, -15}}));
}

TEST(a_scale_is_both_and_keeps_a_mirror) {
    Command c;
    c.op = Operation::Scale;
    c.value = 50;
    Readings r;
    r.scaleX = 2;
    r.scaleY = 1;
    CHECK(is(moves(c, r), {{Property::ScaleX, 2, 0.5}, {Property::ScaleY, 1, 0.5}}));
    r.scaleX = -2;
    CHECK(is(moves(c, r), {{Property::ScaleX, -2, -0.5}, {Property::ScaleY, 1, 0.5}}));
    r.scaleX = 0;
    r.scaleY = -0.25;
    CHECK(is(moves(c, r), {{Property::ScaleX, 0, 0.5}, {Property::ScaleY, -0.25, -0.5}}));
}

TEST(a_bounding_box_has_its_own_size) {
    Readings r;
    r.bounds = true;
    Command c;
    c.value = 50;
    c.x = 1;
    for (const Operation op : {Operation::Opacity, Operation::Position, Operation::Scale, Operation::Rotate, Operation::Volume}) {
        c.op = op;
        CHECK(is(c, r, Code::BadValue) == (op == Operation::Scale));
    }
}

TEST(the_others_are_one_number) {
    Readings r;
    r.rotation = 5;
    r.volume = 0.25;
    r.opacity = 80;
    Command c;
    c.op = Operation::Rotate;
    c.value = -90;
    CHECK(is(moves(c, r), {{Property::Rotation, 5, -90}}));
    c.op = Operation::Opacity;
    c.value = 40;
    CHECK(is(moves(c, r), {{Property::Opacity, 80, 40}}));
    c.op = Operation::Volume;
    c.value = 50;
    CHECK(is(moves(c, r), {{Property::Volume, 0.25, 0.125}})); // OBS's fader
    c.value = 0;
    CHECK(is(moves(c, r), {{Property::Volume, 0.25, 0}}));
    c.db = true;
    CHECK(is(moves(c, r), {{Property::Volume, 0.25, 1}}));
    c.value = -20;
    CHECK(near(moves(c, r).at(0).to, 0.1));
    for (const Operation op : {Operation::Show, Operation::Mute, Operation::Count}) {
        c.op = op;
        CHECK(is(c, r, Code::Unsupported));
    }
    c.op = Operation::Rotate;
    c.value.reset();
    CHECK(is(c, r, Code::Failed)); // readCommand lets none through
    c.op = Operation::Position;
    CHECK(is(c, r, Code::Failed));
}

TEST(every_number_is_a_finite_float) {
    Readings r;
    r.x = kMost;
    r.y = -kMost;
    Command c;
    c.op = Operation::Position;
    c.x = 90001;
    c.y = -90001;
    c.xBy = c.yBy = true;
    CHECK(is(moves(c, r), {{Property::X, kMost, kMost}, {Property::Y, -kMost, -kMost}}));
    const float most = static_cast<float>(kMost); // which OBS doubles
    CHECK(std::isfinite(2 * most + 16384.0f) && std::isfinite(-2 * most - 16384.0f));
    r.x = 1e300; // which is no float
    CHECK(is(moves(c, r), {{Property::X, kMost, kMost}, {Property::Y, -kMost, -kMost}}));
    for (const double bad : {kInf, -kInf, kNan}) {
        r.x = bad;
        CHECK(is(c, r, Code::Failed)); // from where is not known
        Command to = c;
        to.xBy = to.yBy = false;
        CHECK(is(moves(to, r), {{Property::X, 90001, 90001}, {Property::Y, -kMost, -90001}}));
        Command turn;
        turn.op = Operation::Rotate;
        turn.value = 7;
        r.rotation = bad;
        CHECK(is(moves(turn, r), {{Property::Rotation, 7, 7}}));
        turn.op = Operation::Scale;
        turn.value = 100;
        r.scaleX = r.scaleY = bad;
        for (const auto &m : moves(turn, r)) CHECK(std::isfinite(m.from) && std::fabs(m.to) == 1);
        turn.op = Operation::Volume;
        r.volume = bad;
        CHECK(is(moves(turn, r), {{Property::Volume, 1, 1}}));
    }
}

// How big

static Box box(double x, double y, double width, double height) {
    Box b;
    b.x = x;
    b.y = y;
    b.width = width;
    b.height = height;
    return b;
}

TEST(a_group_is_as_big_as_its_children_reach) {
    CHECK(groupHolds({}) && groupHolds({box(0, 0, 8192, 8192)}) && groupHolds({box(-90000, 90000, 100, 100)})); // alone, anywhere
    CHECK(!groupHolds({box(0, 0, 8193, 1)}) && !groupHolds({box(0, 0, 1, 8193)}));
    CHECK(groupHolds({box(0, 0, 100, 100), box(8092, 0, 100, 100)}) && !groupHolds({box(0, 0, 100, 100), box(8093, 0, 100, 100)}));
    CHECK(groupHolds({box(0, 0, 100, 100), box(0, -8092, 100, 100)}) && !groupHolds({box(0, 0, 100, 100), box(0, -8093, 100, 100)}));
    Box b = box(0, 0, 100, 100);
    b.scaleX = -81.93; // a mirror is as big
    CHECK(!groupHolds({b}));
    b.scaleX = -81.92;
    CHECK(groupHolds({b}));
    const Box other = box(0, 0, 1, 1);
    for (const int align : {-1, 0, 1}) // its place is its left edge, its middle, or its right edge
        for (const double past : {0.0, 1.0}) {
            Box a = box(8092 + (align + 1) * 50 + past, 0, 100, 100);
            a.alignX = align;
            CHECK(groupHolds({other, a}) == (past == 0));
            std::swap(a.x, a.y);
            std::swap(a.alignX, a.alignY);
            CHECK(groupHolds({other, a}) == (past == 0));
        }
    Box turned = box(0, 0, 8000, 10);
    CHECK(groupHolds({turned}));
    turned.rotation = 90;
    CHECK(groupHolds({turned}));
    Box square = box(0, 0, 8000, 8000);
    square.rotation = 45; // its diagonal
    CHECK(!groupHolds({square}));
    for (const double bad : {kInf, -kInf, kNan}) {
        CHECK(!groupHolds({other, box(bad, 0, 1, 1)}) && !groupHolds({box(0, bad, 1, 1), other}) && !groupHolds({box(0, 0, bad, 1)}));
        Box r = other;
        r.rotation = bad;
        CHECK(!groupHolds({other, r}));
    }
}

TEST(a_change_moves_or_sizes_a_box) {
    const Box b = box(10, 20, 100, 50);
    const Box to = changed(b, {{Property::X, 30, 5}, {Property::ScaleY, 3, 1}, {Property::Opacity, 1, 1}});
    CHECK(to.x == 15 && to.y == 20 && to.scaleX == 1 && to.scaleY == 3 && to.width == 100); // a place in a group goes by steps
}

TEST(a_child_that_would_make_its_group_too_big_is_refused) {
    Readings r;
    r.grouped = true;
    r.group = {box(0, 0, 100, 100), box(0, 0, 1000, 1000)};
    r.child = 0;
    Command c;
    c.op = Operation::Position;
    for (const double most : {8092.0, -7192.0})
        for (const bool by : {true, false}) {
            c.xBy = by;
            c.x = most;
            CHECK(is(moves(c, r), {{Property::X, 0, most}}));
            c.x = most < 0 ? most - 1 : most + 1;
            CHECK(is(c, r, Code::BadValue));
        }
    c.x = 1;
    c.y = 90001; // either axis
    CHECK(is(c, r, Code::BadValue));
    Command scale;
    scale.op = Operation::Scale;
    scale.value = 1000;
    CHECK(moves(scale, r).size() == 2);
    r.group[0].width = r.group[0].height = 820;
    CHECK(is(scale, r, Code::BadValue));
    scale.value = 999;
    CHECK(moves(scale, r).size() == 2);
    // In a scene, what is off the canvas takes nothing.
    r.grouped = false;
    c.y.reset();
    c.x = 90001;
    CHECK(moves(c, r).size() == 1);
    // Nothing has been done when it is refused.
    for (const auto over : {std::optional<std::chrono::milliseconds>(), std::optional(1000ms)}) {
        Fake f;
        f.readings = r;
        f.readings.grouped = true;
        CHECK(f.act(Operation::Position, "u-a", 90001, over) == Code::BadValue && f.prepared == 0 && f.sets.empty() && !f.m.moving());
    }
}

TEST(a_group_that_is_too_big_already_may_not_grow) {
    const std::vector<Box> wide{box(0, 0, 100, 100), box(9900, 0, 100, 100)}; // 10000 by 100
    const auto holds = [&](double x, double y) { return groupHolds({box(0, 0, 100, 100), box(x, y, 100, 100)}, wide); };
    CHECK(holds(9900, 0) && holds(9899, 0) && holds(8000, 0) && holds(-9900, 0));
    CHECK(!holds(9901, 0) && !holds(-9901, 0));
    CHECK(holds(9900, 8092) && !holds(9900, 8093)); // the axis that is small may reach kMostExtent
    CHECK(!holds(kNan, 0) && !holds(0, kInf));
    // A size that cannot be told is no room.
    CHECK(!groupHolds({box(0, 0, 8193, 1)}, {box(kInf, 0, 1, 1)}) && !groupHolds({box(0, 0, 8193, 1)}, {box(0, 0, kNan, 1)}));
    CHECK(groupHolds({box(0, 0, 8192, 1)}, {box(kNan, 0, 1, 1)}));
    CHECK(!groupHolds({box(0, 0, 8193, 1)}, {}));

    Readings r;
    r.grouped = true;
    r.group = wide;
    r.child = 1;
    r.x = 9900;
    Command c;
    c.op = Operation::Position;
    c.xBy = true;
    for (const double x : {-1.0, 0.0, -19800.0}) {
        c.x = x;
        CHECK(moves(c, r).size() == 1);
    }
    c.x = 1;
    CHECK(is(c, r, Code::BadValue));
    c.x.reset();
    c.y = 500; // the other axis
    CHECK(moves(c, r).size() == 1);
    Command scale;
    scale.op = Operation::Scale;
    scale.value = 50;
    CHECK(moves(scale, r).size() == 2);
    scale.value = 101;
    CHECK(is(scale, r, Code::BadValue));
    r.group[0].width = kNan;
    scale.value = 50;
    CHECK(is(scale, r, Code::BadValue));
}

TEST(only_the_limit_has_room_for_rounding) {
    const std::vector<Box> wide{box(0, 0, 100, 100), box(9900, 0, 100, 100)};
    CHECK(!groupTakes(wide, 1, {{Property::X, 0, 0.009}}) && groupTakes(wide, 1, {{Property::X, 0, 1e-9}}));
    const std::vector<Box> most{box(0, 0, 100, 100), box(8092, 0, 100, 100)};
    CHECK(groupTakes(most, 1, {{Property::X, 0, 0.009}}) && !groupTakes(most, 1, {{Property::X, 0, 0.011}}));
    // So steps of a hundredth get nowhere past it.
    std::vector<Box> creeping = most;
    for (int i = 0; i < 1000; ++i)
        if (groupTakes(creeping, 1, {{Property::X, 0, 0.009}})) creeping[1].x += 0.009;
    CHECK(creeping[1].x < 8092.02);
}

// Turned, moved apart, and turned back, a group would become as big as one
// likes, and a scale may then use what it is.
TEST(turning_a_child_is_held_to_the_same) {
    Readings r;
    r.grouped = true;
    r.group = {box(0, 0, 8000, 10), box(0, 0, 8000, 10)};
    const auto ask = [&](Operation op, std::size_t child, double value) {
        Command c;
        c.op = op;
        if (op == Operation::Position) {
            c.x = value;
            c.xBy = true;
        } else {
            c.value = value;
        }
        r.child = child;
        r.x = r.group[child].x;
        r.rotation = r.group[child].rotation;
        const auto got = movesFor(c, r);
        if (const Code *code = std::get_if<Code>(&got)) {
            CHECK(*code == Code::BadValue);
            return false;
        }
        std::vector<Change> changes;
        for (const auto &move : std::get<Moves>(got)) changes.push_back({move.property, move.to, move.to - move.from});
        CHECK(groupTakes(r.group, child, changes));
        r.group[child] = changed(r.group[child], changes);
        return true;
    };
    CHECK(ask(Operation::Rotate, 0, 90) && ask(Operation::Rotate, 1, 90));
    CHECK(ask(Operation::Position, 1, 8000)); // two thin bars, 8010 from edge to edge
    CHECK(!ask(Operation::Rotate, 1, 0));     // 16000
    CHECK(ask(Operation::Scale, 0, 101) && !ask(Operation::Scale, 0, 200));
    CHECK(r.group[1].rotation == 90);
    // Each tick is held to it, too.
    CHECK(!groupTakes(r.group, 1, {{Property::Rotation, 45, -45}}) && groupTakes(r.group, 1, {{Property::Rotation, 89.9, -0.1}}));
    CHECK(!groupTakes(r.group, 1, {{Property::Rotation, kNan, 0}}) && !groupTakes(r.group, 2, {{Property::Rotation, 90, 0}}));
    // Of one that is too big already, what makes it smaller goes.
    r.group[1].rotation = 0;
    CHECK(ask(Operation::Rotate, 1, 90));
    // In a scene it takes nothing.
    r.grouped = false;
    Command turn;
    turn.op = Operation::Rotate;
    turn.value = 0;
    CHECK(moves(turn, r).size() == 1);
}

TEST(a_source_too_big_for_a_filter_is_refused) {
    Command c;
    c.op = Operation::Opacity;
    c.value = 50;
    Readings r;
    r.width = r.height = 8192;
    CHECK(moves(c, r).size() == 1);
    for (const auto &[w, h] : {std::pair(8193.0, 1.0), std::pair(1.0, 8193.0)}) {
        r.width = w;
        r.height = h;
        CHECK(is(c, r, Code::BadValue));
        Fake f;
        f.readings = r;
        CHECK(f.act(Operation::Opacity, "u-a", 50) == Code::BadValue && f.prepared == 0 && f.sets.empty()); // and no filter was made
        Command turn;
        turn.op = Operation::Rotate;
        turn.value = 5;
        CHECK(moves(turn, r).size() == 1);
    }
}

// At once

TEST(at_once_is_done_when_act_returns) {
    Fake f;
    CHECK(!f.act(Operation::Rotate, "u-a", 15));
    CHECK(f.sets.size() == 1 && f.sets[0].source == "u-a" && f.sets[0].holder == "u-live" && f.sets[0].item == 1);
    CHECK(f.sets.size() == 1 && f.sets[0].values == Values{{Property::Rotation, 15}});
    CHECK(!f.m.moving() && f.prepared == 1 && f.tick(t0 + 16ms).empty() && f.looks == 0);
    f.sets.clear();
    Command c = f.command(Operation::Position, "u-a", 1);
    c.y = 2;
    c.holder = "u-group"; // in a group, by its own list
    c.item = 1;
    CHECK(!f.act(c) && f.sets.size() == 1 && f.sets[0].holder == "u-group");
    CHECK(f.sets.size() == 1 && f.sets[0].values == (Values{{Property::X, 1}, {Property::Y, 2}})); // in one call
}

TEST(at_once_ends_what_moves_the_same) {
    Fake f;
    f.fading();
    CHECK(!f.act(Operation::Opacity, "u-a", 70, {}, t0 + 500ms));
    CHECK(f.sets.size() == 1 && f.sets[0].values == Values{{Property::Opacity, 70}});
    for (const auto at : {510ms, 600ms, 2000ms})
        for (const auto &s : f.tick(t0 + at))
            for (const auto &[property, value] : s.values) CHECK(property == Property::Volume || value == 70);
    CHECK(!f.m.moving());

    // Of two axes, with only one that moves.
    CHECK(!f.act(Operation::Position, "u-a", 100, 1000ms));
    Command c = f.command(Operation::Position, "u-a", 5);
    c.y = 6;
    CHECK(!f.act(c, {}, t0 + 100ms));
    for (const auto &s : f.tick(t0 + 200ms)) CHECK(s.values == Values{{Property::X, 5}});
    CHECK(!f.m.moving());
}

TEST(at_once_needs_no_room) {
    Fake f;
    for (int i = 0; i < 64; ++i) CHECK(!f.act(Operation::Rotate, "u-" + std::to_string(i), 1, 1000ms));
    CHECK(f.act(Operation::Rotate, "u-a", 1, 1000ms) == Code::Failed && f.sets.empty() && f.prepared == 64);
    CHECK(!f.act(Operation::Rotate, "u-a", 1) && !f.act(Operation::Rotate, "u-3", 1));
}

TEST(what_is_refused_changes_nothing) {
    for (const auto over : {std::optional<std::chrono::milliseconds>(), std::optional(1000ms)}) {
        Fake f;
        f.readFails = Code::NotFound;
        CHECK(f.act(Operation::Opacity, "u-a", 1, over) == Code::NotFound);
        f.readFails.reset();
        f.readings.bounds = true;
        CHECK(f.act(Operation::Scale, "u-a", 1, over) == Code::BadValue);
        CHECK(f.prepared == 0 && f.sets.empty() && !f.m.moving());
        f.prepareFails = Code::Failed;
        CHECK(f.act(Operation::Opacity, "u-a", 1, over) == Code::Failed && f.sets.empty() && !f.m.moving());
    }
    Fake f;
    f.unsettable = "u-a";
    CHECK(f.act(Operation::Rotate, "u-a", 1) == Code::NotFound && !f.m.moving());
}

// Over time

TEST(over_time_starts_from_the_reading) {
    Fake f;
    f.readings.opacity = 80;
    CHECK(!f.act(Operation::Opacity, "u-a", 0, 1000ms));
    CHECK(f.prepared == 1 && f.sets.empty() && f.m.moving());
    f.readings.opacity = 3; // read once
    CHECK(f.one(t0) == 80 && f.one(t0 + 500ms) == 40 && f.one(t0 + 1000ms) == 0 && !f.m.moving());
}

TEST(both_axes_are_set_in_one_call) {
    Fake f;
    Command c = f.command(Operation::Position, "u-a", 100);
    c.y = 200;
    CHECK(!f.act(c, 1000ms) && !f.act(Operation::Scale, "u-a", 300, 1000ms) && !f.act(Operation::Position, "u-b", 10, 1000ms));
    const auto all = f.tick(t0 + 500ms);
    CHECK(all.size() == 3);
    if (all.size() != 3) return;
    CHECK(all[0].values == (Values{{Property::X, 50}, {Property::Y, 100}}));
    CHECK(all[1].values == (Values{{Property::ScaleX, 2}, {Property::ScaleY, 2}}));
    CHECK(all[2].source == "u-b" && all[2].values == Values{{Property::X, 5}});
}

TEST(a_tick_looks_again_only_when_something_changed) {
    Fake f;
    f.fading();
    CHECK(f.looks == 1);
    for (int i = 2; i < 20; ++i) CHECK(f.tick(t0 + i * 16ms).size() == 2);
    CHECK(f.looks == 1);
    ++f.changes;
    CHECK(f.tick(t0 + 400ms).size() == 2 && f.looks == 2);
    CHECK(f.tick(t0 + 416ms).size() == 2 && f.looks == 2);
    CHECK(f.tick(t0 + 2s).size() == 2 && !f.m.moving());
    CHECK(f.tick(t0 + 3s).empty() && f.looks == 2); // with nothing to move, it is not looked
    CHECK(!f.act(Operation::Opacity, "u-a", 0, 1000ms) && f.tick(t0).size() == 1);
    CHECK(f.looks == 3); // none is kept from before
}

TEST(every_tick_reads_the_permissions) {
    Fake f;
    f.fading();
    CHECK(f.p.set(f.coll, Row::Transform, Choice::Off));
    const auto all = f.tick(t0 + 100ms); // with no call to narrowed, and no look
    CHECK(all.size() == 1 && all[0].values[0].first == Property::Volume && f.looks == 1);
    f.p.setPaused(true);
    CHECK(f.tick(t0 + 200ms).empty() && !f.m.moving());
}

TEST(what_is_removed_or_renamed_stops) {
    for (const bool renamed : {true, false}) {
        Fake f;
        f.fading();
        CHECK(!f.act(Operation::Opacity, "u-b", 0, 1000ms));
        if (renamed) f.inventory.items[2].name = "Other";
        else f.inventory.items.erase(f.inventory.items.begin() + 2);
        ++f.changes;
        const auto all = f.tick(t0 + 100ms);
        CHECK(all.size() == 1 && all[0].source == "u-b");
    }
    // Gone, before OBS has told of it.
    Fake f;
    f.fading();
    CHECK(!f.act(Operation::Opacity, "u-b", 0, 1000ms));
    f.unsettable = "u-a";
    CHECK(f.tick(t0 + 100ms).size() == 3);
    f.unsettable.clear();
    const auto all = f.tick(t0 + 200ms);
    CHECK(all.size() == 1 && all[0].source == "u-b");
}

TEST(what_cannot_be_checked_stops) {
    for (const bool throws : {true, false}) {
        Fake f;
        f.fading();
        (throws ? f.throwsLook : f.blind) = true;
        ++f.changes;
        CHECK(f.tick(t0 + 100ms).empty() && !f.m.moving());
        f.throwsLook = f.blind = false;
        CHECK(f.tick(t0 + 200ms).empty());
    }
    Fake f;
    f.fading();
    f.throwsSet = true;
    f.m.tick(f, t0 + 100ms);
    CHECK(!f.m.moving());
}

// In a group

TEST(a_step_counts_from_where_it_is) {
    const Change c{Property::X, 40, -5};
    CHECK(positionAfter(100, c, true) == 95 && positionAfter(100, c, false) == 40);
    CHECK(positionAfter(kMost, {Property::X, 0, 90001}, true) == kMost && positionAfter(-kMost, {Property::X, 0, -90001}, true) == -kMost);
    CHECK(positionAfter(1e300, {Property::X, 0, 1}, true) == kMost && positionAfter(0, {Property::X, 1e300, 0}, false) == kMost);
}

// With every beat of OBS's frames against the ticks.
TEST(a_child_ends_where_it_should) {
    struct Case {
        std::vector<double> x;
        double to;
        bool by;
        double end; // from where the group was
    };
    const Case cases[] = {
        {{0, 50, 200}, -80, false, -80}, {{100, 0, 200}, -80, false, -80}, {{100, 0, 200}, -300, true, -200}, // left, past the edge
        {{0, 50, 200}, 120, false, 120}, {{0, 50, 200}, 500, true, 500},                                      // the leftmost, right
        {{0}, 70, false, 70},            {{60, 0, 200}, 130, false, 130},                                     // alone; and inside
    };
    for (const Case &c : cases)
        for (const int every : {1, 2, 3, 1000}) {
            Fake f;
            f.group = Group{c.x};
            CHECK(!f.child(c.to, c.by, 1000ms));
            int n = 0;
            for (MonotonicTime now = t0; f.m.moving(); now += 16ms) {
                f.m.tick(f, now);
                if (++n % every == 0) f.group->frame();
            }
            f.group->frame();
            CHECK(near(f.group->seen(0), 1000 + c.end));
            for (std::size_t i = 1; i < c.x.size(); ++i) CHECK(near(f.group->seen(i), 1000 + c.x[i])); // the others are not seen to move
            // At once, the same.
            Fake g;
            g.group = Group{c.x};
            CHECK(!g.child(c.to, c.by, {}));
            g.group->frame();
            g.m.tick(g, t0);
            CHECK(near(g.group->seen(0), 1000 + c.end) && !g.m.moving());
        }
}

TEST(at_once_on_a_child_that_moves) {
    for (const bool frame : {true, false}) {
        Fake f;
        f.group = Group{{0, 50, 200}};
        CHECK(!f.child(-400, false, 1000ms));
        for (int i = 0; i <= 20; ++i) {
            f.m.tick(f, t0 + i * 16ms);
            f.group->frame();
        }
        const double before = f.group->seen(0), read = f.group->x[0];
        CHECK(near(read, 0) && before < 1000);
        CHECK(!f.child(30, false, {}, t0 + 330ms));
        if (frame) f.group->frame();
        CHECK(near(f.group->seen(0), before + 30));
        CHECK(f.tick(t0 + 340ms).empty() && f.tick(t0 + 5s).empty() && !f.m.moving()); // nothing more is set
        CHECK(near(f.group->seen(0), before + 30));
    }
}

TEST(a_newer_one_on_a_child_starts_where_it_is) {
    Fake f;
    f.group = Group{{0, 50, 200}};
    CHECK(!f.child(-400, false, 1000ms));
    for (int i = 0; i <= 20; ++i) {
        f.m.tick(f, t0 + i * 16ms);
        f.group->frame();
    }
    const double before = f.group->seen(0);
    CHECK(!f.child(30, false, 1000ms, t0 + 330ms));
    for (MonotonicTime now = t0 + 330ms; f.m.moving(); now += 16ms) {
        f.m.tick(f, now);
        f.group->frame();
    }
    CHECK(near(f.group->seen(0), before + 30));
}

TEST(at_once_sets_nothing_more) {
    Fake f;
    f.fading();
    CHECK(!f.act(Operation::Opacity, "u-a", 70, {}, t0 + 500ms));
    for (const auto &s : f.tick(t0 + 510ms)) CHECK(s.values[0].first == Property::Volume);
    Command c = f.command(Operation::Position, "u-a", 100);
    c.y = 100;
    CHECK(!f.act(c, 1000ms) && !f.act(Operation::Position, "u-a", 5)); // y goes on
    for (const auto &s : f.tick(t0 + 500ms))
        if (s.values[0].first != Property::Volume) CHECK(s.values == Values{{Property::Y, 50}});
    // One that OBS cannot get ready for leaves what moves as it was.
    Fake g;
    CHECK(!g.act(Operation::Opacity, "u-a", 0, 1000ms));
    g.prepareFails = Code::Failed;
    CHECK(g.act(Operation::Opacity, "u-a", 5) == Code::Failed && g.one(t0 + 500ms) == 50);
}

TEST(each_set_is_one_commands) {
    Fake f;
    CHECK(!f.act(Operation::Volume, "u-b", 50) && f.sets.size() == 1 && f.sets[0].id == "c-1");
    Command c = f.command(Operation::Position, "u-a", 100);
    c.y = 100;
    CHECK(!f.act(c, 1000ms));
    auto all = f.tick(t0 + 100ms);
    CHECK(all.size() == 1 && all[0].id == "c-1" && all[0].values.size() == 2);
    f.id = "c-2";
    CHECK(!f.act(Operation::Position, "u-a", 5, 1000ms, t0 + 100ms)); // x only
    all = f.tick(t0 + 200ms);
    CHECK(all.size() == 2);
    for (const auto &s : all) CHECK(s.values.size() == 1 && s.id == (s.values[0].first == Property::X ? "c-2" : "c-1"));
}

// What stops what

TEST(narrowing_stops_at_once) {
    Fake f;
    f.fading();
    CHECK(f.p.set(f.coll, Row::Transform, Choice::Off));
    f.sets.clear();
    f.m.narrowed(f);
    CHECK(f.sets.empty() && f.m.moving());
    CHECK(f.p.set(f.coll, Row::Transform, Choice::All)); // brings nothing back
    f.m.narrowed(f);
    const auto all = f.tick(t0 + 100ms);
    CHECK(all.size() == 1 && all[0].values[0].first == Property::Volume);
    CHECK(f.p.set(f.coll, Row::Audio, Choice::Off));
    f.m.narrowed(f);
    CHECK(!f.m.moving());
}

TEST(narrowing_before_the_first_tick) {
    Fake f;
    CHECK(!f.act(Operation::Opacity, "u-a", 0, 1000ms) && !f.act(Operation::Volume, "u-a", 0, 1000ms));
    CHECK(f.p.set(f.coll, Row::Transform, Choice::Off));
    f.m.narrowed(f);
    CHECK(f.p.set(f.coll, Row::Transform, Choice::All));
    CHECK(f.tick(t0 + 100ms).size() == 1);
    for (const int how : {0, 1, 2}) { // nothing can be looked at, so nothing goes on
        Fake g;
        CHECK(!g.act(Operation::Opacity, "u-a", 0, 1000ms));
        g.blind = how == 0;
        g.throwsLook = how == 1;
        g.closing = how == 2;
        g.m.narrowed(g);
        CHECK(!g.m.moving());
        if (how == 2) CHECK(g.looks == 0);
    }
}

TEST(pausing_stops_all) {
    Fake f;
    f.fading();
    f.p.setPaused(true);
    f.m.narrowed(f);
    CHECK(!f.m.moving());
    f.p.setPaused(false);
    f.m.narrowed(f);
    CHECK(f.tick(t0 + 100ms).empty());
    Fake g;
    CHECK(!g.act(Operation::Opacity, "u-a", 0, 1000ms));
    g.p.unbind();
    g.m.narrowed(g); // with no look
    CHECK(!g.m.moving() && g.looks == 0);
    Fake h;
    h.m.narrowed(h);
    CHECK(h.looks == 0); // nothing moves
}

TEST(all_but_a_dropped_connection_ends_all) {
    const std::pair<E, bool> cases[] = {{E::Dropped, true},  {E::Refused, false},       {E::Disconnected, false}, {E::Linked, false},
                                        {E::Cleanup, false}, {E::ServerChanged, false}, {E::Exit, false}};
    static_assert(std::size(cases) == static_cast<std::size_t>(E::Exit) + 1);
    for (const auto &[event, goesOn] : cases) {
        Fake f;
        f.fading();
        f.m.event(event);
        CHECK(f.m.moving() == goesOn);
        CHECK(f.tick(t0 + 100ms).size() == (goesOn ? 2u : 0u));
        // It is not held against the next one, and what was looked at is gone.
        CHECK(!f.act(Operation::Rotate, "u-b", 1, 1000ms));
        const int before = f.looks;
        CHECK(f.tick(t0 + 200ms).size() == (goesOn ? 3u : 1u) && f.looks == before + (goesOn ? 0 : 1));
    }
}

// Something in OBS's own signals stops it in the middle of a tick.
TEST(what_stops_inside_a_tick_stops_the_rest_of_it) {
    for (const bool narrowed : {false, true}) {
        Fake f;
        f.fading();
        f.whileSetting = [&] {
            if (narrowed) {
                f.p.setPaused(true);
                f.m.narrowed(f);
            } else {
                f.m.event(E::Cleanup);
            }
        };
        CHECK(f.tick(t0 + 100ms).size() == 1 && !f.m.moving());
    }
}

// The same with only some of it stopped, and with the last values of a tick,
// when nothing moves any more.
TEST(narrowing_inside_a_tick_stops_only_what_is_refused) {
    for (const auto at : {500ms, 1000ms})
        for (const bool widened : {false, true})
            for (const bool refused : {false, true}) {
                Fake f;
                CHECK(!f.act(Operation::Opacity, "u-a", 0, 1000ms) && !f.act(Operation::Volume, "u-a", 0, 1000ms));
                CHECK(!f.act(Operation::Opacity, "u-b", 0, 1000ms) && f.tick(t0 + 10ms).size() == 3);
                f.whileSetting = [&] {
                    const Row row = refused ? Row::Audio : Row::Show;
                    CHECK(f.p.set(f.coll, row, Choice::Off));
                    f.m.narrowed(f);
                    if (!widened) return;
                    CHECK(f.p.set(f.coll, row, Choice::All)); // brings nothing back
                    f.m.narrowed(f);
                };
                const auto all = f.tick(t0 + at);
                CHECK(all.size() == (refused ? 2u : 3u));
                if (all.size() != (refused ? 2u : 3u)) continue;
                const double to = at == 500ms ? 50 : 0;
                CHECK(all.front().source == "u-a" && all.front().values == Values{{Property::Opacity, to}});
                CHECK(all.back().source == "u-b" && all.back().values == Values{{Property::Opacity, to}});
                f.whileSetting = nullptr;
                CHECK(f.m.moving() == (at == 500ms) && f.tick(t0 + 600ms).size() == (at == 500ms ? all.size() : 0));
            }
    // Pausing, at the last values.
    Fake f;
    f.fading();
    f.whileSetting = [&] {
        f.p.setPaused(true);
        f.m.narrowed(f);
    };
    CHECK(f.tick(t0 + 5s).size() == 1 && !f.m.moving());
    // A tick inside a tick does nothing, and the rest of the outer one is set.
    Fake g;
    g.fading();
    g.whileSetting = [&] {
        g.whileSetting = nullptr;
        g.m.tick(g, t0 + 100ms);
    };
    CHECK(g.tick(t0 + 100ms).size() == 2);
}

// A value that waits in a tick is older than a command that comes inside it.
TEST(a_command_inside_a_tick_is_the_newer) {
    for (const auto at : {500ms, 1000ms})
        for (const bool over : {false, true}) {
            Fake f;
            CHECK(!f.act(Operation::Volume, "u-b", 0, 1000ms) && !f.act(Operation::Opacity, "u-a", 0, 1000ms));
            CHECK(!f.act(Operation::Opacity, "u-b", 0, 1000ms) && f.tick(t0 + 10ms).size() == 3);
            bool done = false;
            f.whileSetting = [&] {
                if (std::exchange(done, true)) return;
                CHECK(!f.act(Operation::Opacity, "u-a", 70, over ? std::optional(1000ms) : std::nullopt, t0 + at));
            };
            std::vector<double> a;
            std::size_t others = 0;
            for (const auto &s : f.tick(t0 + at)) {
                if (s.source == "u-a") a.push_back(s.values[0].second);
                else ++others;
            }
            CHECK(a == (over ? std::vector<double>{} : std::vector<double>{70}) && others == 2); // the rest is set
            for (const auto &s : f.tick(t0 + 2100ms)) CHECK(s.source != "u-a" || (over && s.values == Values{{Property::Opacity, 70}}));
        }
    // Only its own axis, and all of it when it could not be set.
    for (const bool fails : {false, true}) {
        Fake f;
        Command c = f.command(Operation::Position, "u-a", 100);
        c.y = 100;
        CHECK(!f.act(Operation::Volume, "u-b", 0, 1000ms) && !f.act(c, 1000ms));
        bool done = false;
        f.whileSetting = [&] {
            if (std::exchange(done, true)) return;
            if (fails) f.unsettable = "u-a";
            CHECK(f.act(Operation::Position, "u-a", 5) == (fails ? std::optional(Code::NotFound) : std::nullopt));
        };
        const auto all = f.tick(t0 + 500ms);
        CHECK(all.size() == (fails ? 2u : 3u));
        if (!fails && all.size() == 3) CHECK(all[2].values == Values{{Property::Y, 50}});
    }
}

TEST(while_obs_closes_nothing_is_set) {
    Fake f;
    f.fading();
    f.closing = true;
    CHECK(f.tick(t0 + 500ms).empty() && f.m.moving());
    ++f.changes;
    CHECK(f.tick(t0 + 5s).empty() && f.looks == 1);
    f.closing = false; // it stays open
    const auto all = f.tick(t0 + 6s);
    CHECK(all.size() == 2 && all[0].values == Values{{Property::Opacity, 0}} && !f.m.moving());
}

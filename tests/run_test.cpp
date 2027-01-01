// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/run.h"
#include "tests/check.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;
using wire::Code;
using Form = Inventory::Form;

static const MonotonicTime t0{std::chrono::hours(1)};

static Inventory stageItems() {
    Inventory inv;
    inv.collection = "Main";
    inv.transitions = {"Cut", "Fade", "Twice", "Twice"};
    inv.items = {
        {"u-live", "Live", "scene", Form::Scene, false, false, {}, {}},
        {"u-next", "Next", "scene", Form::Scene, false, false, {}, {}},
        {"u-text", "Deaths", "text_ft2_source", Form::Source, false, false, {{"u-live", 1}, {"u-next", 1}}, {}},
        {"u-pic", "Picture", "image_source", Form::Source, false, false, {{"u-live", 2}}, {{"f-1", "Blur"}}},
    };
    return inv;
}

// Fake is a stage that writes down what is asked of it.
struct Fake final : Stage {
    Permissions p;
    std::string coll;
    Inventory inventory = stageItems();
    std::string program = "u-live", preview;
    std::uint64_t session = 7;
    bool between = false, blind = false, throwsLook = false, throwsAct = false;
    std::optional<Code> result;
    std::vector<std::string> calls;
    std::vector<Command> acted;
    std::function<void()> whileLooking, whileActing;

    Fake() {
        p.bindChannel("https://ch.army", "42");
        coll = p.collectionId("Main");
        for (std::size_t r = 0; r < kRowCount; ++r) CHECK(p.set(coll, static_cast<Row>(r), Choice::All));
    }
    bool over() const override { return between; }
    bool holds(std::uint64_t s) const override { return s != 0 && s == session; }
    std::chrono::nanoseconds slept{};
    std::chrono::nanoseconds asleep() const override { return slept; }
    const Permissions &permissions() const override { return p; }
    std::optional<Look> look() override {
        calls.push_back("look");
        if (throwsLook) throw std::runtime_error("look");
        if (blind) return std::nullopt;
        Look l{resolve(inventory), coll, program, preview, !preview.empty()};
        if (whileLooking) whileLooking();
        return l;
    }
    std::string actedFor;
    std::optional<Code> act(const Place &place, const std::string &id) override {
        calls.push_back("act");
        actedFor = id;
        acted.push_back(*place);
        if (whileActing) whileActing();
        if (throwsAct) throw std::runtime_error("act");
        return result;
    }
    Queued queued(Operation op, const std::string &source = "") const {
        Queued q;
        q.session = 7;
        q.command.op = op;
        if (itemised(*rowFor(op)) && op != Operation::Transition) q.command.source = source;
        if (itemised(*rowFor(op))) q.command.collection = coll;
        q.came.at = t0;
        return q;
    }
    Outcome go(const Queued &q, MonotonicTime now = t0 + 5ms) { return run(q, *this, now); }
    Outcome go(Operation op, const std::string &source = "") { return go(queued(op, source)); }
    bool untouched() const { return acted.empty(); }
};

static bool is(const Outcome &o, std::optional<Code> code) { return o.answered && o.code == code; }

TEST(act_is_given_the_commands_id) {
    Fake f;
    Queued q = f.queued(Operation::Show, "u-pic");
    q.id = "c-1";
    CHECK(is(f.go(q), std::nullopt) && f.actedFor == "c-1");
}

TEST(every_operation_is_built) {
    const std::set<std::string> later;
    const auto now = builtOperations();
    CHECK(now == supportedOperations() && now.size() == kOperationCount);
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const auto op = static_cast<Operation>(i);
        const std::string name(key(op));
        CHECK(built(op) == !later.contains(name));
        CHECK((std::find(now.begin(), now.end(), name) != now.end()) == built(op));
        wire::Command in;
        in.op = name;
        const auto got = receive(in); // with no arguments
        if (!built(op)) CHECK(std::get_if<Code>(&got) && std::get<Code>(got) == Code::Unsupported);
        else if (const Code *code = std::get_if<Code>(&got)) CHECK(*code == Code::BadValue);
        else CHECK(std::get<Command>(got).op == op);
        // Even one that got this far does nothing.
        Fake f;
        if (!built(op)) CHECK(is(f.go(op, "u-pic"), Code::Unsupported) && f.calls.empty());
    }
    for (const Operation op : {Operation::Count, static_cast<Operation>(-1), static_cast<Operation>(9999)}) CHECK(!built(op));
    wire::Command in;
    in.op = "explode";
    const auto got = receive(in);
    CHECK(std::get_if<Code>(&got) && std::get<Code>(got) == Code::Unsupported);
}

TEST(a_command_is_done_once) {
    Fake f;
    CHECK(is(f.go(Operation::Show, "u-pic"), std::nullopt));
    CHECK((f.calls == std::vector<std::string>{"look", "act"}));
    CHECK(f.acted.size() == 1 && f.acted[0].source == "u-pic" && f.acted[0].holder == "u-live" && f.acted[0].item == 2);
    // Its own code is the answer.
    for (const Code code : {Code::Failed, Code::BadValue, Code::NotFound}) {
        Fake g;
        g.result = code;
        CHECK(is(g.go(Operation::Text, "u-text"), code));
    }
}

TEST(late_is_expired) {
    Fake f;
    Queued q = f.queued(Operation::Show, "u-pic");
    q.ttl = 1000ms;
    CHECK(is(f.go(q, t0 + 1001ms), Code::Expired) && f.calls.empty());
    CHECK(is(f.go(q, t0 + 1000ms + 1ns), Code::Expired) && f.calls.empty());
    CHECK(is(f.go(q, t0 + 1h), Code::Expired) && f.calls.empty());
    CHECK(is(f.go(q, t0 + 1000ms), std::nullopt) && f.acted.size() == 1);
}

TEST(what_was_read_late_is_expired) {
    Fake f;
    Arrival arrival;
    arrival.empty(t0);
    Queued q = f.queued(Operation::Show, "u-pic");
    q.came.at = arrival.of(t0 + 6s); // it was stopped, and runs it at once
    CHECK(is(f.go(q, t0 + 6s), Code::Expired) && f.calls.empty());
    arrival.empty(t0 + 5800ms);
    q.came.at = arrival.of(t0 + 6s);
    CHECK(is(f.go(q, t0 + 6s), std::nullopt) && f.acted.size() == 1);
}

TEST(nothing_from_before_a_sleep_acts) {
    for (const bool flat : {false, true}) {
        Fake f;
        f.slept = 10s + 200ms;
        Queued q = flat ? f.queued(Operation::StudioOn) : f.queued(Operation::Show, "u-pic");
        q.came.asleep = 10s;
        CHECK(is(f.go(q), std::nullopt) && f.acted.size() == 1);
        f.slept = 11s;
        f.calls.clear();
        CHECK(is(f.go(q), Code::Expired) && f.calls.empty() && f.acted.size() == 1);
    }
    // It sleeps while OBS is read.
    Fake g;
    g.whileLooking = [&] { g.slept = 1h; };
    CHECK(is(g.go(Operation::Show, "u-pic"), Code::Expired) && g.untouched());
}

TEST(an_ended_session_never_acts) {
    Fake f;
    for (const std::uint64_t s : {0, 6, 8}) {
        Queued q = f.queued(Operation::Show, "u-pic");
        q.session = s;
        CHECK(is(f.go(q), Code::Failed) && f.calls.empty());
    }
    f.session = 0;
    CHECK(is(f.go(Operation::Show, "u-pic"), Code::Failed) && f.calls.empty());
    // It ends while OBS is read.
    Fake g;
    g.whileLooking = [&] { g.session = 8; };
    CHECK(is(g.go(Operation::Show, "u-pic"), Code::Failed) && g.untouched());
}

TEST(after_cleanup_or_exit_nothing_is_touched) {
    Fake f;
    f.between = true;
    for (std::size_t i = 0; i < kOperationCount; ++i) CHECK(is(f.go(static_cast<Operation>(i), "u-pic"), Code::Failed));
    CHECK(f.calls.empty());
    Fake g;
    g.whileLooking = [&] { g.between = true; };
    CHECK(is(g.go(Operation::Show, "u-pic"), Code::Failed) && g.untouched());
}

TEST(what_cannot_be_read_is_failed) {
    Fake f;
    f.blind = true;
    CHECK(is(f.go(Operation::Show, "u-pic"), Code::Failed) && f.untouched());
    Fake g;
    g.throwsLook = true;
    CHECK(is(g.go(Operation::Show, "u-pic"), Code::Failed) && g.untouched());
}

// It may have been done, so nothing is said.
TEST(what_breaks_while_acting_has_no_answer) {
    Fake f;
    f.throwsAct = true;
    CHECK(!f.go(Operation::Show, "u-pic").answered && f.acted.size() == 1);
}

// OBS asks something while an output starts, and goes on with what is posted.
TEST(a_command_inside_another_does_nothing) {
    for (const bool throws : {false, true}) {
        Fake f;
        f.throwsAct = throws;
        std::vector<Outcome> inside;
        f.whileActing = [&] {
            CHECK(f.acted.size() == 1);
            if (f.acted.size() > 1) return; // it got in
            for (const Operation op : {Operation::Show, Operation::StreamStart, Operation::RecordStart}) inside.push_back(f.go(op, "u-pic"));
            inside.push_back(f.go(f.queued(Operation::Show, "u-pic"), t0 + 1h)); // late, and it says nothing else
        };
        CHECK(f.go(Operation::RecordStart).answered == !throws);
        CHECK(inside.size() == 4);
        for (const Outcome &o : inside) CHECK(is(o, Code::Failed));
        CHECK(f.calls == std::vector<std::string>{"act"});
        // After it, the next one runs, also when it ended in an error.
        f.whileActing = nullptr;
        f.throwsAct = false;
        CHECK(is(f.go(Operation::Show, "u-pic"), std::nullopt) && f.acted.size() == 2);
    }
}

// A walk of OBS takes a while, so what can be refused without one is.
TEST(what_needs_no_look_has_none) {
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const auto op = static_cast<Operation>(i);
        const bool items = itemised(*rowFor(op));
        for (const bool paused : {true, false}) {
            Fake f;
            f.blind = true; // OBS could not even be read
            if (paused) f.p.setPaused(true);
            else f.p.unbind();
            CHECK(is(f.go(op, "u-pic"), paused ? Code::Paused : Code::NotAllowed) && f.calls.empty());
        }
        Fake f;
        f.blind = true;
        CHECK(is(f.go(op, "u-pic"), items ? std::optional(Code::Failed) : std::nullopt));
        CHECK(f.calls == std::vector<std::string>{items ? "look" : "act"});
        if (items) continue;
        Fake g;
        CHECK(g.p.set("", *rowFor(op), Choice::Off));
        CHECK(is(g.go(op), Code::NotAllowed) && g.calls.empty());
    }
}

// Nothing about an item is found out by a command the streamer does not allow.
TEST(the_gate_comes_before_everything_about_an_item) {
    Fake f;
    f.result = Code::BadValue; // as a file-backed text is
    CHECK(f.p.set(f.coll, Row::Text, Choice::Off) && f.p.set(f.coll, Row::Show, Choice::Off));
    CHECK(f.p.set(f.coll, Row::Filters, Choice::Off) && f.p.set(f.coll, Row::SwitchScenes, Choice::Off));
    for (const char *source : {"u-text", "u-none", "u-pic"}) CHECK(is(f.go(Operation::Text, source), Code::NotAllowed));
    Queued place = f.queued(Operation::Show, "u-pic");
    for (const std::int64_t item : {2, 99}) {
        place.command.holder = "u-live";
        place.command.item = item;
        CHECK(is(f.go(place), Code::NotAllowed));
    }
    Queued filter = f.queued(Operation::FilterOn, "u-pic");
    for (const char *uuid : {"f-1", "f-none"}) {
        filter.command.filter = uuid;
        CHECK(is(f.go(filter), Code::NotAllowed));
    }
    Queued scene = f.queued(Operation::SwitchScene, "u-next");
    for (const char *name : {"Fade", "None", "Twice"}) {
        scene.command.transition = name;
        CHECK(is(f.go(scene), Code::NotAllowed));
    }
    CHECK(f.untouched());
    f.p.setPaused(true);
    CHECK(is(f.go(Operation::Text, "u-text"), Code::Paused) && is(f.go(Operation::StreamStart), Code::Paused) && f.untouched());
    f.p.setPaused(false);
    f.p.unbind();
    CHECK(is(f.go(Operation::Show, "u-pic"), Code::NotAllowed) && f.untouched());
}

TEST(what_is_allowed_and_not_there_is_not_found) {
    Fake f;
    CHECK(is(f.go(Operation::Text, "u-none"), Code::NotFound));
    f.program = "u-next";
    CHECK(is(f.go(Operation::Show, "u-pic"), Code::NotFound)); // not in the program scene
    f.program.clear();
    CHECK(is(f.go(Operation::Show, "u-pic"), Code::NotFound));
    Queued scene = f.queued(Operation::SwitchScene, "u-next");
    for (const char *name : {"None", "Twice"}) { // two of one name are no one
        scene.command.transition = name;
        CHECK(is(f.go(scene), Code::NotFound));
    }
    CHECK(f.untouched());
    scene.command.transition = "Fade";
    CHECK(is(f.go(scene), std::nullopt) && f.acted.size() == 1);
}

// The permissions and the collection are those of the moment.
TEST(everything_is_live) {
    Fake f;
    f.whileLooking = [&] { CHECK(f.p.set(f.coll, Row::Show, Choice::Off)); };
    CHECK(is(f.go(Operation::Show, "u-pic"), Code::NotAllowed) && f.untouched());
    Fake g;
    const std::string other = g.p.collectionId("Other");
    const Queued q = g.queued(Operation::Show, "u-pic");
    g.coll = other;
    CHECK(is(g.go(q), Code::WrongCollection));
    g.coll.clear(); // one the plugin has no ID for
    CHECK(is(g.go(q), Code::WrongCollection));
    g.coll = q.command.collection;
    g.inventory.collection = "Other"; // of another collection than its ID
    CHECK(is(g.go(q), Code::WrongCollection) && g.untouched());
}

TEST(a_transition_is_gated_on_the_preview_scene) {
    Fake f;
    CHECK(f.p.set(f.coll, Row::SwitchScenes, Choice::Chosen));
    CHECK(f.p.choose(f.coll, Row::SwitchScenes, "u-live", true));
    f.preview = "u-next";
    CHECK(is(f.go(Operation::Transition), Code::NotAllowed) && f.untouched());
    // The server cannot name it.
    Queued q = f.queued(Operation::Transition);
    q.command.source = "u-live";
    CHECK(is(f.go(q), Code::NotAllowed) && f.untouched());
    CHECK(f.p.choose(f.coll, Row::SwitchScenes, "u-next", true));
    CHECK(is(f.go(q), std::nullopt) && f.acted.size() == 1 && f.acted[0].source == "u-next");
    // A copy of a scene is in no inventory.
    f.acted.clear();
    f.preview = "u-copy";
    CHECK(f.p.set(f.coll, Row::SwitchScenes, Choice::All));
    CHECK(is(f.go(Operation::Transition), Code::NotFound) && f.untouched());
}

// No scene becomes program, so the gate is on the one that is, and then the
// act says Failed.
TEST(a_transition_outside_studio_mode) {
    Fake f;
    f.result = Code::Failed;
    CHECK(is(f.go(Operation::Transition), Code::Failed) && f.acted.size() == 1 && f.acted[0].source == "u-live");
    f.acted.clear();
    CHECK(f.p.set(f.coll, Row::SwitchScenes, Choice::Off));
    CHECK(is(f.go(Operation::Transition), Code::NotAllowed) && f.untouched());
    f.program.clear();
    CHECK(f.p.set(f.coll, Row::SwitchScenes, Choice::All));
    CHECK(is(f.go(Operation::Transition), Code::NotAllowed) && f.untouched());
}

TEST(an_output_needs_its_own_row) {
    Fake f;
    for (std::size_t r = 0; r < kRowCount; ++r)
        if (!itemised(static_cast<Row>(r))) CHECK(f.p.set("", static_cast<Row>(r), Choice::Off));
    CHECK(is(f.go(Operation::RecordStart), Code::NotAllowed) && f.untouched());
    CHECK(f.p.set("", Row::StreamStart, Choice::All));
    CHECK(is(f.go(Operation::StreamStop), Code::NotAllowed) && f.untouched());
    CHECK(f.p.set("", Row::Record, Choice::All));
    CHECK(is(f.go(Operation::RecordStart), std::nullopt) && f.acted.size() == 1 && f.acted[0].op == Operation::RecordStart);
}

// Every built operation is refused with its row off, and done with it on.
TEST(every_built_operation) {
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const auto op = static_cast<Operation>(i);
        const Row row = *rowFor(op);
        if (!built(op)) continue;
        Fake f;
        f.preview = "u-next";
        f.inventory.items.push_back({"u-all", "All", "browser_source", Form::Source, true, true, {{"u-live", 5}}, {{"f-a", "F"}}});
        std::string source = "u-all";
        if (row == Row::SwitchScenes) source = "u-next";
        if (row == Row::Text) source = "u-text";
        Queued q = f.queued(op, source);
        q.command.filter = "f-a";
        if (op == Operation::OrderAbove || op == Operation::OrderBelow) {
            q.command.holder = "u-live";
            q.command.item = 5;
            q.command.otherItem = 2;
        }
        CHECK(f.p.set(f.coll, row, Choice::Off));
        const bool refused = is(f.go(q), Code::NotAllowed) && f.untouched();
        CHECK(f.p.set(f.coll, row, Choice::All));
        const bool done = is(f.go(q), std::nullopt) && f.acted.size() == 1 && f.acted[0].op == op;
        if (!refused || !done) std::fprintf(stderr, "  %s\n", std::string(key(op)).c_str());
        CHECK(refused && done);
    }
}

TEST(a_name_is_the_source_s_and_never_a_text_or_an_id) {
    const ResolvedInventory inv = resolve(stageItems());
    Command c;
    c.text = "secret words";
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        c.op = static_cast<Operation>(i);
        c.source = "u-text";
        CHECK(nameFor(c, &inv) == "Deaths" && nameFor(c, nullptr).empty());
        for (const char *unknown : {"u-none", ""}) {
            c.source = unknown;
            CHECK(nameFor(c, &inv).empty());
        }
    }
}

// Against doing it: taking the item out, and putting it in there.
TEST(an_item_goes_just_above_or_below_another) {
    const std::vector<std::int64_t> all{10, 20, 30, 40, 50};
    for (const std::int64_t item : all)
        for (const std::int64_t other : all)
            for (const bool above : {true, false}) {
                const auto at = orderPosition(all, item, other, above);
                if (item == other) {
                    CHECK(!at);
                    continue;
                }
                CHECK(at.has_value());
                if (!at) continue;
                std::vector<std::int64_t> list = all;
                std::erase(list, item);
                CHECK(*at >= 0 && *at <= static_cast<int>(list.size()));
                list.insert(list.begin() + *at, item);
                const auto i = std::find(list.begin(), list.end(), item), o = std::find(list.begin(), list.end(), other);
                CHECK(i - o == (above ? 1 : -1));
            }
    CHECK(!orderPosition(all, 10, 99, true) && !orderPosition(all, 99, 10, true) && !orderPosition({}, 1, 2, false));
    CHECK(orderPosition({1, 2}, 1, 2, true) == 1 && orderPosition({1, 2}, 1, 2, false) == 0);
}

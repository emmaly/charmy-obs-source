// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/animate.h"
#include "core/brings.h"
#include "core/watcher.h"
#include "tests/check.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;
using Form = Inventory::Form;
using What = Raised::What;
using Keys = std::vector<std::string>;

static const MonotonicTime t0{std::chrono::hours(1)};

// Fake is a small OBS, which raises its signals as OBS does.
struct Fake final : Watcher::World {
    Permissions p;
    std::string coll;
    Inventory inventory;
    std::optional<ResolvedInventory> resolved;
    bool connected = true, blind = false;
    std::string onAir = "u-live";
    std::map<std::string, bool> mutes{{"u-mic", false}, {"u-clip", false}};
    std::map<std::string, double> volumes{{"u-mic", 1}, {"u-clip", 1}};
    std::map<std::string, Watcher::TextNow> texts{{"u-text", {false, "one"}}};
    std::map<std::string, bool> plays{{"u-clip", false}};
    std::map<std::string, bool> filters{{"f-1", true}};
    std::map<std::string, std::vector<Watcher::ItemNow>> holders;
    Wanted wanted;
    int fulls = 0, reads = 0;
    std::vector<wire::Event> sent;
    EventQueue queue;
    Watcher w{*this};
    MonotonicTime at = t0;

    static ItemPlace square(double x) { return {x, 0, 1, 1, 0, 0, 0, 0}; }

    Fake() {
        p.bindChannel("https://ch.army", "42");
        coll = p.collectionId("Main");
        for (const Row r : {Row::SeeScenes, Row::SeeSources, Row::SeeAudio, Row::SeeText, Row::SeeFilters, Row::SeeMedia, Row::SeeOutputs})
            CHECK(p.set(coll, r, Choice::All));
        inventory.collection = "Main";
        inventory.items = {
            {"u-live", "Live", "scene", Form::Scene, false, false, {}, {}},
            {"u-next", "Next", "scene", Form::Scene, false, false, {}, {}},
            {"u-mic", "Mic", "pulse_input_capture", Form::Source, true, false, {}, {}},
            {"u-clip", "Clip", "ffmpeg_source", Form::Source, true, true, {{"u-live", 1}}, {}},
            {"u-text", "Text", "text_ft2_source", Form::Source, false, false, {{"u-live", 2}}, {{"f-1", "Blur"}}},
        };
        holders["u-live"] = {{1, "u-clip", true, square(0)}, {2, "u-text", true, square(0)}};
        queue.open([] {});
        look();
        w.sync(at);
    }

    void look() { resolved = resolve(inventory); }

    Watcher::Now now() override { return {p, connected, blind || !resolved ? nullptr : &*resolved, coll}; }
    void connect(const Wanted &all) override { wanted = all; }
    std::string program() override { return onAir; }
    template <class V> static std::optional<V> get(const std::map<std::string, V> &all, const std::string &key) {
        const auto it = all.find(key);
        return it == all.end() ? std::nullopt : std::optional(it->second);
    }
    std::optional<bool> muted(const std::string &s) override { return get(mutes, s); }
    std::optional<double> volume(const std::string &s) override { return get(volumes, s); }
    std::optional<Watcher::TextNow> text(const std::string &s) override {
        ++reads;
        return get(texts, s);
    }
    std::optional<bool> playing(const std::string &s) override { return get(plays, s); }
    std::optional<bool> enabled(const std::string &, const std::string &f) override { return get(filters, f); }
    std::vector<Watcher::ItemNow> items(const std::string &holder) override { return holders[holder]; }
    std::optional<ItemPlace> place(const std::string &holder, std::int64_t id, const std::string &) override {
        ++reads;
        for (const auto &i : holders[holder])
            if (i.id == id) return i.place;
        return std::nullopt;
    }
    void send(const wire::Event &e) override { sent.push_back(e); }
    void full() override { ++fulls; }

    Watcher::ItemNow &itemOf(const std::string &holder, std::int64_t id) {
        for (auto &i : holders[holder])
            if (i.id == id) return i;
        return holders[holder].at(0);
    }

    // What OBS does, and raises.
    void raise(Raised r) {
        r.scope = CauseScope::current();
        r.at = at;
        queue.push(std::move(r));
    }
    void raise(What what, const std::string &source, const std::string &holder = {}, std::int64_t item = 0, bool on = false, double value = 0) {
        Raised r;
        r.what = what;
        r.source = source;
        r.holder = holder;
        r.item = item;
        r.on = on;
        r.value = value;
        raise(std::move(r));
    }
    void mute(const std::string &s, bool on) {
        mutes[s] = on;
        raise(What::Muted, s, {}, 0, on);
    }
    void fade(const std::string &s, double percent) {
        volumes[s] = volumeFromPercent(percent);
        raise(What::Volume, s, {}, 0, false, volumes[s]);
    }
    void write(const std::string &s, const std::string &text) {
        texts[s].text = text;
        raise(What::Settings, s);
    }
    void show(const std::string &holder, std::int64_t id, bool on) {
        itemOf(holder, id).shown = on;
        raise(What::Visible, itemOf(holder, id).source, holder, id, on);
    }
    void move(const std::string &holder, std::int64_t id, double x) {
        itemOf(holder, id).place[0] = x;
        raise(What::Transform, itemOf(holder, id).source, holder, id);
    }
    void scene(const std::string &uuid) {
        onAir = uuid;
        raise(What::Program, {});
    }
    void output(EventKind kind) {
        Raised r;
        r.what = What::Output;
        r.kind = kind;
        raise(std::move(r));
    }

    // The plugin's drain.
    void drain() {
        w.raised(queue.take(), at);
        w.tick(at);
    }
    void sync() {
        w.raised(queue.take(), at);
        w.sync(at);
    }
    // anew is a reset as the plugin does it.
    void anew() {
        w.drop(queue.take(), false, at);
        w.sync(at);
    }
    std::vector<wire::Event> events() { return std::exchange(sent, {}); }
    Keys keys() {
        drain();
        Keys out;
        for (const auto &e : events()) out.push_back(e.kind);
        return out;
    }
    Keys later(std::chrono::milliseconds by) {
        at += by;
        return keys();
    }
    // causes is of each that was sent.
    Keys causes() {
        drain();
        Keys out;
        for (const auto &e : events()) out.push_back(e.cause);
        return out;
    }
};

static std::int64_t number(const wire::Event &e, const std::string &key) {
    for (const auto &m : e.values)
        if (m.key == key) return m.value.integer().value_or(-1);
    return -1;
}
static std::string word(const wire::Event &e, const std::string &key) {
    for (const auto &m : e.values)
        if (m.key == key && m.value.string()) return *m.value.string();
    return "(none)";
}

TEST(wanted_is_what_a_row_allows) {
    Fake f;
    CHECK(f.wanted.audio == std::set<std::string>{"u-mic", "u-clip"} && f.wanted.text == std::set<std::string>{"u-text"});
    CHECK(f.wanted.media == std::set<std::string>{"u-clip"} && f.wanted.holders == std::set<std::string>{"u-live"});
    CHECK(f.wanted.filters.size() == 1 && f.wanted.items.size() == 2);
    CHECK(f.p.set(f.coll, Row::SeeSources, Choice::Off) && f.p.set(f.coll, Row::SeeText, Choice::Off));
    f.sync();
    CHECK(f.wanted.holders.empty() && f.wanted.items.empty() && f.wanted.text.empty() && f.wanted.audio.size() == 2);
    CHECK(f.p.set(f.coll, Row::SeeSources, Choice::Chosen) && f.p.choose(f.coll, Row::SeeSources, "u-text", true));
    f.sync();
    CHECK(f.wanted.items.size() == 1 && f.wanted.holders.size() == 1);
    f.p.setPaused(true);
    f.sync();
    CHECK(f.wanted.allowed.empty() && f.wanted.holders.empty() && f.wanted.audio.empty());
    f.p.setPaused(false);
    f.connected = false;
    f.sync();
    CHECK(f.wanted.allowed.empty());
    f.connected = true;
    f.p.unbind();
    f.sync();
    CHECK(f.wanted.allowed.empty());
}

TEST(every_kind_once) {
    Fake f;
    CHECK(f.keys().empty()); // a baseline
    f.scene("u-next");
    f.show("u-live", 1, false);
    f.show("u-live", 1, true);
    f.mute("u-mic", true);
    f.mute("u-mic", false);
    f.write("u-text", "two");
    f.filters["f-1"] = false;
    f.raise(What::Enabled, "f-1", {}, 0, false);
    f.filters["f-1"] = true;
    f.raise(What::Enabled, "f-1", {}, 0, true);
    f.raise(What::MediaStarted, "u-clip");
    f.raise(What::MediaPlayed, "u-clip");
    f.raise(What::MediaEnded, "u-clip");
    std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
    f.raise(What::Order, "u-live");
    f.output(EventKind::StreamStarted);
    CHECK(f.keys() == Keys{"scene_changed", "source_hidden", "source_shown", "muted", "unmuted", "text_changed", "filter_disabled",
                           "filter_enabled", "media_started", "media_ended", "order_changed", "stream_started"});
    f.fade("u-mic", 40);
    f.move("u-live", 2, 55);
    CHECK(f.keys().empty() && f.later(499ms).empty());
    CHECK(f.later(1ms) == Keys{"volume_changed", "moved"});
    CHECK(f.later(1h).empty());
}

TEST(what_each_says) {
    Fake f;
    f.scene("u-next");
    f.show("u-live", 1, false);
    f.write("u-text", "two");
    f.fade("u-mic", 70);
    f.fade("u-mic", 40);
    f.move("u-live", 2, 55);
    f.drain();
    f.at += 1s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 5);
    if (e.size() != 5) return;
    CHECK(e[0].uuid == "u-next" && e[0].fromUuid == "u-live" && e[0].collection == f.coll && e[0].cause.empty());
    CHECK(e[1].uuid == "u-clip" && e[1].sceneUuid == "u-live");
    CHECK(word(e[2], "text") == "two" && word(e[2], "previous") == "one");
    CHECK(number(e[3], "volume") == 40 && number(e[3], "previous") == 100);
    CHECK(number(e[4], "x") == 55 && e[4].sceneUuid == "u-live");
    for (std::size_t i = 0; i < e.size(); ++i) CHECK(e[i].seq == i + 1);
}

TEST(nothing_for_what_is_the_same) {
    Fake f;
    f.mute("u-mic", false);
    f.write("u-text", "one");
    f.move("u-live", 1, 0); // it grew, and did not move
    f.scene("u-live");
    f.raise(What::Order, "u-live");
    CHECK(f.keys().empty() && f.later(1s).empty());
}

TEST(not_allowed_is_not_read) {
    Fake f;
    CHECK(f.p.set(f.coll, Row::SeeText, Choice::Off) && f.p.set(f.coll, Row::SeeSources, Choice::Off));
    f.sync();
    f.reads = 0;
    f.write("u-text", "secret");
    f.move("u-live", 2, 9);
    f.show("u-live", 2, false);
    CHECK(f.keys().empty() && f.reads == 0);
}

TEST(a_files_text_is_a_baseline) {
    Fake f;
    f.texts["u-text"] = {true, ""};
    f.raise(What::Settings, "u-text");
    CHECK(f.keys().empty());
    f.texts["u-text"] = {false, "new"};
    f.raise(What::Settings, "u-text");
    CHECK(f.keys().empty());
    f.write("u-text", "newer");
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && word(e.at(0), "previous") == "new");
}

TEST(a_copy_of_a_scene_is_nothing) {
    Fake f;
    f.scene("u-copy");
    CHECK(f.keys().empty());
    f.scene("u-next");
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && e.at(0).fromUuid == "u-live");
}

// A new scene that is at once the program scene: the inventory is new first.
TEST(a_new_scene_is_told) {
    Fake f;
    f.inventory.items.push_back({"u-new", "New", "scene", Form::Scene, false, false, {}, {}});
    f.scene("u-new");
    f.look();
    f.w.sync(f.at); // the drain does this first
    CHECK(f.keys() == Keys{"scene_changed"});
}

TEST(a_new_item_is_a_baseline) {
    Fake f;
    f.inventory.items.push_back({"u-pic", "Pic", "image_source", Form::Source, false, false, {{"u-live", 3}}, {}});
    f.holders["u-live"].push_back({3, "u-pic", false, Fake::square(5)});
    f.show("u-live", 3, false);
    f.look();
    f.sync();
    CHECK(f.keys().empty());
    f.show("u-live", 3, true);
    CHECK(f.keys() == Keys{"source_shown"});
    f.move("u-live", 3, 6);
    f.drain();
    CHECK(f.later(500ms) == Keys{"moved"});
    // A signal that waits is not swallowed by a sync.
    f.mute("u-mic", true);
    f.look();
    f.sync();
    CHECK(f.keys() == Keys{"muted"});
}

// What stays changed is told, whatever was dropped.
TEST(a_full_queue_is_looked_up) {
    Fake f;
    f.mute("u-mic", true);
    f.fade("u-mic", 10);
    f.drain();
    f.events();
    for (int i = 0; i < 2000; ++i) f.mute("u-mic", i % 2 == 0);
    f.mutes["u-mic"] = true; // as it was
    f.fade("u-mic", 20);
    f.write("u-text", "two");
    f.filters["f-1"] = false;
    f.show("u-live", 1, false);
    f.move("u-live", 2, 9);
    f.onAir = "u-next";
    std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
    f.output(EventKind::StreamStarted);
    f.raise(What::MediaStarted, "u-clip");
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.keys() == Keys{"stream_started", "media_started", "media_ended", "scene_changed", "text_changed", "filter_disabled",
                           "source_hidden", "order_changed"});
    CHECK(f.fulls == 1);
    f.at += 1s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 2);
    for (const auto &one : e)
        if (one.kind == "volume_changed") CHECK(number(one, "volume") == 20 && number(one, "previous") == 100);
    f.mute("u-mic", false);
    CHECK(f.keys() == Keys{"unmuted"} && f.later(1h).empty());
}

// And as whose it was.
TEST(causes_after_a_full_queue) {
    Fake f;
    f.w.causes().expect({EventKind::TextChanged, "u-text", {}, "two", "c-1", f.at + kExpectSoon, 0, f.at});
    f.write("u-text", "two");
    {
        const CauseScope scope("c-2");
        f.show("u-live", 1, false);
    }
    const auto mark = [&] {
        f.fade("u-clip", 33);
        f.w.causes().moving({EventKind::VolumeChanged, "u-clip", {}, 0}, {percentFromVolume(f.volumes["u-clip"])}, "c-3", f.at);
    };
    mark();
    for (int i = 0; i < 2000; ++i) f.mute("u-mic", i % 2 == 0);
    f.mute("u-mic", true);
    f.at += 20s; // OBS stood still
    CHECK(f.causes() == Keys{"c-2", "", "c-1"});
    f.at += 1s;
    CHECK(f.causes() == Keys{"c-3"});
    // So many that some inside a call were dropped too. What came after, outside
    // it, is not the command's for that.
    {
        const CauseScope scope("c-4");
        for (int i = 0; i < 3000; ++i) f.fade("u-mic", i % 100);
    }
    f.write("u-text", "three");
    CHECK(f.causes() == Keys{""});
    f.at += 1s;
    CHECK(f.causes() == Keys{"c-4"});

    // A clip that is started while its start was lost.
    Fake g;
    g.w.causes().expect({EventKind::MediaStarted, "u-clip", {}, std::nullopt, "c-1", g.at + kExpectSoon, 0, g.at});
    g.plays["u-clip"] = true;
    g.w.recover(g.at);
    g.raise(What::MediaEnded, "u-clip");
    CHECK(g.causes() == Keys{"c-1"});
}

TEST(the_rate_loses_no_instant_event) {
    Fake f;
    for (int i = 0; i < 100; ++i) f.mute("u-mic", i % 2 == 0);
    f.fade("u-mic", 10);
    f.drain();
    CHECK(f.events().size() == 30);
    const auto next = f.w.next(f.at);
    CHECK(next && *next > f.at); // it does not spin
    CHECK(f.later(2s) == Keys{"volume_changed"}); // the rest came back to where it was
    // One that stays is told, from where it began.
    f.at += 10s;
    for (int i = 0; i < 101; ++i) {
        f.write("u-text", std::to_string(i));
        f.mute("u-mic", i % 2 == 0);
        f.drain();
    }
    CHECK(f.events().size() == 30);
    const auto more = f.w.next(f.at);
    CHECK(more && *more > f.at);
    f.at += 1s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && !f.w.next(f.at)); // muted is what was told last
    if (!e.empty()) CHECK(word(e[0], "text") == "100" && word(e[0], "previous") == "14");
}

// A hundred clips start at once. They go in order, and settled values between.
TEST(what_waits_goes_in_turn) {
    Fake f;
    for (int i = 0; i < 100; ++i) {
        const std::string n = std::to_string(i);
        f.inventory.items.push_back({"m" + n, "M", "ffmpeg_source", Form::Source, true, true, {}, {}});
        f.mutes["m" + n] = false;
        f.volumes["m" + n] = 1;
        f.plays["m" + n] = false;
    }
    f.look();
    f.sync();
    for (int i = 0; i < 100; ++i) f.mute("m" + std::to_string(i), true);
    f.fade("u-mic", 10);
    f.drain();
    CHECK(f.events().size() == 30);
    f.at += 40ms;
    f.w.raised(f.queue.take(), f.at);
    f.show("u-live", 1, false); // a token is there, but others wait
    f.drain();
    const auto first = f.events();
    CHECK(first.size() == 1 && first.at(0).uuid == "m30");
    f.at += 600ms; // the rate gives 18 or so
    f.drain();
    const auto e = f.events();
    CHECK(e.size() >= 10 && e.size() < 30);
    CHECK(std::any_of(e.begin(), e.begin() + 2, [](const auto &one) { return one.kind == "volume_changed"; }));
    std::size_t muted = 31;
    for (const auto &one : e)
        if (one.kind == "muted") CHECK(one.uuid == "m" + std::to_string(muted++));
}

TEST(what_waits_is_bounded) {
    Fake f;
    for (int i = 0; i < 400; ++i) {
        const std::string n = std::to_string(i);
        f.inventory.items.push_back({"m" + n, "M", "ffmpeg_source", Form::Source, true, true, {}, {}});
        f.mutes["m" + n] = false;
    }
    f.look();
    f.sync();
    for (int i = 0; i < 400; ++i) f.mute("m" + std::to_string(i), true);
    f.drain();
    CHECK(f.events().size() == 30 && f.fulls == 1); // once for the burst
    std::vector<std::string> told;
    for (int i = 0; i < 2000; ++i) {
        f.at += 10ms;
        f.drain();
        for (const auto &e : f.events()) told.push_back(e.uuid);
    }
    CHECK(told.size() == 300 && told.front() == "m100" && told.back() == "m399"); // the newest are kept
    for (int i = 0; i < 400; ++i) f.mute("m" + std::to_string(i), false); // and once for the next
    f.drain();
    CHECK(f.fulls == 2);
}

// The command of a full queue's lost signals is marked only on what settles.
TEST(a_full_queue_marks_only_what_settles) {
    Fake f;
    {
        const CauseScope scope("c-9");
        for (int i = 0; i < 3000; ++i) f.mute("u-mic", i % 2 == 0);
    }
    f.fade("u-clip", 20);
    f.drain();
    CHECK(f.w.causes().size() == 0);
}

// Two changes of one thing by two hands are two events.
TEST(what_waits_is_one_for_each_cause) {
    Fake f;
    const auto spend = [&] {
        f.at += 5s;
        for (int i = 0; i < 30; ++i) {
            f.write("u-text", std::to_string(i));
            f.drain();
        }
        f.events();
    };
    spend();
    {
        const CauseScope scope("c-1");
        f.show("u-live", 1, false);
    }
    f.show("u-live", 1, true);
    f.drain();
    f.at += 5s;
    f.drain();
    Keys keys;
    for (const auto &e : f.events()) keys.push_back(e.kind + ":" + e.cause);
    CHECK(keys == Keys{"source_hidden:c-1", "source_shown:"});

    spend();
    f.write("u-text", "streamer's");
    f.drain(); // one look a drain sees what both did
    f.w.causes().expect({EventKind::TextChanged, "u-text", {}, "hers", "c-1", f.at + kExpectSoon, 0, f.at});
    f.write("u-text", "hers");
    f.write("u-text", "hers"); // the same again changes nothing
    f.drain();
    f.at += 5s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 2);
    if (e.size() == 2) {
        CHECK(e[0].cause.empty() && word(e[0], "text") == "streamer's");
        CHECK(e[1].cause == "c-1" && word(e[1], "previous") == "streamer's");
    }
}

// The streamer drags what Charmy just set: hers is told, and then the drag.
TEST(a_settle_is_one_hand) {
    Fake f;
    {
        const CauseScope scope("c-1");
        f.move("u-live", 1, 50);
    }
    f.drain();
    f.at += 100ms;
    for (int i = 0; i < 10; ++i) {
        f.move("u-live", 1, 60 + i);
        f.drain();
        f.at += 20ms;
    }
    f.at += 1s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 2);
    if (e.size() == 2) CHECK(e[0].cause == "c-1" && number(e[0], "x") == 50 && e[1].cause.empty() && number(e[1], "x") == 69);
}

// Charmy's hide and mute, inside her call, and so many signals of another's after
// them that their own are dropped: they are hers all the same.
TEST(causes_of_a_call_whose_signals_were_dropped) {
    Fake f;
    const auto act = [&](Operation op, const std::string &source, const std::string &holder, std::int64_t item) {
        Command c;
        c.op = op;
        c.source = source;
        c.holder = holder;
        if (item) c.item = item;
        for (Expected &e : bringsOf(c, &*f.resolved, "c-1", f.at, f.at)) f.w.causes().expect(std::move(e));
        const CauseScope scope("c-1");
        if (op == Operation::Hide) f.show(holder, item, false);
        else f.mute(source, true);
    };
    act(Operation::Hide, "u-text", "u-live", 2);
    act(Operation::Mute, "u-mic", {}, 0);
    {
        const CauseScope scope("c-2");
        for (int i = 0; i < 3000; ++i) f.raise(What::MediaPlayed, "u-clip");
    }
    Keys keys;
    f.drain();
    for (const auto &e : f.events()) keys.push_back(e.kind + ":" + e.cause);
    std::sort(keys.begin(), keys.end());
    CHECK(keys == Keys{"muted:c-1", "source_hidden:c-1"});
}

// Charmy's animation and the streamer's drag, frame by frame: a few events, not
// one a frame.
TEST(a_settle_splits_at_most_every_half_second) {
    Fake f;
    int told = 0;
    for (int i = 0; i < 100; ++i) {
        if (i % 2 == 0) {
            const CauseScope scope("c-1");
            f.move("u-live", 1, i);
        } else {
            f.move("u-live", 1, i);
        }
        f.drain();
        told += static_cast<int>(f.events().size());
        f.at += 16ms;
    }
    f.at += 1s;
    f.drain();
    told += static_cast<int>(f.events().size());
    CHECK(told >= 2 && told <= 6);
}

// A value pushed out of Settle waits, and its next settle joins it.
TEST(a_settled_value_joins_what_waits) {
    Fake f;
    for (int i = 0; i < 300; ++i) {
        const std::string n = "a" + std::to_string(i);
        f.inventory.items.push_back({n, "A", "pulse_input_capture", Form::Source, true, false, {}, {}});
        f.volumes[n] = 1;
        f.mutes[n] = false;
    }
    f.look();
    f.sync();
    for (int i = 0; i < 130; ++i) f.mute("a" + std::to_string(i + 100), true); // 100 wait, for 3 seconds
    f.drain();
    f.events();
    for (int i = 0; i < 257; ++i) f.fade("a" + std::to_string(i), 50); // a0 is pushed out, and waits
    f.drain();
    f.at += 10ms;
    for (int i = 1; i < 257; ++i) f.fade("a" + std::to_string(i), 100); // back, so nothing of them is told
    f.fade("a0", 40);
    f.drain();
    std::vector<std::int64_t> a0;
    for (int i = 0; i < 3000; ++i) {
        f.at += 10ms;
        f.drain();
        for (const auto &e : f.events())
            if (e.uuid == "a0") a0.push_back(number(e, "volume"));
    }
    CHECK(a0 == std::vector<std::int64_t>{40});
}

TEST(what_waits_is_one_for_each_thing) {
    Fake f;
    for (int i = 0; i < 30; ++i) {
        f.write("u-text", std::to_string(i));
        f.drain();
    }
    f.events();
    f.scene("u-next");
    f.drain();
    f.show("u-live", 1, false);
    f.show("u-live", 1, true); // back
    f.show("u-live", 2, false);
    f.output(EventKind::StreamStarted);
    f.raise(What::MediaStarted, "u-clip");
    f.output(EventKind::StreamStopped);
    f.output(EventKind::StreamStarted); // the last of it
    f.filters["f-1"] = false;
    f.raise(What::Enabled, "f-1", {}, 0, false);
    {
        const CauseScope scope("c-1");
        f.mute("u-mic", true);
    }
    f.drain();
    f.scene("u-live"); // back
    f.drain();
    std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
    f.raise(What::Order, "u-live");
    f.drain();
    f.at += 5s;
    f.drain();
    Keys keys;
    for (const auto &e : f.events()) keys.push_back(e.kind + ":" + e.cause);
    CHECK(keys == Keys{"source_hidden:", "media_started:", "stream_stopped:", "stream_started:", "filter_disabled:", "muted:c-1",
                       "order_changed:"});
    // Narrowing takes only what is of it.
    f.at += 5s;
    for (int i = 0; i < 30; ++i) {
        f.write("u-text", std::to_string(i + 100));
        f.drain();
    }
    f.events();
    f.scene("u-next");
    std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
    f.raise(What::Order, "u-live");
    f.drain();
    CHECK(f.p.set(f.coll, Row::SeeScenes, Choice::Chosen) && f.p.choose(f.coll, Row::SeeScenes, "u-next", true));
    CHECK(f.p.set(f.coll, Row::SeeSources, Choice::Chosen) && f.p.choose(f.coll, Row::SeeSources, "u-text", true));
    f.sync();
    CHECK(f.p.set(f.coll, Row::SeeScenes, Choice::All) && f.p.set(f.coll, Row::SeeSources, Choice::All));
    f.sync();
    f.at += 5s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && e.at(0).kind == "scene_changed" && e.at(0).fromUuid.empty());
}

TEST(what_waits_goes_with_its_row_and_its_collection) {
    const auto spend = [](Fake &f) {
        for (int i = 0; i < 30; ++i) {
            f.write("u-text", std::to_string(i));
            f.drain();
        }
        f.events();
    };
    Fake f; // outputs turned off and on again
    spend(f);
    f.mute("u-mic", true);
    f.output(EventKind::StreamStarted);
    f.drain();
    CHECK(f.p.set(f.coll, Row::SeeOutputs, Choice::Off));
    f.sync();
    f.output(EventKind::StreamStopped);
    f.drain();
    CHECK(f.p.set(f.coll, Row::SeeOutputs, Choice::All));
    f.sync();
    CHECK(f.later(5s) == Keys{"muted"});

    Fake g; // the collection changes: the outputs stay, queued or waiting
    spend(g);
    g.mute("u-mic", true);
    g.fade("u-mic", 10);
    g.output(EventKind::StreamStarted);
    g.drain();
    g.output(EventKind::StreamStopped);
    g.mute("u-clip", true);
    g.blind = true;
    g.w.event(Motion::Event::Cleanup, g.queue.take(), g.at);
    g.w.sync(g.at);
    g.blind = false;
    g.w.sync(g.at);
    CHECK(g.later(5s) == Keys{"stream_started", "stream_stopped"});

    Fake h; // without an event of it
    spend(h);
    h.mute("u-mic", true);
    h.drain();
    h.blind = true;
    h.sync();
    h.blind = false;
    h.sync();
    CHECK(h.later(5s).empty());
}

// 250 children, by an animation, through the rate.
TEST(causes_of_a_big_group) {
    Fake f;
    f.inventory.items.push_back({"u-group", "Group", "group", Form::Group, false, false, {{"u-next", 9}}, {}});
    f.holders["u-next"] = {{9, "u-group", true, Fake::square(0)}};
    for (int i = 1; i <= 250; ++i) {
        f.inventory.items.push_back({"g" + std::to_string(i), "G", "image_source", Form::Source, false, false, {{"u-group", i}}, {}});
        f.holders["u-group"].push_back({i, "g" + std::to_string(i), true, Fake::square(0)});
    }
    f.look();
    f.sync();
    Command c;
    c.op = Operation::Position;
    c.source = "g1";
    c.holder = "u-group";
    c.item = 1;
    for (int tick = 1; tick <= 30; ++tick) {
        for (Expected &e : bringsOf(c, &*f.resolved, "c-1", f.at, f.at)) f.w.causes().expect(std::move(e));
        f.at += 16ms;
        for (int i = 1; i <= 250; ++i) f.move("u-group", i, tick * 10 + i);
        f.move("u-next", 9, -tick * 10);
        f.drain();
    }
    std::size_t told = 0;
    for (int i = 0; i < 2000; ++i) {
        f.at += 10ms;
        f.drain();
        for (const auto &e : f.events()) {
            CHECK(e.cause == "c-1" && e.kind == "moved");
            ++told;
        }
    }
    CHECK(told == 251);
    f.move("u-group", 7, 5); // the streamer's
    f.drain();
    f.at += 1s;
    CHECK(f.causes() == Keys{""});
}

// The streamer restarts a clip, and Charmy does before that is drained.
TEST(causes_of_what_was_raised_before) {
    Fake f;
    f.raise(What::MediaStarted, "u-clip");
    f.raise(What::MediaPlayed, "u-clip");
    f.at += 100ms;
    Command c;
    c.op = Operation::MediaRestart;
    c.source = "u-clip";
    for (Expected &e : bringsOf(c, &*f.resolved, "c-1", f.at, f.at)) f.w.causes().expect(std::move(e));
    f.w.causes().mediaStarted("u-clip", "c-1", f.at);
    f.at += 20ms;
    f.raise(What::MediaEnded, "u-clip"); // of hers, at once
    CHECK(f.causes() == Keys{"", "c-1"});
    f.raise(What::MediaStarted, "u-clip");
    f.raise(What::MediaPlayed, "u-clip");
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.causes() == Keys{"c-1", "c-1"});
}

// A clip that plays at a baseline, as after a collection's load, is part of it.
TEST(an_end_is_of_a_start_that_was_told) {
    Fake f;
    f.plays["u-clip"] = true;
    f.anew();
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.keys().empty());
    f.raise(What::MediaStarted, "u-clip"); // as VLC's late start after a load
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.keys() == Keys{"media_started", "media_ended"});
    f.raise(What::MediaStarted, "u-clip");
    f.drain();
    f.events();
    CHECK(f.p.set(f.coll, Row::SeeMedia, Choice::Off)); // and turned on again
    f.sync();
    CHECK(f.p.set(f.coll, Row::SeeMedia, Choice::All));
    f.sync();
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.keys().empty());
    // One of Charmy's is told.
    f.w.causes().mediaStarted("u-clip", "c-1", f.at);
    f.anew();
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.causes() == Keys{"c-1"});
}

TEST(a_stop_ends_in_either_order) {
    for (const bool hers : {false, true})
        for (const bool endFirst : {false, true}) {
            Fake f;
            f.raise(What::MediaStarted, "u-clip");
            f.raise(What::MediaPlayed, "u-clip");
            f.drain();
            f.events();
            if (hers) f.w.causes().expect({EventKind::MediaEnded, "u-clip", {}, std::nullopt, "c-1", f.at + kExpectSoon, 0, f.at});
            if (endFirst) f.raise(What::MediaEnded, "u-clip");
            f.raise(What::MediaStopped, "u-clip");
            if (!endFirst) f.raise(What::MediaEnded, "u-clip");
            f.drain();
            const auto e = f.events();
            CHECK(e.size() == 1 && e.at(0).kind == "media_ended" && e.at(0).cause == (hers ? "c-1" : ""));
        }
}

// Her clip is hers whatever was dropped on the way.
TEST(causes_of_a_clip_through_a_pause) {
    const auto expect = [](Fake &f) {
        f.w.causes().expect({EventKind::MediaStarted, "u-clip", {}, std::nullopt, "c-1", f.at + kExpectSoon, 0, f.at});
        f.plays["u-clip"] = true;
    };
    Fake f; // its start was queued, and dropped
    expect(f);
    f.raise(What::MediaStarted, "u-clip");
    f.anew();
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.causes() == Keys{"c-1"});

    Fake g; // it started while the row was off
    CHECK(g.p.set(g.coll, Row::SeeMedia, Choice::Off));
    g.sync();
    expect(g);
    g.at += 30s;
    CHECK(g.p.set(g.coll, Row::SeeMedia, Choice::All));
    g.sync();
    g.raise(What::MediaEnded, "u-clip");
    CHECK(g.causes() == Keys{"c-1"});

    Fake h; // turned off and on as it plays
    expect(h);
    h.raise(What::MediaStarted, "u-clip");
    h.drain();
    h.events();
    CHECK(h.p.set(h.coll, Row::SeeMedia, Choice::Off));
    h.sync();
    CHECK(h.p.set(h.coll, Row::SeeMedia, Choice::All));
    h.sync();
    h.raise(What::MediaEnded, "u-clip");
    CHECK(h.causes() == Keys{"c-1"});

    Fake i; // a start of the streamer's that was dropped is still hers
    i.w.causes().mediaStarted("u-clip", "c-1", i.at);
    i.plays["u-clip"] = true;
    i.at += 1s;
    i.raise(What::MediaStarted, "u-clip");
    i.anew();
    i.raise(What::MediaEnded, "u-clip");
    CHECK(i.causes().empty()); // the streamer's, and playing at the baseline

    Fake j; // a play of a paused one, with no start
    j.plays["u-clip"] = true;
    j.anew();
    j.w.causes().expect({EventKind::MediaStarted, "u-clip", {}, std::nullopt, "c-2", j.at + kExpectSoon, 0, j.at});
    j.raise(What::MediaPlayed, "u-clip");
    j.raise(What::MediaEnded, "u-clip");
    CHECK(j.causes() == Keys{"c-2"});
}

// One look sees what all of a drain's signals brought.
TEST(causes_of_one_look) {
    for (const bool first : {true, false}) {
        Fake f;
        const auto two = [&](auto raise) {
            if (!first) raise();
            {
                const CauseScope scope("c-1");
                raise();
            }
            if (first) raise();
        };
        std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
        two([&] { f.raise(What::Order, "u-live"); });
        CHECK(f.causes() == Keys{"c-1"});
        two([&] { f.move("u-live", 1, 5); });
        f.drain();
        f.at += 1s;
        CHECK(f.causes() == Keys{"c-1"});
    }
    // The look saw it before the signal inside the call was drained.
    Fake g;
    g.move("u-live", 1, 5);
    g.drain();
    {
        const CauseScope scope("c-1");
        g.raise(What::Transform, "u-clip", "u-live", 1);
    }
    g.drain();
    g.at += 1s;
    CHECK(g.causes() == Keys{"c-1"});
    // A group's move, and later, in the same drain, a signal that moves nothing.
    Fake h;
    h.w.causes().expect({EventKind::Moved, {}, "u-live", std::nullopt, "c-1", h.at + kExpectSoon, 0, h.at, true});
    h.move("u-live", 1, 5);
    h.at += 5s;
    h.move("u-live", 1, 5);
    h.drain();
    h.at += 1s;
    CHECK(h.causes() == Keys{"c-1"});
    // A text of hers, after a signal from before her command.
    Fake k;
    k.raise(What::Settings, "u-text");
    k.at += 10ms;
    k.w.causes().expect({EventKind::TextChanged, "u-text", {}, "two", "c-1", k.at + kExpectSoon, 0, k.at});
    k.write("u-text", "two");
    CHECK(k.causes() == Keys{"c-1"});
}

TEST(still_is_from_the_last_signal) {
    Fake f;
    f.move("u-live", 1, 5);
    f.at += 400ms;
    {
        const CauseScope scope("c-1"); // so that the queue does not make them one
        f.move("u-live", 1, 6);
    }
    f.at += 200ms;
    CHECK(f.keys().empty() && f.later(299ms).empty() && f.later(1ms) == Keys{"moved"});
    CHECK(!f.w.next(f.at));
    f.fade("u-mic", 10);
    f.drain();
    CHECK(f.w.next(f.at) == f.at + 500ms); // and not asked of before
}

TEST(two_items_of_one_source_are_two) {
    Fake f;
    f.inventory.items[3].in.push_back({"u-live", 3});
    f.holders["u-live"].push_back({3, "u-clip", true, Fake::square(0)});
    f.look();
    f.sync();
    f.move("u-live", 1, 5);
    f.move("u-live", 3, 6);
    f.drain();
    CHECK(f.later(1s) == Keys{"moved", "moved"});
}

TEST(a_row_just_turned_off_is_not_read) {
    Fake f;
    f.write("u-text", "secret");
    f.reads = 0;
    CHECK(f.p.set(f.coll, Row::SeeText, Choice::Off));
    f.sync(); // which takes the queue first
    CHECK(f.reads == 0 && f.keys().empty());
}

TEST(a_sync_swallows_no_change) {
    Fake f;
    f.scene("u-next");
    f.w.sync(f.at);
    CHECK(f.keys() == Keys{"scene_changed"});
    // A change of order as an item comes.
    f.inventory.items.push_back({"u-pic", "Pic", "image_source", Form::Source, false, false, {{"u-live", 3}}, {}});
    f.holders["u-live"].push_back({3, "u-pic", true, Fake::square(0)});
    std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
    f.look();
    f.w.sync(f.at);
    CHECK(f.keys() == Keys{"order_changed"});
    // But none when the scene itself went, and came back.
    const Inventory all = f.inventory;
    std::erase_if(f.inventory.items, [](const auto &i) { return i.uuid == "u-live"; });
    for (auto &i : f.inventory.items) i.in.clear();
    f.look();
    f.sync();
    f.inventory = all;
    std::swap(f.holders["u-live"][0], f.holders["u-live"][1]);
    f.look();
    f.sync();
    CHECK(f.keys().empty());
}

TEST(the_scene_of_a_reconnect_is_a_baseline) {
    Fake f;
    f.connected = false;
    f.anew();
    f.onAir = "u-next";
    f.connected = true;
    f.anew();
    f.raise(What::Program, {}); // as a transition ends
    CHECK(f.keys().empty());
    CHECK(f.p.set(f.coll, Row::SeeScenes, Choice::Chosen) && f.p.choose(f.coll, Row::SeeScenes, "u-live", true));
    f.anew();
    f.scene("u-live"); // and the first change after it is told, also from one that is not allowed
    CHECK(f.keys() == Keys{"scene_changed"});
}

TEST(what_waits_is_checked_when_it_leaves) {
    Fake f;
    for (int i = 0; i < 40; ++i) {
        f.write("u-text", std::to_string(i));
        f.drain();
    }
    f.output(EventKind::StreamStarted);
    f.mute("u-mic", true);
    f.drain();
    CHECK(f.events().size() == 30);
    CHECK(f.p.set(f.coll, Row::SeeText, Choice::Off));
    f.sync();
    CHECK(f.p.set(f.coll, Row::SeeText, Choice::All)); // at once again: what waited is from before
    f.sync();
    CHECK(f.later(5s) == Keys{"stream_started", "muted"});
    f.mute("u-mic", false);
    f.fade("u-mic", 10); // held as it pauses, and so is a move
    f.move("u-live", 1, 5);
    f.drain();
    f.events();
    f.p.setPaused(true);
    f.anew();
    f.p.setPaused(false);
    f.anew();
    CHECK(f.later(5s).empty());
    f.write("u-text", "new");
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && word(e.at(0), "previous") == "39");
}

TEST(narrowing_one_row_keeps_the_rest) {
    Fake f;
    f.fade("u-mic", 40);
    f.fade("u-clip", 30);
    f.drain();
    CHECK(f.p.set(f.coll, Row::SeeText, Choice::Off));
    f.sync();
    CHECK(f.p.set(f.coll, Row::SeeAudio, Choice::Chosen) && f.p.choose(f.coll, Row::SeeAudio, "u-clip", true));
    f.sync();
    CHECK(f.p.choose(f.coll, Row::SeeAudio, "u-mic", true));
    f.sync();
    f.at += 1s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && e.at(0).uuid == "u-clip" && number(e.at(0), "previous") == 100);
}

TEST(granting_tells_nothing_from_before) {
    Fake f;
    CHECK(f.p.set(f.coll, Row::SeeAudio, Choice::Off) && f.p.set(f.coll, Row::SeeScenes, Choice::Off));
    f.sync();
    f.mute("u-mic", true);
    f.scene("u-next");
    CHECK(f.keys().empty());
    CHECK(f.p.set(f.coll, Row::SeeAudio, Choice::All) && f.p.set(f.coll, Row::SeeScenes, Choice::All));
    f.sync();
    f.mute("u-mic", true);
    f.scene("u-next"); // OBS says it again as a transition ends
    CHECK(f.keys().empty());
    f.mute("u-mic", false);
    f.scene("u-live");
    CHECK(f.keys() == Keys{"unmuted", "scene_changed"});
}

TEST(pause_and_reconnect_are_a_baseline) {
    for (const bool pause : {true, false}) {
        Fake f;
        f.fade("u-mic", 40);
        f.mute("u-mic", true);
        f.drain();
        f.events();
        for (int i = 0; i < 60; ++i) f.mute("u-mic", i % 2 == 0);
        const auto set = [&](bool on) {
            if (pause) f.p.setPaused(!on);
            else f.connected = on;
            f.anew();
        };
        f.drain();
        f.events();
        set(false);
        f.write("u-text", "meanwhile");
        f.output(EventKind::StreamStarted);
        CHECK(f.later(1s).empty());
        set(true);
        CHECK(f.later(5s).empty());
        f.write("u-text", "after");
        f.drain();
        const auto e = f.events();
        CHECK(e.size() == 1 && word(e.at(0), "previous") == "meanwhile");
    }
}

TEST(only_outputs_while_the_collection_changes) {
    Fake f;
    f.fade("u-mic", 40);
    f.drain();
    f.blind = true;
    f.anew();
    f.mute("u-mic", true);
    f.scene("u-next");
    f.output(EventKind::RecordingStopped);
    CHECK(f.keys() == Keys{"recording_stopped"} && f.later(1s).empty());
    f.blind = false;
    f.sync();
    CHECK(f.keys().empty());
}

TEST(causes_of_what_comes_in_the_call) {
    Fake f;
    {
        const CauseScope scope("c-1");
        f.mute("u-mic", true);
        f.show("u-live", 1, false);
    }
    f.mute("u-mic", false);
    CHECK(f.causes() == Keys{"c-1", "c-1", ""});
}

// A fade by Charmy, then by the streamer, then by both.
TEST(causes_of_what_settles) {
    Fake f;
    const auto set = [&](double percent) {
        const CauseScope scope("c-1");
        f.fade("u-mic", percent);
        f.w.causes().moving({EventKind::VolumeChanged, "u-mic", {}, 0}, {percentFromVolume(f.volumes["u-mic"])}, "c-1", f.at);
    };
    for (int i = 0; i < 10; ++i) {
        set(90 - i);
        CHECK(f.later(16ms).empty());
    }
    f.at += 1s;
    CHECK(f.causes() == Keys{"c-1"});
    f.fade("u-mic", 20);
    f.drain();
    f.at += 1s;
    CHECK(f.causes() == Keys{""});
    set(50);
    f.fade("u-mic", 55); // two hands: hers is told, and then the streamer's
    f.drain();
    f.at += 1s;
    CHECK(f.causes() == Keys{"c-1", ""});
    // What a script set inside the call is told as Charmy's.
    {
        const CauseScope scope("c-2");
        f.move("u-live", 1, 77);
    }
    f.drain();
    f.at += 1s;
    CHECK(f.causes() == Keys{"c-2"});
}

// A stall: a fade and a text of Charmy's are drained 20 seconds late.
TEST(causes_after_a_stall) {
    Fake f;
    f.w.causes().expect({EventKind::TextChanged, "u-text", {}, "two", "c-1", f.at + kExpectSoon});
    f.write("u-text", "two");
    f.w.causes().expect({EventKind::Moved, "u-clip", "u-live", std::nullopt, "c-2", f.at + kExpectSoon, 1});
    f.at += 1s;
    f.move("u-live", 1, 5);
    f.at += 20s;
    CHECK(f.causes() == Keys{"c-1", "c-2"});
}

TEST(causes_of_media) {
    Fake f;
    f.w.causes().expect({EventKind::MediaStarted, "u-clip", {}, std::nullopt, "c-1", f.at + kExpectSoon});
    f.raise(What::MediaStarted, "u-clip");
    f.raise(What::MediaPlayed, "u-clip");
    CHECK(f.causes() == Keys{"c-1"});
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.causes() == Keys{"c-1"});
    f.raise(What::MediaStarted, "u-clip");
    f.raise(What::MediaPlayed, "u-clip");
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.causes() == Keys{"", ""});
    // Set by the act, and then the source plays nothing when it is watched anew.
    f.w.causes().mediaStarted("u-clip", "c-2", f.at);
    f.anew();
    CHECK(f.w.causes().size() == 0);
    f.w.causes().mediaStarted("u-clip", "c-2", f.at);
    f.plays["u-clip"] = true;
    f.anew();
    CHECK(f.w.causes().size() == 1);
    f.raise(What::MediaEnded, "u-clip");
    CHECK(f.causes() == Keys{"c-2"});
    std::erase_if(f.inventory.items, [](const auto &i) { return i.uuid == "u-clip"; });
    f.look();
    f.sync();
    CHECK(f.w.causes().size() == 0);
}

TEST(causes_survive_a_drop_and_go_with_the_link) {
    for (const auto event : {Motion::Event::Dropped, Motion::Event::Refused, Motion::Event::Disconnected, Motion::Event::Linked,
                             Motion::Event::ServerChanged, Motion::Event::Cleanup, Motion::Event::Exit}) {
        const bool kept = event == Motion::Event::Dropped || event == Motion::Event::Refused;
        Fake f;
        f.w.causes().mediaStarted("u-clip", "c-1", f.at);
        f.fade("u-mic", 40);
        f.drain();
        f.w.event(event, f.queue.take(), f.at);
        CHECK(f.w.causes().size() == (kept ? 1u : 0u));
        CHECK(f.later(1s).empty());
    }
}

// An expected output is used up also when it is not told.
TEST(outputs_are_asked_for_their_cause) {
    Fake f;
    f.w.causes().expect({EventKind::StreamStarted, {}, {}, std::nullopt, "c-1", f.at + kExpectOutput});
    f.connected = false;
    f.anew();
    f.output(EventKind::StreamStarted);
    CHECK(f.keys().empty() && f.w.causes().size() == 0);
    f.connected = true;
    f.anew();
    f.output(EventKind::StreamStopped);
    CHECK(f.causes() == Keys{""});
    CHECK(f.p.set(f.coll, Row::SeeOutputs, Choice::Off));
    f.sync();
    f.output(EventKind::StreamStarted);
    CHECK(f.keys().empty());
}

TEST(the_same_signal_is_read_once_a_drain) {
    Fake f;
    f.reads = 0;
    for (int i = 0; i < 500; ++i) f.move("u-live", 1, i);
    f.drain();
    CHECK(f.reads == 1);
    f.at += 1s;
    f.drain();
    const auto e = f.events();
    CHECK(e.size() == 1 && number(e.at(0), "x") == 499);
}

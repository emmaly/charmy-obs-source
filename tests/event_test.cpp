// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/event.h"
#include "core/json.h"
#include "tests/check.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace charmy;
using Form = Inventory::Form;

static std::string readFile(const std::string &p) {
    std::ifstream in(p, std::ios::binary);
    std::string s{std::istreambuf_iterator<char>(in), {}};
    while (s.ends_with('\n')) s.pop_back();
    return s;
}

static std::string repeat(std::string_view s, std::size_t n) {
    std::string out;
    while (n--) out += s;
    return out;
}

struct KindRow {
    std::string key, row;
    bool item, scene;
    std::set<std::string> values;
};

static const std::vector<KindRow> &eventsFile() {
    static const std::vector<KindRow> all = [] {
        std::vector<KindRow> out;
        const auto parsed = json::parse(readFile(CHARMY_TESTDATA "/events.json"));
        for (const json::Value &e : *parsed.value.find("events")->array()) {
            KindRow r{*e.find("Key")->string(), *e.find("Row")->string(), *e.find("Item")->boolean(), *e.find("Scene")->boolean(), {}};
            if (const json::Array *values = e.find("Values")->array())
                for (const json::Value &v : *values) r.values.insert(*v.string());
            out.push_back(std::move(r));
        }
        return out;
    }();
    return all;
}

static std::vector<EventKind> kinds() {
    std::vector<EventKind> out;
    for (std::size_t i = 0; i < kEventKindCount; ++i) out.push_back(static_cast<EventKind>(i));
    return out;
}

static bool isOutput(EventKind k) { return k >= EventKind::StreamStarted && k < EventKind::Count; }

// No name here is part of another, so a search of the raw bytes finds exactly
// what left. u-all is one that every source row is about.
static Inventory studio() {
    Inventory inv;
    inv.collection = "ZCollection";
    inv.items = {
        {"u-live", "ZLive", "scene", Form::Scene, false, false, {}, {{"f-live", "ZLiveFilter"}}},
        {"u-back", "ZBackstage", "scene", Form::Scene, false, false, {}, {}},
        {"u-grp", "ZGroup", "group", Form::Group, false, false, {{"u-live", 4}}, {}},
        {"u-all", "ZEvery", "text_gdiplus", Form::Source, true, true, {{"u-live", 1}, {"u-grp", 1}}, {{"f-1", "ZBlur"}, {"f-2", "ZGlow"}}},
        {"u-two", "ZSecond", "image_source", Form::Source, false, false, {{"u-live", 2}}, {{"f-two", "ZTwoFilter"}}},
        {"u-hid", "ZHidden", "image_source", Form::Source, false, false, {{"u-live", 3}}, {}},
    };
    return inv;
}

struct Setup {
    Permissions p;
    std::string coll;
    ResolvedInventory inv = resolve(studio());

    Setup() {
        p.bindChannel("https://ch.army", "42");
        coll = p.collectionId("ZCollection");
    }
    void set(Row row, Choice choice) { CHECK(p.set(coll, row, choice)); }
    void choose(Row row, const std::string &uuid, bool on = true) { CHECK(p.choose(coll, row, uuid, on)); }
    void only(Row row, std::vector<std::string> uuids) {
        set(row, Choice::Chosen);
        for (const std::string &u : uuids) choose(row, u);
    }
    void all() {
        for (std::size_t i = 0; i < kRowCount; ++i) set(static_cast<Row>(i), Choice::All);
    }
    std::optional<wire::Event> tell(const Seen &s) const { return tellable(s, p, inv, coll); }
    std::string frame(const Seen &s) const {
        const auto e = tell(s);
        return e ? wire::event(*e).value_or("unbuilt") : "";
    }
};

// seen gives each kind everything, what it does not use included.
static Seen seen(EventKind kind) {
    Seen s;
    s.kind = kind;
    const bool scene = kind == EventKind::SceneChanged || kind == EventKind::OrderChanged;
    s.source = scene ? "u-live" : "u-all";
    s.holder = "u-live";
    s.item = 1;
    s.from = "u-back";
    s.filter = "f-1";
    s.text = "ZText";
    s.previous = "ZPrevious";
    s.volume = 50;
    s.previousVolume = 80;
    s.x = 960;
    s.y = -20;
    s.cause = "cmd-7";
    s.before = {"u-all", "u-two", "u-hid"};
    s.after = {"u-two", "u-all", "u-hid"};
    return s;
}

// needs is what must be chosen for the seen change to be told.
static std::vector<std::string> needs(EventKind kind) {
    if (kind == EventKind::SceneChanged) return {"u-live"};
    if (kind == EventKind::OrderChanged) return {"u-all", "u-two"};
    return {"u-all"};
}

static const json::Value *value(const std::optional<wire::Event> &e, std::string_view name) {
    if (!e) return nullptr;
    for (const json::Member &m : e->values)
        if (m.key == name) return &m.value;
    return nullptr;
}

static std::string text(const std::optional<wire::Event> &e, std::string_view name) {
    const json::Value *v = value(e, name);
    return v && v->string() ? *v->string() : "(none)";
}

static std::optional<std::int64_t> whole(const std::optional<wire::Event> &e, std::string_view name) {
    const json::Value *v = value(e, name);
    return v ? v->integer() : std::nullopt;
}

static void show(EventKind kind, bool ok) {
    CHECK(ok);
    if (!ok) std::fprintf(stderr, "  %s\n", std::string(key(kind)).c_str());
}

TEST(keys_are_the_wires) {
    CHECK(eventsFile().size() == kEventKindCount && kEventKindCount == 24);
    std::vector<std::string> keys;
    for (std::size_t i = 0; i < eventsFile().size() && i < kEventKindCount; ++i) {
        const EventKind kind = static_cast<EventKind>(i);
        keys.push_back(eventsFile()[i].key);
        CHECK(key(kind) == eventsFile()[i].key);
        CHECK(key(rowFor(kind)) == eventsFile()[i].row);
        CHECK(!operationFromKey(key(kind)));
        CHECK(isOutput(kind) == (!eventsFile()[i].item && !eventsFile()[i].scene));
    }
    CHECK(supportedEvents() == keys);
    CHECK(key(EventKind::Count).empty() && key(static_cast<EventKind>(-1)).empty());
    CHECK(rowFor(EventKind::Count) == Row::Count && rowFor(static_cast<EventKind>(-1)) == Row::Count);
}

TEST(a_kind_that_does_not_exist_is_nothing) {
    Setup s;
    s.all();
    CHECK(s.tell(seen(EventKind::Muted)).has_value());
    CHECK(!s.tell(seen(EventKind::Count)) && !s.tell(seen(static_cast<EventKind>(-1))) && !s.tell(Seen{}));
}

// fixturePermissions have the fixtures' collection ID.
static Permissions fixturePermissions() {
    json::Object rows;
    for (std::size_t i = 0; i < kRowCount; ++i) {
        if (!itemised(static_cast<Row>(i))) continue;
        json::Object row;
        row.push_back({"choice", "all"});
        row.push_back({"items", json::Array()});
        rows.push_back({std::string(key(static_cast<Row>(i))), std::move(row)});
    }
    const std::string body = R"({"version":1,"server":"https://ch.army","channel":"42","paused":false,"outputs":{"see_outputs":"all"},)"
                             R"("collections":[{"id":"col-1","name":"C","rows":)" + json::write(rows) + "}]}";
    LoadResult loaded = Permissions::load(sealPermissions(body));
    CHECK(loaded.error.empty());
    loaded.permissions.bindChannel("https://ch.army", "42");
    return loaded.permissions;
}

TEST(each_fixture_is_produced) {
    const Permissions p = fixturePermissions();
    for (const EventKind kind : kinds()) {
        const std::string name(key(kind));
        const std::string want = readFile(CHARMY_TESTDATA "/wire/event_" + name + ".json");
        const auto parsed = json::parse(want);
        const json::Value *e = parsed.value.find("event");
        CHECK(e != nullptr);
        if (!e) continue;
        const auto str = [](const json::Value *from, const char *k) {
            const json::Value *v = from ? from->find(k) : nullptr;
            return v && v->string() ? *v->string() : std::string();
        };
        const json::Value *values = e->find("values");
        const auto num = [&](const char *k) {
            const json::Value *v = values ? values->find(k) : nullptr;
            return v ? v->number() : std::nullopt;
        };
        const std::string one = "11111111-1111-1111-1111-111111111111", two = "22222222-2222-2222-2222-222222222222";
        const bool sceneKind = kind == EventKind::SceneChanged;
        Inventory inv;
        inv.collection = "C";
        inv.items = {
            {one, sceneKind ? str(values, "scene") : str(values, "source"), "text_gdiplus", sceneKind ? Form::Scene : Form::Source, true, true,
             {{two, 9}}, {{"f", str(values, "filter")}}},
            {two, sceneKind ? str(values, "from_scene") : str(values, "scene"), "scene", Form::Scene, false, false, {}, {}},
            {"b", "B", "image_source", Form::Source, false, false, {{two, 8}}, {}},
        };
        Seen s;
        s.kind = kind;
        s.source = str(e, "uuid");
        s.holder = two;
        s.item = 9;
        s.from = str(e, "from_uuid");
        s.filter = "f";
        s.text = str(values, "text");
        s.previous = str(values, "previous");
        s.volume = num("volume");
        s.previousVolume = num("previous");
        s.x = num("x");
        s.y = num("y");
        s.cause = str(e, "cause");
        s.before = {one, "b"};
        s.after = {"b", one};
        auto told = tellable(s, p, resolve(inv), "col-1");
        CHECK(told.has_value());
        if (!told) continue;
        if (const json::Value *seq = e->find("seq")) told->seq = static_cast<std::uint64_t>(seq->integer().value_or(0));
        show(kind, wire::event(*told) == want);
    }
}

TEST(every_kind_and_choice) {
    for (const EventKind kind : kinds()) {
        const Row row = rowFor(kind);
        Setup s;
        s.all(); // and no other row stands in for its own
        show(kind, s.tell(seen(kind)).has_value());
        s.set(row, Choice::Off);
        show(kind, !s.tell(seen(kind)));
        if (itemised(row)) {
            s.only(row, {"u-hid", "u-back", "u-grp"}); // without
            show(kind, !s.tell(seen(kind)));
            s.only(row, needs(kind)); // with
            show(kind, s.tell(seen(kind)).has_value());
            s.choose(row, needs(kind)[0], false);
            show(kind, !s.tell(seen(kind)));
            s.choose(row, needs(kind)[0]);
            s.set(row, Choice::Off); // chosen items outlive Off, and count for nothing
            show(kind, !s.tell(seen(kind)));
        }

        Setup own; // its own row is enough
        own.set(row, Choice::All);
        show(kind, own.tell(seen(kind)).has_value());
    }
}

TEST(nothing_while_paused_or_unbound) {
    for (const EventKind kind : kinds()) {
        Setup s;
        s.all();
        s.p.setPaused(true);
        show(kind, !s.tell(seen(kind)));
        s.p.setPaused(false);
        show(kind, s.tell(seen(kind)).has_value());
        s.p.unbind();
        show(kind, !s.tell(seen(kind)));
        s.p.bindChannel("https://ch.army", "42");
        show(kind, s.tell(seen(kind)).has_value());
        const std::string before = s.coll;
        s.p.bindChannel("https://next.ch.army", "42"); // another server, where nothing is allowed
        show(kind, !tellable(seen(kind), s.p, s.inv, before));
        show(kind, !tellable(seen(kind), s.p, s.inv, s.p.collectionId("ZCollection")));
    }
    Setup s;
    s.all();
    s.p.bindChannel("https://ch.army", "43"); // and another channel
    s.coll = s.p.collectionId("ZCollection");
    for (const EventKind kind : kinds()) show(kind, !s.tell(seen(kind)));
}

TEST(nothing_of_another_collection) {
    Setup s;
    s.all();
    const std::string other = s.p.collectionId("ZOther");
    for (const Row row : {Row::SeeScenes, Row::SeeSources, Row::SeeAudio, Row::SeeText, Row::SeeFilters, Row::SeeMedia})
        CHECK(s.p.set(other, row, Choice::All));
    Inventory elsewhere = studio();
    elsewhere.collection = "ZOther";
    for (const EventKind kind : kinds()) {
        // An output belongs to no collection, and goes while one changes.
        show(kind, tellable(seen(kind), s.p, s.inv, other).has_value() == isOutput(kind));
        show(kind, tellable(seen(kind), s.p, s.inv, "").has_value() == isOutput(kind));
        show(kind, tellable(seen(kind), s.p, s.inv, "unheard-of").has_value() == isOutput(kind));
        show(kind, tellable(seen(kind), s.p, resolve(elsewhere), s.coll).has_value() == isOutput(kind));
        const auto there = tellable(seen(kind), s.p, resolve(elsewhere), other);
        show(kind, there && there->collection == (isOutput(kind) ? "" : other));
    }
}

TEST(nothing_not_in_the_inventory) {
    Setup s;
    s.all();
    for (const EventKind kind : kinds()) {
        for (const std::string &uuid : {std::string(), std::string("u-gone"), std::string(65, 'u')}) {
            Seen e = seen(kind);
            e.source = uuid;
            show(kind, s.tell(e).has_value() == isOutput(kind));
        }
    }
    for (const EventKind kind : {EventKind::SourceShown, EventKind::SourceHidden, EventKind::Moved}) {
        Seen e = seen(kind);
        e.holder = "u-back"; // not where it is
        show(kind, !s.tell(e));
        e.holder = "";
        show(kind, !s.tell(e));
        e = seen(kind);
        e.item = 2; // another's
        show(kind, !s.tell(e));
        e = seen(kind);
        e.holder = "u-grp";
        show(kind, text(s.tell(e), "scene") == "ZGroup");
    }
    for (const EventKind kind : {EventKind::FilterEnabled, EventKind::FilterDisabled}) {
        for (const char *filter : {"", "f-gone", "f-two", "f-live"}) {
            Seen e = seen(kind);
            e.filter = filter; // none, and another source's
            show(kind, !s.tell(e));
        }
    }
    // Two filters of one UUID, and one whose UUID cannot be an ID.
    const std::string longest(65, 'f');
    Inventory inv = studio();
    inv.items[3].filters = {{"f-1", "ZBlur"}, {"f-1", "ZGlow"}, {"", "ZNone"}, {longest, "ZLong"}, {"f-3", "ZOne"}};
    s.inv = resolve(inv);
    for (const EventKind kind : {EventKind::FilterEnabled, EventKind::FilterDisabled}) {
        Seen e = seen(kind);
        for (const std::string &filter : {std::string("f-1"), std::string(), longest}) {
            e.filter = filter;
            show(kind, !s.tell(e));
        }
        e.filter = "f-3";
        show(kind, text(s.tell(e), "filter") == "ZOne");
    }
}

TEST(what_says_the_same_is_nothing) {
    Setup s;
    s.all();
    const auto texts = [&](std::string now, std::string before) {
        Seen e = seen(EventKind::TextChanged);
        e.text = std::move(now);
        e.previous = std::move(before);
        return s.tell(e).has_value();
    };
    CHECK(!texts("a", "a") && !texts("", "") && !texts("a\tb", "ab"));
    CHECK(!texts(std::string(2000, 'a') + "b", std::string(2000, 'a') + "c"));
    CHECK(texts(std::string(1999, 'a') + "b", std::string(1999, 'a') + "c"));
    const auto volumes = [&](double now, double before) {
        Seen e = seen(EventKind::VolumeChanged);
        e.volume = now;
        e.previousVolume = before;
        return s.tell(e).has_value();
    };
    CHECK(!volumes(50, 50) && !volumes(50.2, 50.4) && !volumes(120, 100) && !volumes(-1, 0));
    CHECK(volumes(50.6, 50.4));
}

// However much is taken out of it, and wherever that ends.
TEST(long_text_is_cleaned_before_it_is_cut) {
    const std::string euro = "\xE2\x82\xAC";
    for (std::size_t n = 0; n < 4; ++n) {
        const std::string pad(n, 'p');
        CHECK(eventText(pad + repeat(euro, 300'000)) == pad + repeat(euro, 2000 - n));
        CHECK(eventText(pad + repeat("\xE2\x80\xAE", 30'000) + repeat(euro, 10)) == pad + repeat(euro, 10));
        CHECK(eventText(pad + repeat("\xE2\x80\xAE", 30'000) + repeat(euro, 9000)) == pad + repeat(euro, 2000 - n));
        CHECK(eventText(pad + repeat("\r\n", 100'000)) == pad + std::string(2000 - n, '\n'));
        CHECK(eventText(repeat("\x01", 20'000) + pad + euro) == pad + euro);
    }
    CHECK(eventText(std::string(16'384, '\x01') + std::string(3, 'a')) == "aaa");
}

TEST(nothing_of_the_wrong_kind) {
    Setup s;
    s.all();
    const auto told = [&](EventKind kind, const char *uuid) {
        Seen e = seen(kind);
        e.source = uuid;
        return s.tell(e).has_value();
    };
    CHECK(!told(EventKind::SceneChanged, "u-all") && !told(EventKind::SceneChanged, "u-grp"));
    CHECK(!told(EventKind::OrderChanged, "u-all"));
    for (const EventKind kind : {EventKind::SourceShown, EventKind::SourceHidden, EventKind::Moved}) CHECK(!told(kind, "u-live"));
    for (const EventKind kind : {EventKind::Muted, EventKind::Unmuted, EventKind::VolumeChanged, EventKind::TextChanged,
                                 EventKind::MediaStarted, EventKind::MediaEnded})
        for (const char *uuid : {"u-live", "u-grp", "u-two"}) CHECK(!told(kind, uuid));
    Seen e = seen(EventKind::FilterEnabled); // See filters is not about a scene nothing holds
    e.source = "u-live";
    e.filter = "f-live";
    CHECK(!s.tell(e));
}

// Each kind's own row on All, and no other: only its own values leave.
TEST(an_event_says_no_more_than_its_kind) {
    const std::set<std::string> everything{"ZLive", "ZBackstage", "ZGroup", "ZEvery", "ZSecond", "ZHidden", "ZBlur", "ZGlow",
                                           "ZText", "ZPrevious", "ZCollection", "f-1", "u-two", "u-hid", "ZTwoFilter"};
    const std::map<std::string, std::string> names{{"source", "ZEvery"}, {"scene", "ZLive"}, {"from_scene", "ZBackstage"},
                                                   {"filter", "ZBlur"},  {"text", "ZText"},  {"previous", "ZPrevious"}};
    for (const EventKind kind : kinds()) {
        const KindRow &row = eventsFile()[static_cast<std::size_t>(kind)];
        Setup s;
        s.set(rowFor(kind), Choice::All);
        const auto e = s.tell(seen(kind));
        std::set<std::string> keys, may;
        if (e)
            for (const json::Member &m : e->values) keys.insert(m.key);
        show(kind, keys == row.values);
        for (const std::string &v : row.values)
            if (const auto it = names.find(v); it != names.end() && !(v == "previous" && kind == EventKind::VolumeChanged)) may.insert(it->second);
        const std::string frame = s.frame(seen(kind));
        for (const std::string &word : everything) show(kind, (frame.find(word) != std::string::npos) == may.contains(word));
        if (isOutput(kind)) show(kind, frame == R"({"type":"event","event":{"kind":")" + row.key + R"(","cause":"cmd-7"}})");
        const bool held = kind == EventKind::SourceShown || kind == EventKind::SourceHidden || kind == EventKind::Moved;
        show(kind, e && e->sceneUuid == (held ? "u-live" : ""));
        show(kind, e && e->fromUuid == (kind == EventKind::SceneChanged ? "u-back" : ""));
    }
}

TEST(from_blank_when_not_allowed) {
    Setup s;
    s.only(Row::SeeScenes, {"u-live"});
    s.set(Row::SeeSources, Choice::All);
    const auto e = s.tell(seen(EventKind::SceneChanged));
    CHECK(e && e->uuid == "u-live" && e->fromUuid.empty());
    CHECK(text(e, "scene") == "ZLive" && !value(e, "from_scene"));
    CHECK(s.frame(seen(EventKind::SceneChanged)).find("ack") == std::string::npos);
    s.choose(Row::SeeScenes, "u-back");
    CHECK(text(s.tell(seen(EventKind::SceneChanged)), "from_scene") == "ZBackstage");
    s.set(Row::SeeScenes, Choice::All);
    for (const char *from : {"", "u-gone", "u-all", "u-grp"}) { // not a scene that is here
        Seen f = seen(EventKind::SceneChanged);
        f.from = from;
        const auto told = s.tell(f);
        CHECK(told && told->fromUuid.empty() && !value(told, "from_scene"));
    }
}

TEST(scene_to_not_allowed_is_nothing) {
    Setup s;
    s.all();
    s.only(Row::SeeScenes, {"u-back"});
    CHECK(!s.tell(seen(EventKind::SceneChanged)));
    s.set(Row::SeeScenes, Choice::Off);
    CHECK(!s.tell(seen(EventKind::SceneChanged)));
}

TEST(order_of_hidden_items_not_told) {
    Setup s;
    s.only(Row::SeeSources, {"u-all", "u-two"});
    const auto told = [&](std::vector<std::string> before, std::vector<std::string> after) {
        Seen e = seen(EventKind::OrderChanged);
        e.before = std::move(before);
        e.after = std::move(after);
        return s.tell(e).has_value();
    };
    CHECK(told({"u-all", "u-two"}, {"u-two", "u-all"}));
    CHECK(!told({"u-all", "u-two", "u-hid"}, {"u-hid", "u-all", "u-two"}));
    CHECK(!told({"u-all", "u-hid", "u-two"}, {"u-hid", "u-all", "u-two"}));
    CHECK(!told({"u-all", "u-two"}, {"u-all", "u-two"}));
    CHECK(!told({}, {}));
    CHECK(!told({"u-all", "u-gone"}, {"u-gone", "u-all"}));
    CHECK(!told({"u-all", "u-grp"}, {"u-grp", "u-all"}));
    s.only(Row::SeeSources, {"u-grp"});
    CHECK(told({"u-all", "u-grp"}, {"u-grp", "u-all"}));
    s.set(Row::SeeSources, Choice::All);
    CHECK(told({"u-all", "u-two", "u-hid"}, {"u-hid", "u-all", "u-two"}));
    Seen e = seen(EventKind::OrderChanged); // of sources the scene does not hold
    e.source = "u-back";
    CHECK(!s.tell(e));
    e.source = "u-grp";
    CHECK(!s.tell(e));
    s.set(Row::SeeSources, Choice::Off);
    s.set(Row::SeeScenes, Choice::All);
    CHECK(!told({"u-all", "u-two"}, {"u-two", "u-all"}));
}

TEST(only_a_change_of_order_is_told) {
    using V = std::vector<std::string>;
    CHECK(!orderTold({}, {}));
    CHECK(!orderTold(V{"a", "b"}, V{"a", "b"}));
    CHECK(orderTold(V{"a", "b"}, V{"b", "a"}));
    CHECK(orderTold(V{"a", "b", "c"}, V{"c", "a", "b"}));
    CHECK(!orderTold(V{"a", "b"}, V{"a", "c", "b"}) && !orderTold(V{"a", "c", "b"}, V{"a", "b"})); // came, went
    CHECK(!orderTold(V{"a"}, V{"b"}) && !orderTold({}, V{"a", "b"}) && !orderTold(V{"a", "b"}, {}));
    CHECK(orderTold(V{"a", "b"}, V{"b", "c", "a"}));
    CHECK(!orderTold(V{"a", "b", "a"}, V{"b", "a"}) && !orderTold(V{"a", "b"}, V{"b", "a", "a"})); // a copy went, or came
    CHECK(orderTold(V{"a", "b", "a"}, V{"a", "a", "b"}));
    CHECK(!orderTold(V{"a", "a"}, V{"a", "a"}));
}

TEST(gate_is_live_at_leaving) {
    for (const EventKind kind : kinds()) {
        Setup s;
        s.all();
        const Seen e = seen(kind); // seen while allowed
        show(kind, s.tell(e).has_value());
        s.set(rowFor(kind), Choice::Off);
        show(kind, !s.tell(e));
        s.set(rowFor(kind), Choice::All);
        s.p.setPaused(true);
        show(kind, !s.tell(e));
        s.p.setPaused(false);
        s.p.collectionRemoved("ZCollection");
        show(kind, s.tell(e).has_value() == isOutput(kind));
    }
    Setup s;
    s.all();
    Seen e = seen(EventKind::SceneChanged);
    s.only(Row::SeeScenes, {"u-live"}); // the from scene is taken away between
    CHECK(text(s.tell(e), "from_scene") == "(none)");
}

TEST(text_2001) {
    Setup s;
    s.set(Row::SeeText, Choice::All);
    const std::string emoji = "\xF0\x9F\x8E\xAE";
    Seen e = seen(EventKind::TextChanged);
    e.text = repeat(emoji, 2001);
    e.previous = std::string(2001, 'p');
    CHECK(text(s.tell(e), "text") == repeat(emoji, 2000));
    CHECK(text(s.tell(e), "previous") == std::string(2000, 'p'));
    CHECK(s.frame(e).size() > 8000 && s.frame(e) != "unbuilt");
    e.text = repeat("\xE2\x80\xAE" "a", 2001); // cut after it is cleaned
    CHECK(text(s.tell(e), "text") == std::string(2000, 'a'));
    e.text = ""; // empty is a value
    CHECK(text(s.tell(e), "text").empty());
    e.text = "a";
    e.previous = "";
    CHECK(text(s.tell(e), "previous").empty());
}

// As eventText in events.go, so the hub changes nothing.
TEST(text_is_cleaned) {
    Setup s;
    s.set(Row::SeeText, Choice::All);
    const std::pair<std::string, std::string> cases[] = {
        {"a\r\nb\rc\nd\te", "a\nb\nc\nde"},
        {"a\xFF\xE2\x80z", "az"},
        {"a\xE2\x80\xA8" "b\xE2\x80\xA9" "c", "a\nb\nc"},
        {"a\r\xE2\x80\xA8" "b", "a\nb"},
        {"\xE2\x80\x8E\xE2\x80\x8F\xD8\x9C\xE2\x80\xAA\xE2\x80\xAE\xE2\x81\xA6\xE2\x81\xA9x", "x"},
        {"\xE2\x80\x8D\xE2\x80\xA7\xE2\x80\xAF\xE2\x81\xA5\xE2\x81\xAA\xD8\x9B", "\xE2\x80\x8D\xE2\x80\xA7\xE2\x80\xAF\xE2\x81\xA5\xE2\x81\xAA\xD8\x9B"},
        {std::string("a\0b\x7F\xC2\x85" "c", 7), "abc"},
    };
    for (const auto &[in, want] : cases) {
        Seen e = seen(EventKind::TextChanged);
        e.text = in;
        e.previous = "another";
        CHECK(text(s.tell(e), "text") == want);
        std::swap(e.text, e.previous);
        CHECK(text(s.tell(e), "previous") == want);
    }
}

TEST(name_bidi) {
    Inventory inv = studio();
    const std::string bad = "\xE2\x80\xAE\xE2\x81\xA6\n" + std::string(250, 'n');
    for (Inventory::Item &item : inv.items) {
        item.name = bad;
        for (Inventory::Filter &f : item.filters) f.name = bad;
    }
    Setup s;
    s.all();
    s.inv = resolve(inv);
    for (const EventKind kind : kinds()) {
        const auto e = s.tell(seen(kind));
        for (const std::string &v : eventsFile()[static_cast<std::size_t>(kind)].values)
            if (v == "source" || v == "scene" || v == "from_scene" || v == "filter") show(kind, text(e, v) == std::string(200, 'n'));
    }
    for (Inventory::Item &item : inv.items) item.name = "a\xFF\xE2\x80z";
    s.inv = resolve(inv);
    const auto e = s.tell(seen(EventKind::Muted));
    CHECK(text(e, "source") == wire::cleanName("a\xFF\xE2\x80z") && json::validUtf8(text(e, "source")));
}

TEST(numbers_are_rounded_and_held) {
    Setup s;
    s.all();
    const std::pair<double, std::int64_t> percents[] = {{49.5, 50}, {49.4, 49}, {-3, 0}, {-0.2, 0}, {250, 100}, {100, 100}, {1e300, 100}};
    for (const auto &[in, want] : percents) {
        Seen e = seen(EventKind::VolumeChanged);
        e.volume = in;
        e.previousVolume = 20;
        CHECK(whole(s.tell(e), "volume") == want && whole(s.tell(e), "previous") == 20);
        std::swap(e.volume, e.previousVolume);
        CHECK(whole(s.tell(e), "volume") == 20 && whole(s.tell(e), "previous") == want);
    }
    const std::pair<double, std::int64_t> places[] = {{-0.5, -1}, {2.5, 3}, {1000001, 1000000}, {-1e300, -1000000}, {999999.6, 1000000}};
    for (const auto &[in, want] : places) {
        Seen e = seen(EventKind::Moved);
        e.x = in;
        e.y = in;
        CHECK(whole(s.tell(e), "x") == want && whole(s.tell(e), "y") == want);
    }
    using L = std::numeric_limits<double>;
    const std::optional<double> none[] = {std::nullopt, L::quiet_NaN(), L::infinity(), -L::infinity()};
    for (const auto &v : none) {
        for (auto member : {&Seen::volume, &Seen::previousVolume}) {
            Seen e = seen(EventKind::VolumeChanged);
            e.*member = v;
            CHECK(!s.tell(e));
        }
        for (auto member : {&Seen::x, &Seen::y}) {
            Seen e = seen(EventKind::Moved);
            e.*member = v;
            CHECK(!s.tell(e));
        }
        Seen e = seen(EventKind::Muted); // which has no numbers
        e.volume = v;
        CHECK(s.tell(e).has_value());
    }
}

// A cause past a limit is not left out, since the change would then be taken
// for the streamer's.
TEST(a_cause_goes_whole_or_nothing_does) {
    Setup s;
    s.all();
    for (const EventKind kind : kinds()) {
        Seen e = seen(kind);
        const auto told = s.tell(e);
        show(kind, told && told->cause == "cmd-7" && told->seq == 0);
        e.cause = "";
        show(kind, s.tell(e).has_value());
        e.cause = std::string(65, 'c');
        show(kind, !s.tell(e));
        e.cause = "\xFF";
        show(kind, !s.tell(e));
    }
}

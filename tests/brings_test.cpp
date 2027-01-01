// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/brings.h"
#include "tests/check.h"

#include <set>
#include <string>
#include <tuple>

using namespace charmy;
using namespace std::chrono_literals;
using Form = Inventory::Form;
using K = EventKind;
using Brought = std::multiset<std::tuple<K, std::string, std::string, std::int64_t>>; // source, holder, item

static const MonotonicTime t0{}, kScene = t0 + 9s;

static ResolvedInventory studio() {
    Inventory inv;
    inv.collection = "Main";
    inv.items = {
        {"u-live", "Live", "scene", Form::Scene, false, false, {}, {}},
        {"u-next", "Next", "scene", Form::Scene, false, false, {}, {}},
        {"u-nest", "Nested", "scene", Form::Scene, false, false, {{"u-next", 3}, {"u-nest2", 1}}, {}},
        {"u-nest2", "Nested", "scene", Form::Scene, false, false, {{"u-nest", 8}}, {}}, // OBS allows no loop, but it must end
        {"u-group", "Group", "group", Form::Group, false, false, {{"u-next", 4}}, {}},
        {"u-clip", "Clip", "ffmpeg_source", Form::Source, true, true, {{"u-group", 1}, {"u-live", 1}}, {}},
        {"u-deep", "Deep", "ffmpeg_source", Form::Source, true, true, {{"u-nest", 1}}, {}},
        {"u-text", "Text", "text_ft2_source", Form::Source, false, false, {{"u-group", 2}, {"u-live", 2}}, {}},
    };
    return resolve(std::move(inv));
}

static std::vector<Expected> bring(Operation op, const std::string &source, const std::string &holder = {}, std::int64_t item = 0) {
    Command c;
    c.op = op;
    c.source = source;
    c.holder = holder;
    if (item) c.item = item;
    c.text = "hi";
    const ResolvedInventory inv = studio();
    return bringsOf(c, &inv, "c-1", t0, kScene);
}

static Brought brought(const std::vector<Expected> &all) {
    Brought out;
    for (const Expected &e : all) {
        CHECK(e.id == "c-1");
        out.emplace(e.kind, e.source, e.holder, e.item);
    }
    return out;
}

TEST(a_scene_brings_itself_and_what_plays_in_it) {
    for (const Operation op : {Operation::SwitchScene, Operation::Transition}) {
        const auto all = bring(op, "u-next");
        CHECK(brought(all) == Brought{{K::SceneChanged, "u-next", "", 0}, {K::MediaStarted, "u-clip", "", 0}, {K::MediaStarted, "u-deep", "", 0}});
        for (const Expected &e : all) CHECK(e.until == (e.kind == K::SceneChanged ? kScene : t0 + kExpectSoon));
        CHECK(!all.empty() && all.back().kind == K::SceneChanged); // the last to leave
    }
    CHECK(bring(Operation::PreviewScene, "u-next").empty());
}

TEST(shown_may_play_and_hidden_may_end) {
    CHECK(brought(bring(Operation::Show, "u-group", "u-next", 4)) ==
          Brought{{K::MediaStarted, "u-clip", "", 0}, {K::SourceShown, "u-group", "u-next", 4}});
    CHECK(brought(bring(Operation::Show, "u-clip", "u-live", 1)) ==
          Brought{{K::MediaStarted, "u-clip", "", 0}, {K::SourceShown, "u-clip", "u-live", 1}});
    CHECK(brought(bring(Operation::Hide, "u-clip", "u-live", 1)) ==
          Brought{{K::MediaEnded, "u-clip", "", 0}, {K::SourceHidden, "u-clip", "u-live", 1}});
    CHECK(brought(bring(Operation::ToggleShow, "u-clip", "u-live", 1)) ==
          Brought{{K::MediaStarted, "u-clip", "", 0}, {K::MediaEnded, "u-clip", "", 0}, {K::SourceShown, "u-clip", "u-live", 1},
                  {K::SourceHidden, "u-clip", "u-live", 1}});
    CHECK(brought(bring(Operation::Show, "u-text", "u-live", 2)) == Brought{{K::SourceShown, "u-text", "u-live", 2}});
}

// What comes inside the call is expected too, for when its signal is lost.
TEST(what_comes_in_the_call_is_expected_too) {
    CHECK(brought(bring(Operation::Hide, "u-text", "u-live", 2)) == Brought{{K::SourceHidden, "u-text", "u-live", 2}});
    CHECK(brought(bring(Operation::ToggleShow, "u-text", "u-live", 2)) ==
          Brought{{K::SourceShown, "u-text", "u-live", 2}, {K::SourceHidden, "u-text", "u-live", 2}});
    CHECK(brought(bring(Operation::Mute, "u-clip")) == Brought{{K::Muted, "u-clip", "", 0}});
    CHECK(brought(bring(Operation::ToggleMute, "u-clip")) == Brought{{K::Muted, "u-clip", "", 0}, {K::Unmuted, "u-clip", "", 0}});
    CHECK(brought(bring(Operation::OrderTop, "u-text", "u-live", 2)) == Brought{{K::OrderChanged, "u-live", "", 0}});
    Command c;
    c.op = Operation::FilterOff;
    c.source = "u-clip";
    c.filter = "f-1";
    const auto all = bringsOf(c, nullptr, "c-1", t0, kScene);
    CHECK(all.size() == 1 && all[0].kind == K::FilterDisabled && all[0].value == "f-1" && all[0].until == t0 + kExpectSoon);
    CHECK(bring(Operation::Lock, "u-text", "u-live", 2).empty());
}

// Any child of the group, and the group wherever it is.
static const Brought kGroupMoves{{K::Moved, "", "u-group", 0}, {K::Moved, "u-group", "", 0}};

TEST(a_group_moves_all_in_it) {
    for (const Operation op : {Operation::Position, Operation::Scale, Operation::Rotate}) {
        CHECK(brought(bring(op, "u-clip", "u-group", 1)) == kGroupMoves);
        CHECK(bring(op, "u-clip", "u-live", 1).empty());
    }
    for (const Expected &e : bring(Operation::Position, "u-clip", "u-group", 1))
        CHECK(!e.value && e.until == t0 + kExpectSoon && e.from == t0 && e.stays);
}

TEST(a_text_brings_itself_and_moves_its_groups) {
    const auto all = bring(Operation::Text, "u-text");
    Brought with = kGroupMoves;
    with.emplace(K::TextChanged, "u-text", "", 0);
    CHECK(brought(all) == with);
    CHECK(!all.empty() && all.back().kind == K::TextChanged && all.back().value == "hi");
}

TEST(media_and_outputs) {
    for (const Operation op : {Operation::MediaPlay, Operation::MediaRestart})
        CHECK(brought(bring(op, "u-clip")) == Brought{{K::MediaStarted, "u-clip", "", 0}});
    CHECK(brought(bring(Operation::MediaStop, "u-clip")) == Brought{{K::MediaEnded, "u-clip", "", 0}});
    CHECK(bring(Operation::MediaPause, "u-clip").empty());
    const auto all = bring(Operation::StreamStart, "");
    CHECK(brought(all) == Brought{{K::StreamStarted, "", "", 0}, {K::RecordingStarted, "", "", 0}, {K::StreamStopped, "", "", 0},
                                  {K::RecordingStopped, "", "", 0}});
    for (const Expected &e : all)
        CHECK(e.until == t0 + kExpectOutput && e.from == t0 && !e.stays &&
              e.failed == (e.kind == K::StreamStopped || e.kind == K::RecordingStopped));
    CHECK(bring(Operation::Volume, "u-clip").empty());
}

TEST(with_no_inventory_the_rest_holds) {
    Command c;
    c.op = Operation::SwitchScene;
    c.source = "u-next";
    CHECK(brought(bringsOf(c, nullptr, "c-1", t0, kScene)) == Brought{{K::SceneChanged, "u-next", "", 0}});
    c.op = Operation::Position;
    c.holder = "u-group";
    c.item = 1;
    CHECK(bringsOf(c, nullptr, "c-1", t0, kScene).empty());
}

TEST(brings_are_bounded) {
    Inventory inv;
    inv.collection = "Main";
    inv.items = {{"s", "S", "scene", Form::Scene, false, false, {}, {}}, {"g", "G", "group", Form::Group, false, false, {{"s", 1}}, {}}};
    for (int i = 0; i < 300; ++i)
        inv.items.push_back({"m" + std::to_string(i), "M", "ffmpeg_source", Form::Source, true, true, {{"g", i + 1}}, {}});
    const ResolvedInventory all = resolve(std::move(inv));
    Command c;
    c.op = Operation::SwitchScene;
    c.source = "s";
    const auto scene = bringsOf(c, &all, "c-1", t0, kScene);
    CHECK(scene.size() == kMostMedia + 2);
    std::size_t many = 0;
    for (const Expected &e : scene) {
        if (!e.stays) continue;
        CHECK(e.kind == K::MediaStarted && e.among.size() == 300 - kMostMedia && e.among.back() == "m299");
        ++many;
    }
    CHECK(many == 1);
    c.op = Operation::Position;
    c.source = "m0";
    c.holder = "g";
    c.item = 1;
    CHECK(bringsOf(c, &all, "c-1", t0, kScene).size() == 2); // however many children
}

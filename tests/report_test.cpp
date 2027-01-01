// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/report.h"
#include "core/json.h"
#include "core/wire.h"
#include "tests/check.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace charmy;
using Names = std::set<std::string>;
using Form = Inventory::Form;

// No name or UUID here is part of another, or of any key on the wire, so a
// search of the raw bytes finds exactly what left.
static Inventory studio() {
    Inventory inv;
    inv.collection = "ZCollection";
    inv.transitions = {"ZCut", "ZFade"};
    inv.items = {
        {"u-live", "ZLive", "scene", Form::Scene, false, false, {}, {{"f-live", "ZLiveFilter"}}},
        {"u-back", "ZBackstage", "scene", Form::Scene, false, false, {}, {}},
        // A nested scene: placed, so the source rows fit it, but never audio or media.
        {"u-nest", "ZNested", "scene", Form::Scene, true, true, {{"u-back", 70}, {"u-grp", 71}}, {{"f-nest", "ZNestFilter"}}},
        {"u-cam", "ZCamera", "v4l2_input", Form::Source, false, false, {{"u-live", 1}, {"u-back", 2}}, {{"f-cam", "ZCamFilter"}}},
        {"u-mic", "ZMicrophone", "pulse_input_capture", Form::Source, true, false, {}, {{"f-mic", "ZMicFilter"}}},
        {"u-txt", "ZDeaths", "text_ft2_source", Form::Source, false, false, {{"u-live", 3}, {"u-live", 4}}, {{"f-txt", "ZTxtFilter"}}},
        {"u-gdi", "ZGdi", "text_gdiplus", Form::Source, false, false, {{"u-nest", 5}}, {}},
        {"u-vid", "ZIntro", "ffmpeg_source", Form::Source, true, true, {{"u-back", 6}}, {{"f-vid", "ZVidFilter"}}},
        {"u-web", "ZAlerts", "browser_source", Form::Source, true, false, {{"u-back", 7}}, {{"f-web", "ZWebFilter"}}},
        {"u-grp", "ZGroup", "group", Form::Group, false, false, {{"u-live", 8}}, {{"f-grp", "ZGrpFilter"}}},
        // A group member, held by the group as well as by a scene.
        {"u-mem", "ZMember", "image_source", Form::Source, false, false, {{"u-live", 9}, {"u-grp", 10}}, {{"f-mem", "ZMemFilter"}}},
    };
    return inv;
}

struct Setup {
    Permissions p;
    std::string coll;
};

static Setup linked(const std::string &name = "ZCollection") {
    Setup s;
    s.p.bindChannel("https://ch.army", "42");
    s.coll = s.p.collectionId(name);
    return s;
}

static const std::set<std::string> kScenes{"u-live", "u-back", "u-nest"};
static const std::set<std::string> kHolders{"u-live", "u-back", "u-nest", "u-grp"};

static bool sceneRow(Row r) { return r == Row::SeeScenes || r == Row::SwitchScenes; }

static const std::set<std::string> kSources{"u-nest", "u-cam", "u-mic", "u-txt", "u-gdi", "u-vid", "u-web", "u-grp", "u-mem"};
static const std::set<std::string> kAudio{"u-mic", "u-vid", "u-web"};
static const std::set<std::string> kText{"u-txt", "u-gdi"};
static const std::set<std::string> kMedia{"u-vid"};
static const std::set<std::string> kBrowser{"u-web"};
static const std::set<std::string> kNone;

// kFits is written out by hand from the spec's two tables, by item UUID.
static const std::vector<std::pair<Row, std::set<std::string>>> kFits{
    {Row::SeeScenes, kScenes},
    {Row::SeeSources, kSources},
    {Row::SeeAudio, kAudio},
    {Row::SeeText, kText},
    {Row::SeeFilters, kSources},
    {Row::SeeMedia, kMedia},
    {Row::SeeOutputs, kNone},
    {Row::SwitchScenes, kScenes},
    {Row::Show, kSources},
    {Row::Text, kText},
    {Row::Transform, kSources},
    {Row::Order, kSources},
    {Row::Lock, kSources},
    {Row::Audio, kAudio},
    {Row::Filters, kSources},
    {Row::Media, kMedia},
    {Row::Refresh, kBrowser},
    {Row::Studio, kNone},
    {Row::Record, kNone},
    {Row::Replay, kNone},
    {Row::VirtualCam, kNone},
    {Row::StreamStart, kNone},
    {Row::StreamStop, kNone},
};

static json::Value body(const std::string &bytes) {
    const auto r = json::parse(bytes, {.bytes = wire::kMaxFrame, .depth = 8});
    CHECK(r.error.empty());
    const json::Value *report = r.value.find("report");
    CHECK(report != nullptr);
    return report ? *report : json::Value(json::Object());
}

static std::string build(const Inventory &inv, const Setup &s) {
    const auto bytes = buildReport(resolve(inv), s.p, s.coll);
    CHECK(bytes.has_value());
    return bytes.value_or("{}");
}

static const json::Array &list(const json::Value &v, const char *key) {
    static const json::Array none;
    const json::Value *found = v.find(key);
    return found && found->array() ? *found->array() : none;
}

static std::string text(const json::Value &v, const char *key) {
    const json::Value *found = v.find(key);
    return found && found->string() ? *found->string() : "";
}

static Names strings(const json::Array &a) {
    Names out;
    for (const auto &v : a)
        if (v.string()) out.insert(*v.string());
    return out;
}

// exactly checks that the items given, covered by row alone, are all that the
// bytes hold of the studio: every name and UUID is searched for in the bytes.
static void exactly(const Inventory &inv, const std::string &bytes, Row row, Choice choice, const std::set<std::string> &items) {
    Names want{"ZCollection"}, every{"ZCollection"};
    std::map<std::string, std::string> holders;
    for (const auto &it : inv.items)
        if (kHolders.contains(it.uuid)) holders[it.uuid] = it.name;
    const bool filters = row == Row::SeeFilters || row == Row::Filters;
    for (const auto &t : inv.transitions) {
        every.insert(t);
        if (row == Row::SwitchScenes && !items.empty()) want.insert(t);
    }
    for (const auto &it : inv.items) {
        const std::string kind = "\"kind\":\"" + it.kind + '"';
        every.insert({it.uuid, it.name, kind});
        for (const auto &f : it.filters) every.insert({f.uuid, f.name});
        if (!items.contains(it.uuid)) continue;
        want.insert({it.uuid, it.name, kind});
        if (filters)
            for (const auto &f : it.filters) want.insert({f.uuid, f.name});
        if (!sceneRow(row))
            for (const auto &place : it.in)
                if (holders.contains(place.sceneUuid)) want.insert({place.sceneUuid, holders[place.sceneUuid]});
    }
    for (const auto &s : every) {
        const bool found = bytes.find(s) != std::string::npos;
        CHECK(found == want.contains(s));
        if (found != want.contains(s))
            std::fprintf(stderr, "  row %s: %s %s\n", std::string(key(row)).c_str(), s.c_str(), found ? "leaked" : "missing");
    }

    const json::Value report = body(bytes);
    Names reported;
    for (const auto &it : list(report, "items")) {
        reported.insert(text(it, "uuid"));
        CHECK(strings(list(it, "rows")) == Names{std::string(key(row))});
    }
    CHECK(reported == items && list(report, "items").size() == items.size());

    const auto &rows = list(report, "rows");
    CHECK(rows.size() == kRowCount);
    for (std::size_t i = 0; i < rows.size() && i < kRowCount; ++i) {
        const Row r = static_cast<Row>(i);
        CHECK(text(rows[i], "key") == key(r));
        const Choice c = r == row ? choice : Choice::Off;
        CHECK(text(rows[i], "choice") == (c == Choice::Off ? "off" : c == Choice::All ? "all" : "chosen"));
        CHECK(strings(list(rows[i], "items")) == (c == Choice::Chosen ? items : kNone));
    }
}

TEST(no_report_while_unbound_paused_or_not_this_collection) {
    Setup s = linked();
    CHECK(buildReport(resolve(studio()), s.p, s.coll).has_value());
    s.p.setPaused(true);
    CHECK(!buildReport(resolve(studio()), s.p, s.coll));
    s.p.setPaused(false);
    CHECK(!buildReport(resolve(studio()), s.p, ""));
    CHECK(!buildReport(resolve(studio()), s.p, "unknown"));
    const std::string other = s.p.collectionId("Other");
    CHECK(s.p.set(other, Row::SeeScenes, Choice::All));
    CHECK(!buildReport(resolve(studio()), s.p, other)); // this inventory is not Other's
    s.p.unbind();
    CHECK(!buildReport(resolve(studio()), s.p, s.coll));
}

TEST(all_off_reports_nothing) {
    const Inventory inv = studio();
    Setup s = linked();
    exactly(inv, build(inv, s), Row::SeeScenes, Choice::Off, {});
    // Chosen items outlive a choice of Off, and still report nothing.
    for (const auto &[row, fit] : kFits)
        if (itemised(row))
            for (const auto &it : inv.items) CHECK(s.p.choose(s.coll, row, it.uuid, true));
    exactly(inv, build(inv, s), Row::SeeScenes, Choice::Off, {});
}

TEST(one_collections_grants_never_report_anothers_items) {
    const Inventory inv = studio();
    Setup s = linked();
    const std::string other = s.p.collectionId("Other");
    for (const auto &[row, fit] : kFits)
        if (itemised(row)) CHECK(s.p.set(other, row, Choice::All));
    exactly(inv, build(inv, s), Row::SeeScenes, Choice::Off, {});
}

TEST(each_row_alone_set_to_all) {
    CHECK(kFits.size() == kRowCount);
    const Inventory inv = studio();
    for (const auto &[row, fit] : kFits) {
        Setup s = linked();
        CHECK(s.p.set(s.coll, row, Choice::All));
        exactly(inv, build(inv, s), row, Choice::All, fit);
        const ResolvedInventory resolved = resolve(inv);
        CHECK(resolved.items().size() == inv.items.size());
        for (const auto &it : resolved.items()) CHECK(fits(row, it) == fit.contains(it->uuid));
    }
}

TEST(each_row_alone_set_to_chosen) {
    const Inventory inv = studio();
    for (const auto &[row, fit] : kFits) {
        if (!itemised(row)) continue;
        Setup none = linked();
        CHECK(none.p.set(none.coll, row, Choice::Chosen));
        CHECK(none.p.choose(none.coll, row, "u-of-another-collection", true));
        const std::string bytes = build(inv, none);
        exactly(inv, bytes, row, Choice::Chosen, {});
        CHECK(bytes.find("u-of-another-collection") == std::string::npos);
        // One item at a time, the ones the row does not fit too.
        for (const auto &it : inv.items) {
            Setup s = linked();
            CHECK(s.p.set(s.coll, row, Choice::Chosen));
            CHECK(s.p.choose(s.coll, row, it.uuid, true));
            exactly(inv, build(inv, s), row, Choice::Chosen, fit.contains(it.uuid) ? std::set<std::string>{it.uuid} : kNone);
        }
        Setup every = linked();
        CHECK(every.p.set(every.coll, row, Choice::Chosen));
        for (const auto &it : inv.items) CHECK(every.p.choose(every.coll, row, it.uuid, true));
        exactly(inv, build(inv, every), row, Choice::Chosen, fit);
    }
}

TEST(a_report_in_full) {
    const Inventory inv = studio();
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::SeeText, Choice::Chosen));
    CHECK(s.p.choose(s.coll, Row::SeeText, "u-txt", true));
    CHECK(s.p.set(s.coll, Row::Filters, Choice::Chosen));
    CHECK(s.p.choose(s.coll, Row::Filters, "u-mem", true));
    CHECK(s.p.set(s.coll, Row::Text, Choice::All));
    CHECK(s.p.set(s.coll, Row::Record, Choice::All));
    std::string want = R"({"type":"report","report":{"collection":{"id":")" + s.coll + R"(","name":"ZCollection"},"rows":[)";
    for (std::size_t i = 0; i < kRowCount; ++i) {
        const Row r = static_cast<Row>(i);
        want += std::string(i ? "," : "") + R"({"key":")" + std::string(key(r)) + R"(","choice":")";
        if (r == Row::SeeText) want += R"(chosen","items":["u-txt"]})";
        else if (r == Row::Filters) want += R"(chosen","items":["u-mem"]})";
        else if (r == Row::Text || r == Row::Record) want += R"(all"})";
        else want += R"(off"})";
    }
    want += R"(],"items":[{"uuid":"u-txt","name":"ZDeaths","kind":"text_ft2_source","rows":["see_text","text"],)"
            R"("in":[{"scene_uuid":"u-live","scene":"ZLive","item_id":3},{"scene_uuid":"u-live","scene":"ZLive","item_id":4}]},)"
            R"({"uuid":"u-gdi","name":"ZGdi","kind":"text_gdiplus","rows":["text"],)"
            R"("in":[{"scene_uuid":"u-nest","scene":"ZNested","item_id":5}]},)"
            R"({"uuid":"u-mem","name":"ZMember","kind":"image_source","rows":["filters"],)"
            R"("in":[{"scene_uuid":"u-grp","scene":"ZGroup","item_id":10},{"scene_uuid":"u-live","scene":"ZLive","item_id":9}],"filters":[{"uuid":"f-mem","name":"ZMemFilter"}]}]}})";
    CHECK(build(inv, s) == want);
}

TEST(equal_inventories_give_equal_bytes) {
    Inventory inv = studio();
    // Two sources may not share a name in OBS, but a cut can make two equal.
    inv.items.push_back({"u-mem2", "ZMember", "image_source", Form::Source, false, false, {}, {}});
    Setup s = linked();
    for (const auto &[row, fit] : kFits) CHECK(s.p.set(s.coll, row, Choice::All));
    const std::string first = build(inv, s);
    CHECK(build(inv, s) == first);
    std::mt19937 random(1);
    for (int i = 0; i < 50; ++i) {
        std::shuffle(inv.items.begin(), inv.items.end(), random);
        for (auto &it : inv.items) std::shuffle(it.in.begin(), it.in.end(), random);
        CHECK(build(inv, s) == first);
    }
}

static Inventory many(std::size_t n, const std::string &nameTail) {
    Inventory inv;
    inv.collection = "ZCollection";
    for (std::size_t i = 0; i < n; ++i) {
        std::string id = std::to_string(i);
        id.insert(0, 5 - id.size(), '0');
        inv.items.push_back({id + std::string(31, 'e'), id + nameTail, "image_source", Form::Source, true, true, {}, {}});
    }
    return inv;
}

static std::int64_t dropped(const json::Value &report) {
    const json::Value *d = report.find("dropped");
    return d ? d->integer().value_or(-1) : 0;
}

TEST(five_hundred_items_and_the_rest_counted) {
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Lock, Choice::All));
    const auto all = body(build(many(500, ""), s));
    CHECK(list(all, "items").size() == 500 && !all.find("dropped"));
    const auto cut = body(build(many(501, ""), s));
    CHECK(list(cut, "items").size() == 500 && dropped(cut) == 1);
    CHECK(text(list(cut, "items").back(), "name") == "00499");
}

TEST(an_oversized_report_is_cut_from_the_end) {
    std::string tail;
    for (int i = 0; i < 300; ++i) tail += "\xF0\x9F\x8E\xAE";
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Lock, Choice::All));
    const std::string bytes = build(many(450, tail), s);
    CHECK(bytes.size() <= wire::kMaxFrame && bytes.size() > wire::kMaxFrame - 2048);
    const auto report = body(bytes);
    const auto n = static_cast<std::int64_t>(list(report, "items").size());
    CHECK(n > 200 && n < 450 && dropped(report) == 450 - n);
    const std::string name = text(list(report, "items").front(), "name");
    CHECK(json::validUtf8(name) && name == "00000" + tail.substr(0, std::size_t{195} * 4)); // cut whole
}

TEST(chosen_lists_count_toward_the_size) {
    const Inventory inv = many(500, "");
    Setup s = linked();
    for (const auto &[row, fit] : kFits) {
        if (!itemised(row)) continue;
        CHECK(s.p.set(s.coll, row, Choice::Chosen));
        for (const auto &it : inv.items) CHECK(s.p.choose(s.coll, row, it.uuid, true));
    }
    const std::string bytes = build(inv, s);
    CHECK(bytes.size() <= wire::kMaxFrame);
    const auto report = body(bytes);
    const std::size_t n = list(report, "items").size();
    CHECK(n > 100 && n < 500 && dropped(report) == static_cast<std::int64_t>(500 - n));
    Names reported;
    for (const auto &it : list(report, "items")) reported.insert(text(it, "uuid"));
    for (const auto &row : list(report, "rows"))
        if (text(row, "key") == "lock") CHECK(strings(list(row, "items")) == reported);
}

TEST(the_worst_case_still_fits) {
    std::string wide;
    for (int i = 0; i < 300; ++i) wide += "\xF0\x9F\x8E\xAE";
    Inventory inv = many(3, wide);
    for (int i = 0; i < 300; ++i) {
        inv.transitions.push_back(wide + std::to_string(i));
        const std::string id = "s" + std::to_string(i);
        inv.items.push_back({id, wide, "scene", Form::Scene, false, false, {}, {}});
        for (std::size_t k = 0; k < 3; ++k) inv.items[k].in.push_back({id, i});
    }
    Setup s = linked();
    for (const auto &[row, fit] : kFits) CHECK(s.p.set(s.coll, row, Choice::All));
    const std::string bytes = build(inv, s);
    CHECK(bytes.size() <= wire::kMaxFrame);
    const auto report = body(bytes);
    CHECK(list(report, "transitions").size() == 200);
    CHECK(static_cast<std::int64_t>(list(report, "items").size()) + dropped(report) == 303);
}

TEST(lists_are_held_to_the_wires_limits) {
    Inventory inv = many(1, "");
    auto &it = inv.items[0];
    for (int i = 0; i < 300; ++i) {
        it.in.push_back({"u-scene", i});
        it.filters.push_back({"f" + std::to_string(i), "filter"});
    }
    it.filters.insert(it.filters.begin(), {std::string(65, 'f'), "ZLongFilter"});
    it.filters.insert(it.filters.begin(), {"", "ZNoFilter"});
    inv.items.push_back({"u-scene", "ZLive", "scene", Form::Scene, false, false, {}, {}});
    inv.items.push_back({"", "ZNoId", "image_source", Form::Source, false, false, {}, {}});
    inv.items.push_back({std::string(65, 'u'), "ZLongId", "image_source", Form::Source, false, false, {}, {}});
    inv.items.push_back({"\xFF", "ZBadId", "image_source", Form::Source, false, false, {}, {}});
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Filters, Choice::All));
    const std::string bytes = build(inv, s);
    for (const char *name : {"ZLongFilter", "ZNoFilter", "ZNoId", "ZLongId", "ZBadId"})
        CHECK(bytes.find(name) == std::string::npos);
    const json::Value report = body(bytes);
    const auto &items = list(report, "items");
    CHECK(items.size() == 1);
    CHECK(items.size() == 1 && list(items[0], "in").size() == 200 && list(items[0], "filters").size() == 50);
}

TEST(names_are_cleaned_everywhere) {
    const std::string bad = "Z\xFF\n\xE2\x80\xAE", good = "Z\xEF\xBF\xBD";
    Inventory inv;
    inv.collection = "Z\n\xE2\x80\xAE";
    inv.transitions = {bad};
    inv.items = {{"u-s", bad, bad, Form::Scene, false, false, {}, {}},
                 {"u-i", bad, bad, Form::Source, false, false, {{"u-s", 1}}, {{"f", bad}}}};
    Setup s = linked(inv.collection);
    for (const auto &[row, fit] : kFits) CHECK(s.p.set(s.coll, row, Choice::All));
    const std::string bytes = build(inv, s);
    CHECK(json::validUtf8(bytes) && bytes.find("\\u") == std::string::npos && bytes.find("\xE2\x80\xAE") == std::string::npos);
    std::size_t n = 0;
    for (std::size_t at = 0; (at = bytes.find(good, at)) != std::string::npos; ++at) ++n;
    CHECK(n == 7); // a transition, two items' names and kinds, a place, and a filter
}

// Random bytes in names and random grants: always a frame the hub can read,
// and nothing in it that no row allows.
TEST(random_studios_stay_valid_and_never_leak) {
    std::mt19937 random(2611);
    const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
    for (int round = 0; round < 300; ++round) {
        Inventory inv = studio();
        for (auto &it : inv.items) {
            it.name += ' ';
            for (std::size_t k = pick(300); k > 0; --k) it.name += static_cast<char>(static_cast<unsigned char>(pick(256)));
        }
        Setup s = linked();
        for (const auto &[row, fit] : kFits) {
            const auto c = static_cast<Choice>(pick(3));
            if (c == Choice::Chosen && !itemised(row)) continue;
            CHECK(s.p.set(s.coll, row, c));
            if (!itemised(row)) continue;
            for (const auto &it : inv.items)
                if (pick(4) == 0) CHECK(s.p.choose(s.coll, row, it.uuid, true));
        }
        const std::string bytes = build(inv, s);
        CHECK(bytes.size() <= wire::kMaxFrame && json::validUtf8(bytes));
        const json::Value report = body(bytes);
        Names shown, holders, reported;
        for (const auto &it : inv.items) {
            Names rows;
            for (const auto &[row, fit] : kFits)
                if (itemised(row) && fit.contains(it.uuid) && s.p.allowed(s.coll, row, it.uuid)) rows.insert(std::string(key(row)));
            if (rows.empty()) continue;
            shown.insert(it.uuid);
            if (rows.size() > rows.count("see_scenes") + rows.count("switch_scenes"))
                for (const auto &place : it.in)
                    if (kHolders.contains(place.sceneUuid)) holders.insert(place.sceneUuid);
            for (const auto &got : list(report, "items"))
                if (text(got, "uuid") == it.uuid) CHECK(strings(list(got, "rows")) == rows);
        }
        for (const auto &it : list(report, "items")) reported.insert(text(it, "uuid"));
        CHECK(reported == shown);
        const auto &got = list(report, "items");
        const bool switches = std::any_of(got.begin(), got.end(), [](const json::Value &it) { return strings(list(it, "rows")).contains("switch_scenes"); });
        CHECK(list(report, "transitions").empty() == !switches);
        for (const auto &it : studio().items)
            CHECK((bytes.find('"' + it.name + ' ') != std::string::npos) == (shown.contains(it.uuid) || holders.contains(it.uuid)));
    }
}

TEST(a_transitions_name_is_reported_once) {
    Inventory inv = studio();
    inv.transitions = {"ZCut", "ZCut", "ZFade", "ZCut"};
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::SwitchScenes, Choice::All));
    const auto report = body(build(inv, s));
    CHECK(list(report, "transitions").size() == 2 && strings(list(report, "transitions")) == Names{"ZCut", "ZFade"});
}

TEST(transitions_come_only_with_a_scene_to_switch_to) {
    const auto sent = [](const Inventory &inv, Choice choice) {
        Setup s = linked();
        CHECK(s.p.set(s.coll, Row::SwitchScenes, choice));
        CHECK(s.p.choose(s.coll, Row::SwitchScenes, "u-cam", true)); // not a scene
        CHECK(s.p.choose(s.coll, Row::SwitchScenes, "u-gone", true));
        CHECK(s.p.set(s.coll, Row::SeeScenes, Choice::All)); // reported, not switched to
        const std::string bytes = build(inv, s);
        return bytes.find("ZCut") != std::string::npos || bytes.find("transitions") != std::string::npos;
    };
    CHECK(!sent(studio(), Choice::Off));
    CHECK(!sent(studio(), Choice::Chosen));
    CHECK(sent(studio(), Choice::All));
    Inventory bare = studio();
    std::erase_if(bare.items, [](const Inventory::Item &it) { return it.form == Form::Scene; });
    CHECK(!sent(bare, Choice::All));
}

TEST(a_member_names_its_group_but_does_not_report_it) {
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Show, Choice::Chosen));
    CHECK(s.p.choose(s.coll, Row::Show, "u-mem", true));
    const json::Value report = body(build(studio(), s));
    const auto &items = list(report, "items");
    CHECK(items.size() == 1 && text(items[0], "uuid") == "u-mem" && list(items[0], "in").size() == 2);
}

TEST(a_place_in_neither_a_scene_nor_a_group_is_left_out) {
    Inventory inv = studio();
    inv.items.push_back({"u-odd", "ZOdd", "image_source", Form::Source, false, false, {{"u-cam", 1}, {"u-none", 2}}, {}});
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Show, Choice::Chosen));
    CHECK(s.p.choose(s.coll, Row::Show, "u-odd", true));
    const std::string bytes = build(inv, s);
    CHECK(bytes.find("ZOdd") != std::string::npos);
    for (const char *leak : {"u-cam", "ZCamera", "u-none", "\"in\""}) CHECK(bytes.find(leak) == std::string::npos);
}

// Only resolve makes what the report and commands read.
static_assert(!std::is_constructible_v<InventoryItem, Inventory::Item>);
static_assert(!std::is_constructible_v<ResolvedInventory, Inventory>);
static_assert(!std::is_default_constructible_v<InventoryItem> && !std::is_aggregate_v<InventoryItem>);
static_assert(!std::is_invocable_v<decltype(fits), Row, Inventory::Item>);
static_assert(!std::is_invocable_v<decltype(buildReport), Inventory, const Permissions &, const std::string &>);

static const Row kSourceRows[] = {Row::SeeSources, Row::SeeFilters, Row::Show, Row::Transform, Row::Order, Row::Lock, Row::Filters};

TEST(a_scene_fits_the_source_rows_only_when_held_elsewhere) {
    const auto scene = [](std::vector<Inventory::Place> in) {
        Inventory inv;
        inv.items = {{"u-s", "ZScene", "scene", Form::Scene, true, true, std::move(in), {}},
                     {"u-other", "ZOther", "scene", Form::Scene, false, false, {}, {}}};
        return resolve(inv);
    };
    const ResolvedInventory alone = scene({}), itself = scene({{"u-s", 1}}), held = scene({{"u-other", 1}, {"", 2}});
    CHECK(held.find("u-s") && held.find("u-s")->operator->()->in.size() == 1);
    CHECK(!held.find("") && !held.find("u-none"));
    for (const Row r : kSourceRows) {
        CHECK(!fits(r, *alone.find("u-s")) && !fits(r, *itself.find("u-s")));
        CHECK(fits(r, *held.find("u-s")));
    }
    for (const Row r : {Row::SeeAudio, Row::SeeText, Row::SeeMedia, Row::Text, Row::Audio, Row::Media, Row::Refresh})
        CHECK(!fits(r, *held.find("u-s")));
    for (const auto *inv : {&alone, &itself, &held}) CHECK(fits(Row::SeeScenes, *inv->find("u-s")));
}

TEST(a_scene_with_no_real_holder_is_in_no_source_row) {
    const std::string longId(65, 'h');
    for (const std::string &holder : {std::string(), std::string("u-cam"), std::string("u-none"), std::string("u-loose"), longId}) {
        Inventory inv = studio();
        inv.items.push_back({"u-loose", "ZLoose", "scene", Form::Scene, false, false, {{holder, 1}}, {{"f-loose", "ZLooseFilter"}}});
        inv.items.push_back({longId, "ZLongHolder", "scene", Form::Scene, false, false, {}, {}});
        for (const Row r : kSourceRows) {
            for (const Choice c : {Choice::All, Choice::Chosen}) {
                Setup s = linked();
                CHECK(s.p.set(s.coll, r, c));
                CHECK(s.p.choose(s.coll, r, "u-loose", true));
                const std::string bytes = build(inv, s);
                for (const char *leak : {"u-loose", "ZLoose", "f-loose", "ZLongHolder"}) CHECK(bytes.find(leak) == std::string::npos);
            }
        }
    }
}

TEST(one_huge_item_never_hides_the_rest) {
    std::string wide;
    for (int i = 0; i < 300; ++i) wide += "\xF0\x9F\x8E\xAE";
    Inventory inv = many(10, "");
    for (int i = 0; i < 200; ++i) {
        inv.transitions.push_back(wide + std::to_string(i));
        const std::string id = "s" + std::to_string(i);
        inv.items.push_back({id, wide, "scene", Form::Scene, false, false, {}, {}});
        inv.items[0].in.push_back({id, i});
        inv.items[4].in.push_back({id, i});
    }
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Lock, Choice::All));
    CHECK(s.p.set(s.coll, Row::SwitchScenes, Choice::Chosen));
    CHECK(s.p.choose(s.coll, Row::SwitchScenes, "s0", true));
    const std::string bytes = build(inv, s);
    CHECK(bytes.size() <= wire::kMaxFrame);
    const json::Value report = body(bytes);
    const auto &items = list(report, "items");
    CHECK(items.size() == 9 && dropped(report) == 2 && list(report, "transitions").size() == 200);
    for (const auto &it : items) CHECK(text(it, "name") != "00000" && text(it, "name") != "00004");
}

TEST(skipped_items_do_not_count_toward_the_five_hundred) {
    std::string wide;
    for (int i = 0; i < 200; ++i) wide += "\xF0\x9F\x8E\xAE";
    Inventory inv = many(502, "");
    for (int i = 0; i < 200; ++i) {
        const std::string id = "s" + std::to_string(i) + std::string(60, 'x');
        inv.items.push_back({id, wide, "scene", Form::Scene, false, false, {}, {}});
        inv.items[0].in.push_back({id, i});
    }
    for (int i = 0; i < 50; ++i) inv.items[0].filters.push_back({"f" + std::to_string(i) + wide.substr(0, 60 * 4), wide});
    for (int i = 0; i < 100; ++i) inv.transitions.push_back(wide + std::to_string(i));
    Setup s = linked();
    CHECK(s.p.set(s.coll, Row::Filters, Choice::All));
    CHECK(s.p.set(s.coll, Row::SwitchScenes, Choice::Chosen));
    CHECK(s.p.choose(s.coll, Row::SwitchScenes, "s0" + std::string(60, 'x'), true));
    const json::Value report = body(build(inv, s));
    const auto &items = list(report, "items");
    CHECK(items.size() == 500 && dropped(report) == 3);
    CHECK(list(report, "transitions").empty()); // the one scene to switch to was cut
    CHECK(items.size() == 500 && text(items.front(), "name") == "00001" && text(items.back(), "name") == "00500");
}

TEST(a_uuid_given_twice_names_nothing) {
    Inventory inv = studio();
    inv.items.push_back({"u-cam", "ZTwin", "scene", Form::Scene, false, false, {}, {}});
    inv.items.push_back({"u-in", "ZIn", "image_source", Form::Source, false, false, {{"u-cam", 1}}, {}});
    Setup s = linked();
    for (const auto &[row, fit] : kFits) CHECK(s.p.set(s.coll, row, Choice::All));
    const std::string bytes = build(inv, s);
    for (const char *leak : {"u-cam", "ZTwin", "ZCamera"}) CHECK(bytes.find(leak) == std::string::npos);
    CHECK(bytes.find("ZIn\"") != std::string::npos);
    CHECK(!resolve(inv).find("u-cam"));
}

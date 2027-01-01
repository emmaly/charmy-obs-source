// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/permissions.h"
#include "core/json.h"
#include "tests/check.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace charmy;

static const std::string kServer = "https://ch.army";

static std::vector<Row> rows() {
    std::vector<Row> all;
    for (std::size_t i = 0; i < kRowCount; ++i) all.push_back(static_cast<Row>(i));
    return all;
}

static Permissions linked() {
    Permissions p;
    p.bindChannel(kServer, "42");
    return p;
}

static Permissions everything() {
    Permissions p = linked();
    const std::string a = p.collectionId("A");
    for (Row r : rows()) CHECK(p.set(a, r, Choice::All));
    return p;
}

// nothing reports that p allows nothing, in any collection it knows.
static bool nothing(const Permissions &p) {
    std::vector<std::string> ids{"", "unknown"};
    for (const auto &c : p.collections()) ids.push_back(c.id);
    for (Row r : rows())
        for (const auto &id : ids)
            for (const char *uuid : {"", "u1", "u2"})
                if (p.allowed(id, r, uuid)) return false;
    return true;
}

// allOff reports that every choice is Off, bound or not.
static bool allOff(const Permissions &p) {
    std::vector<std::string> ids{""};
    for (const auto &c : p.collections()) ids.push_back(c.id);
    for (Row r : rows())
        for (const auto &id : ids)
            if (p.choice(id, r) != Choice::Off || !p.chosen(id, r).empty()) return false;
    return true;
}

// loaded reads a file and binds it as it was bound.
static LoadResult loaded(const std::string &bytes) {
    LoadResult r = Permissions::load(bytes);
    CHECK(r.error.empty());
    CHECK(!r.permissions.bound());
    CHECK(nothing(r.permissions));
    CHECK(!r.permissions.bindChannel(kServer, "42"));
    return r;
}

static std::string replaced(std::string s, const std::string &from, const std::string &to) {
    const auto at = s.find(from);
    CHECK(at != std::string::npos);
    if (at == std::string::npos) return s;
    return s.replace(at, from.size(), to);
}

// refused reports that a body, with a good checksum, loads as all Off and
// paused, with an error.
static bool refused(const std::string &body) {
    auto r = Permissions::load(sealPermissions(body));
    return !r.error.empty() && r.permissions.paused() && allOff(r.permissions) && r.permissions.collections().empty() &&
           r.permissions.channel().empty() && r.permissions.server().empty();
}

static std::string bodyOf(const Permissions &p) {
    const std::string s = p.save();
    return s.substr(0, s.find('\n'));
}

TEST(row_keys_match_the_wire) {
    const std::vector<std::string_view> want{
        "see_scenes", "see_sources", "see_audio", "see_text", "see_filters", "see_media", "see_outputs",
        "switch_scenes", "show", "text", "transform", "order", "lock", "audio", "filters", "media", "refresh",
        "studio", "record", "replay", "virtualcam", "stream_start", "stream_stop"};
    CHECK(want.size() == kRowCount);
    for (std::size_t i = 0; i < kRowCount && i < want.size(); ++i) {
        CHECK(key(static_cast<Row>(i)) == want[i]);
        CHECK(fromKey(want[i]) == static_cast<Row>(i));
    }
    CHECK(!fromKey(""));
    CHECK(!fromKey("Show"));
    CHECK(key(Row::Count).empty());
    const std::set<std::string_view> onOff{"see_outputs", "studio", "record", "replay", "virtualcam",
                                          "stream_start", "stream_stop"};
    for (Row r : rows()) CHECK(itemised(r) == !onOff.contains(key(r)));
    CHECK(!itemised(Row::Count));
}

TEST(every_operation_has_a_change_row) {
    std::set<Row> covered;
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const auto r = rowFor(static_cast<Operation>(i));
        CHECK(r && isChange(*r));
        if (r) covered.insert(*r);
    }
    for (Row r : rows()) CHECK(covered.contains(r) == isChange(r));
    CHECK(rowFor(Operation::Opacity) == Row::Transform);
    CHECK(rowFor(Operation::StreamStart) == Row::StreamStart);
    CHECK(rowFor(Operation::StreamStop) == Row::StreamStop);
    CHECK(!rowFor(Operation::Count));
    CHECK(!rowFor(static_cast<Operation>(9999)));
}

TEST(everything_starts_off) {
    Permissions p = linked();
    const std::string a = p.collectionId("A");
    CHECK(!a.empty());
    for (Row r : rows()) {
        CHECK(p.choice(a, r) == Choice::Off);
        CHECK(p.chosen(a, r).empty());
    }
    CHECK(nothing(p));
    CHECK(nothing(Permissions{}));
    CHECK(!p.paused());
}

TEST(every_operation_against_every_choice) {
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const Row r = *rowFor(static_cast<Operation>(i));
        Permissions p = linked();
        const std::string a = p.collectionId("A");
        CHECK(!p.allowed(a, r, "u1"));
        if (itemised(r)) {
            CHECK(p.choose(a, r, "u1", true));
            CHECK(!p.allowed(a, r, "u1")); // still Off
            CHECK(p.set(a, r, Choice::Chosen));
            CHECK(p.allowed(a, r, "u1"));
            CHECK(!p.allowed(a, r, "u2"));
        }
        CHECK(p.set(a, r, Choice::All));
        CHECK(p.allowed(a, r, "u2"));
        for (Row other : rows()) // no row grants another
            if (other != r) CHECK(!p.allowed(a, other, "u1"));
        CHECK(p.set(a, r, Choice::Off));
        CHECK(nothing(p));
    }
}

TEST(chosen_excludes_new_source) {
    Permissions p = linked();
    const std::string a = p.collectionId("A");
    for (Row r : rows()) {
        if (!itemised(r)) continue;
        CHECK(p.set(a, r, Choice::Chosen));
        CHECK(!p.allowed(a, r, "u1"));
        CHECK(p.choose(a, r, "u1", true));
        CHECK(p.allowed(a, r, "u1"));
        CHECK(!p.allowed(a, r, "new"));
        CHECK(p.choose(a, r, "u1", false));
        CHECK(!p.allowed(a, r, "u1"));
    }
}

TEST(all_is_this_collection_only) {
    Permissions p = linked();
    const std::string a = p.collectionId("A"), b = p.collectionId("B");
    for (Row r : rows()) {
        if (!itemised(r)) continue;
        CHECK(p.set(a, r, Choice::All));
        CHECK(p.allowed(a, r, "later"));
        CHECK(!p.allowed(b, r, "later"));
    }
}

TEST(on_off_rows_ignore_the_collection) {
    Permissions p = linked();
    CHECK(p.set("", Row::Record, Choice::All));
    CHECK(p.allowed("", Row::Record, ""));
    CHECK(p.allowed(p.collectionId("A"), Row::Record, "u1"));
    CHECK(p.choice("unknown", Row::Record) == Choice::All);
    CHECK(p.set("unknown", Row::Record, Choice::Off));
    CHECK(nothing(p));
}

TEST(chosen_refused_on_on_off_rows) {
    Permissions p = linked();
    const std::string a = p.collectionId("A");
    for (Row r : rows()) {
        if (itemised(r)) continue;
        CHECK(p.set(a, r, Choice::All));
        CHECK(!p.set(a, r, Choice::Chosen));
        CHECK(p.choice(a, r) == Choice::All);
        CHECK(!p.choose(a, r, "u1", true));
        CHECK(p.chosen(a, r).empty());
        CHECK(p.set(a, r, Choice::Off));
        CHECK(!p.set(a, r, Choice::Chosen));
        CHECK(p.choice(a, r) == Choice::Off);
    }
}

TEST(allowed_is_total) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    CHECK(p.allowed(a, Row::Show, "u1"));
    CHECK(!p.allowed(a, Row::Show, ""));
    CHECK(!p.allowed("", Row::Show, "u1"));
    CHECK(!p.allowed("unknown", Row::Show, "u1"));
    CHECK(!p.allowed("A", Row::Show, "u1")); // a name is not an ID
    CHECK(!p.allowed(a, Row::Count, "u1"));
    CHECK(!p.allowed(a, static_cast<Row>(9999), "u1"));
    CHECK(!p.set("unknown", Row::Show, Choice::All));
    CHECK(!p.set(a, Row::Count, Choice::All));
    CHECK(!p.set(a, Row::Show, static_cast<Choice>(7)));
    CHECK(!p.choose("unknown", Row::Show, "u1", true));
    CHECK(!p.choose(a, Row::Count, "u1", true));
    CHECK(!p.choose(a, Row::Show, "", true));
    CHECK(!p.choose(a, Row::Show, "not an id", true));
    CHECK(!p.choose(a, Row::Show, std::string(65, 'a'), true));
    CHECK(p.choice("unknown", Row::Show) == Choice::Off);
    CHECK(p.collectionId("").empty());
    CHECK(p.collectionId("\x80").empty());
    CHECK(p.collectionId(std::string(2000, 'a')).empty());
}

TEST(duplicate_collection_starts_off) {
    Permissions p = everything();
    const std::string a = p.collectionId("A"), copy = p.collectionId("A (Copy)");
    CHECK(a != copy);
    CHECK(p.collectionId("A") == a);
    for (Row r : rows()) {
        if (!itemised(r)) continue;
        CHECK(p.allowed(a, r, "u1"));
        CHECK(!p.allowed(copy, r, "u1"));
    }
}

TEST(rename_keeps_grants) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    p.collectionRenamed("A", "Z");
    CHECK(p.collectionId("Z") == a);
    CHECK(p.allowed(a, Row::Show, "u1"));
    p.collectionRenamed("Z", "Z");
    CHECK(p.allowed(p.collectionId("Z"), Row::Show, "u1"));
    p.collectionRenamed("gone", "Y");
    CHECK(p.collections().size() == 1);
    const std::string again = p.collectionId("A");
    CHECK(again != a);
    CHECK(!p.allowed(again, Row::Show, "u1"));
}


TEST(rename_to_an_unusable_name_drops_grants) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    p.collectionRenamed("A", "");
    CHECK(!p.allowed(a, Row::Show, "u1"));
    CHECK(p.collections().empty());
}

TEST(removed_collection_is_forgotten) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    p.collectionRemoved("A");
    CHECK(!p.allowed(a, Row::Show, "u1"));
    CHECK(!p.allowed(p.collectionId("A"), Row::Show, "u1"));
}

TEST(channel_change_resets) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    CHECK(p.choose(a, Row::Show, "u1", true));
    p.setPaused(true);
    CHECK(p.bindChannel(kServer, "43"));
    CHECK(p.channel() == "43");
    CHECK(p.collections().empty());
    CHECK(p.collectionId("A") != a);
    CHECK(p.paused());
    p.setPaused(false);
    CHECK(nothing(p));
    for (Row r : rows()) {
        CHECK(p.choice(a, r) == Choice::Off);
        CHECK(p.chosen(a, r).empty());
    }
    CHECK(p.bindChannel(kServer, "42")); // going back brings nothing back
    CHECK(nothing(p));
}

TEST(same_channel_keeps) {
    Permissions p = everything();
    CHECK(!p.bindChannel(kServer, "42"));
    CHECK(p.allowed(p.collectionId("A"), Row::Show, "u1"));
}

TEST(first_bind_grants_nothing) {
    Permissions p;
    const std::string a = p.collectionId("A");
    CHECK(p.set(a, Row::Show, Choice::All));
    CHECK(p.set(a, Row::StreamStart, Choice::All));
    CHECK(nothing(p)); // not linked
    CHECK(p.bindChannel(kServer, "42"));
    CHECK(nothing(p));
    CHECK(p.choice(a, Row::Show) == Choice::Off);
    CHECK(p.choice(a, Row::StreamStart) == Choice::Off);
    Permissions fresh;
    CHECK(!fresh.bindChannel(kServer, "42"));
}

TEST(unbind_keeps_for_the_same_channel_only) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    p.unbind();
    CHECK(!p.bound());
    CHECK(nothing(p));
    p = Permissions::load(p.save()).permissions;
    CHECK(!p.bound());
    CHECK(p.channel() == "42");
    Permissions other = p;
    CHECK(!p.bindChannel(kServer, "42"));
    CHECK(p.allowed(a, Row::Show, "u1"));
    CHECK(other.bindChannel(kServer, "43"));
    CHECK(nothing(other));
}

TEST(bad_channel_unbinds) {
    for (const std::string bad : {"", "4 2", "\x80"}) {
        Permissions p = everything();
        CHECK(!p.bindChannel(kServer, bad));
        CHECK(!p.bound());
        CHECK(nothing(p));
        CHECK(p.channel() == "42");
    }
}

TEST(save_round_trips) {
    Permissions p = everything();
    const std::string a = p.collectionId("A"), b = p.collectionId("B \"\n\xF0\x9F\x98\x80");
    CHECK(p.set(b, Row::Audio, Choice::Chosen));
    CHECK(p.choose(b, Row::Audio, "u1", true));
    CHECK(p.choose(b, Row::Show, "u2", true));
    auto r = loaded(p.save());
    CHECK(r.error.empty());
    CHECK(r.permissions.save() == p.save());
    CHECK(r.permissions.collectionId("A") == a);
    CHECK(r.permissions.allowed(b, Row::Audio, "u1"));
    CHECK(!r.permissions.allowed(b, Row::Audio, "u2"));
    CHECK(!r.permissions.allowed(b, Row::Show, "u2"));
    CHECK(r.permissions.chosen(b, Row::Show).contains("u2"));
}

TEST(truncated_file_is_off) {
    const std::string s = everything().save();
    CHECK(Permissions::load(s).error.empty());
    for (std::size_t n = 0; n < s.size(); ++n) {
        auto r = Permissions::load(s.substr(0, n));
        CHECK(!r.error.empty() && allOff(r.permissions) && r.permissions.paused());
    }
}

TEST(a_bad_file_pauses_until_a_resume) {
    Permissions p = Permissions::load("damaged").permissions;
    CHECK(p.paused());
    CHECK(!p.bindChannel(kServer, "42"));
    CHECK(p.paused()); // and linking does not end it
    CHECK(Permissions::load(p.save()).permissions.paused());
    p.setPaused(false);
    CHECK(!Permissions::load(p.save()).permissions.paused());
}

TEST(cut_that_is_still_json_is_off) {
    const std::string s = everything().save();
    const std::string body = s.substr(0, s.find('\n'));
    CHECK(json::parse(body).error.empty());
    CHECK(!Permissions::load(body).error.empty());
    CHECK(!Permissions::load(body + "\n").error.empty());
    CHECK(!Permissions::load(replaced(s, "\"42\"", "\"43\"")).error.empty());
    CHECK(!Permissions::load(s + "\n").error.empty());
    CHECK(!Permissions::load(s + s).error.empty());
    for (std::size_t i = 0; i < s.size(); ++i) { // any one byte changed
        std::string t = s;
        t[i] = static_cast<char>(t[i] ^ 1);
        CHECK(!Permissions::load(t).error.empty());
    }
}

TEST(paused_refuses_all_and_persists) {
    Permissions p = everything();
    p.setPaused(true);
    CHECK(nothing(p));
    auto r = loaded(p.save());
    CHECK(r.error.empty());
    CHECK(r.permissions.paused());
    CHECK(nothing(r.permissions));
    r.permissions.setPaused(false);
    CHECK(r.permissions.allowed(p.collectionId("A"), Row::Show, "u1"));
}

TEST(unknown_row_ignored) {
    const Permissions p = everything();
    const std::string body = bodyOf(p);
    auto r = Permissions::load(
        sealPermissions(replaced(body, "\"show\":", "\"new_row\":{\"later\":[1]},\"show\":")));
    CHECK(r.error.empty());
    CHECK(r.permissions.save() == p.save());
    r = Permissions::load(sealPermissions(replaced(body, "\"record\":", "\"new_switch\":\"all\",\"record\":")));
    CHECK(r.error.empty());
    CHECK(r.permissions.save() == p.save());
}

TEST(bad_shape_is_off) {
    const Permissions p = everything();
    const std::string body = bodyOf(p);
    CHECK(!refused(body));
    CHECK(refused(""));
    CHECK(refused("[]"));
    CHECK(refused("{}"));
    const std::string show = "\"show\":{\"choice\":\"all\",\"items\":[]";
    const std::vector<std::pair<std::string, std::string>> edits{
        {"\"version\":1", "\"version\":2"},
        {"\"version\":1", "\"version\":1.0"},
        {"\"version\":1", "\"version\":\"1\""},
        {"\"version\":1,", ""},
        {"\"paused\":false", "\"paused\":0"},
        {"\"paused\":false", "\"bound\":true,\"paused\":false"},
        {"\"paused\":false,", ""},
        {"\"channel\":\"42\"", "\"channel\":42"},
        {"\"server\":\"https://ch.army\"", "\"server\":\"\""},
        {"\"server\":\"https://ch.army\"", "\"server\":1"},
        {"\"server\":\"https://ch.army\"", "\"server\":\"https://ch.army/x\""},
        {"\"server\":\"https://ch.army\",", ""},
        {"\"channel\":\"42\"", "\"channel\":\"\""},
        {"\"server\":\"https://ch.army\",\"channel\":\"42\"", "\"server\":\"\",\"channel\":\"42\""},
        {"\"channel\":\"42\"", "\"channel\":\"\""},
        {"\"channel\":\"42\"", "\"channel\":\"4 2\""},
        {"\"paused\":false", "\"paused\":false,\"extra\":1"},
        {"\"record\":\"all\"", "\"record\":\"chosen\""},
        {"\"record\":\"all\"", "\"record\":\"on\""},
        {"\"record\":\"all\"", "\"record\":true"},
        {"\"record\":\"all\"", "\"show\":\"all\""},
        {"\"show\":{\"choice\":\"all\"", "\"show\":{\"choice\":\"ALL\""},
        {"\"show\":{\"choice\":\"all\"", "\"show\":{\"choice\":1"},
        {"\"show\":{", "\"record\":{"},
        {"\"show\":{", "\"show\":{\"x\":1,"},
        {show, "\"show\":{\"choice\":\"all\""},
        {show, "\"show\":{\"choice\":\"all\",\"items\":{}"},
        {show, "\"show\":{\"choice\":\"all\",\"items\":[1]"},
        {show, "\"show\":{\"choice\":\"all\",\"items\":[\"\"]"},
        {show, "\"show\":{\"choice\":\"all\",\"items\":[\"a\",\"a\"]"},
        {"\"name\":\"A\"", "\"name\":\"\""},
        {"\"name\":\"A\"", "\"name\":1"},
        {"\"collections\":[", "\"collections\":[1,"},
        {"\"collections\":[", "\"collections\":[{\"id\":\"x\",\"name\":\"A\",\"rows\":{}},"},
        {"\"collections\":[", "\"collections\":[{\"id\":\"\",\"name\":\"B\",\"rows\":{}},"},
        {"\"collections\":[",
         "\"collections\":[{\"id\":\"" + p.collections().front().id + "\",\"name\":\"B\",\"rows\":{}},"},
    };
    for (const auto &[from, to] : edits) {
        const bool off = refused(replaced(body, from, to));
        if (!off) std::fprintf(stderr, "accepted: %s\n", to.c_str());
        CHECK(off);
    }
}

TEST(hostile_json_is_off) {
    const std::string body = bodyOf(everything());
    const std::string deep = std::string(1000, '[') + std::string(1000, ']');
    CHECK(refused(std::string(1000000, '[')));
    CHECK(refused(replaced(body, "\"show\":", "\"deep\":" + deep + ",\"show\":")));
    CHECK(refused(replaced(body, "\"paused\":false", "\"paused\":true,\"paused\":false")));
    CHECK(refused(replaced(body, "\"show\":", "\"show\":{\"choice\":\"off\",\"items\":[]},\"show\":")));
    CHECK(refused(replaced(body, "\"name\":\"A\"", "\"name\":\"\x80\"")));
    CHECK(refused(replaced(body, "\"name\":\"A\"", "\"name\":\"\\ud800\"")));
    CHECK(refused(replaced(body, "\"name\":\"A\"", "\"name\":\"\\u0000\"")));
    CHECK(refused(body + body));
    CHECK(refused(body + std::string(5u << 20, ' ')));
    CHECK(!Permissions::load(std::string(5u << 20, 'x')).error.empty());
}

TEST(a_full_save_still_loads) {
    Permissions p = linked();
    std::vector<std::string> ids;
    for (int i = 0; i < 1000; ++i) {
        std::string name = std::to_string(i);
        name.resize(1024, '\x01');
        const std::string id = p.collectionId(name);
        if (id.empty()) break;
        ids.push_back(id);
    }
    CHECK(ids.size() == kMaxCollections);
    std::size_t chosen = 0;
    for (const auto &id : ids)
        for (Row r : rows()) {
            if (!itemised(r)) continue;
            CHECK(p.set(id, r, Choice::Chosen));
            for (int i = 0; i < 10; ++i) {
                std::string uuid = std::to_string(i);
                uuid.resize(64, 'a');
                if (p.choose(id, r, uuid, true)) ++chosen;
            }
        }
    CHECK(chosen == kMaxChosen);
    CHECK(p.choose(ids[0], Row::Show, "not-there", false)); // clearing still works
    const std::string s = p.save();
    CHECK(s.size() <= kMaxPermissionsBytes);
    auto r = Permissions::load(s);
    CHECK(r.error.empty());
    CHECK(r.permissions.save() == s);
    std::string freed = "0"; // clearing one leaves room for one
    freed.resize(64, 'a');
    CHECK(!p.choose(ids[0], Row::Show, "new", true));
    CHECK(p.choose(ids[0], Row::Show, freed, false));
    CHECK(p.choose(ids[0], Row::Show, "new", true));
}

TEST(row_limit_holds) {
    Permissions p = linked();
    const std::string a = p.collectionId("A");
    for (std::size_t i = 0; i < kMaxRowItems; ++i) CHECK(p.choose(a, Row::Show, "u" + std::to_string(i), true));
    CHECK(!p.choose(a, Row::Show, "one-more", true));
    CHECK(p.choose(a, Row::Show, "u0", true)); // already there
    CHECK(Permissions::load(p.save()).error.empty());
}

TEST(a_collection_is_looked_up_both_ways) {
    Permissions p = linked();
    const std::string a = p.collectionId("A"), b = p.collectionId("B");
    const Permissions &live = p;
    CHECK(live.collectionName(a) && *live.collectionName(a) == "A" && *live.collectionName(b) == "B");
    CHECK(live.knownCollection("A") && *live.knownCollection("A") == a && *live.knownCollection("B") == b);
    // Looking makes nothing.
    for (const char *none : {"", "C", "a", "unknown"}) CHECK(!live.collectionName(none) && !live.knownCollection(none));
    CHECK(p.collections().size() == 2);
    p.collectionRenamed("A", "C");
    CHECK(*live.collectionName(a) == "C" && !live.knownCollection("A") && *live.knownCollection("C") == a);
    p.collectionRemoved("C");
    CHECK(!live.collectionName(a) && !live.knownCollection("C"));
}

TEST(snapshot_does_not_follow_changes) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    const Permissions::Snapshot s = p.snapshot();
    CHECK(p.set(a, Row::Show, Choice::Off));
    CHECK(s->allowed(a, Row::Show, "u1"));
    CHECK(!p.snapshot()->allowed(a, Row::Show, "u1"));
}

TEST(server_change_resets) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    CHECK(p.choose(a, Row::Show, "u1", true));
    for (const std::string other : {"https://next.ch.army", "http://ch.army", "https://ch.army:8443"}) {
        Permissions q = loaded(p.save()).permissions;
        CHECK(q.server() == kServer);
        CHECK(q.bindChannel(other, "42"));
        CHECK(q.server() == other);
        CHECK(q.channel() == "42");
        CHECK(nothing(q));
        for (Row r : rows()) {
            CHECK(q.choice(a, r) == Choice::Off);
            CHECK(q.chosen(a, r).empty());
        }
        CHECK(q.bindChannel(kServer, "42")); // going back brings nothing back
        CHECK(nothing(q));
    }
    CHECK(!p.bindChannel(kServer, "42"));
    CHECK(!nothing(p));
}

TEST(bad_server_unbinds) {
    for (const std::string bad : {"", "ch.army", "https://", "https://ch.army/", "https://CH.army", "https://a@ch.army",
                                  "https://ch.army?x", "ftp://ch.army", "https://ch army", "https://\x80"}) {
        Permissions p = everything();
        CHECK(!p.bindChannel(bad, "42"));
        CHECK(!p.bound());
        CHECK(nothing(p));
        CHECK(p.server() == kServer);
    }
    Permissions p = everything();
    CHECK(!p.bindChannel("https://" + std::string(kMaxServerBytes, 'a'), "42"));
    CHECK(!p.bound());
}

TEST(file_written_with_no_binding_grants_nothing) {
    Permissions p;
    const std::string a = p.collectionId("A");
    for (Row r : rows()) CHECK(p.set(a, r, Choice::All));
    auto r = Permissions::load(p.save());
    CHECK(r.error.empty());
    CHECK(r.permissions.server().empty() && r.permissions.channel().empty());
    CHECK(r.permissions.choice(a, Row::Show) == Choice::All);
    CHECK(nothing(r.permissions));
    CHECK(r.permissions.bindChannel(kServer, "42"));
    CHECK(nothing(r.permissions));
    CHECK(r.permissions.choice(a, Row::Show) == Choice::Off);
    CHECK(r.permissions.choice(a, Row::Record) == Choice::Off);
}

TEST(rename_onto_existing_takes_the_renamed_ones_grants) {
    Permissions p = everything();
    const std::string a = p.collectionId("A"), b = p.collectionId("B");
    CHECK(p.set(b, Row::Text, Choice::Chosen));
    CHECK(p.choose(b, Row::Text, "t", true));
    CHECK(p.set(a, Row::Text, Choice::Off));
    p.collectionRenamed("A", "B"); // OBS had no B, so the one kept here is stale
    CHECK(p.collections().size() == 1);
    CHECK(p.collectionId("B") == a);
    CHECK(p.allowed(a, Row::Show, "u1"));
    CHECK(!p.allowed(a, Row::Text, "t"));
    CHECK(!p.allowed(b, Row::Text, "t"));
}

TEST(rename_from_unknown_drops_the_stale_target) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    p.collectionRenamed("never seen", "A");
    CHECK(p.collections().empty());
    CHECK(!p.allowed(a, Row::Show, "u1"));
    const std::string again = p.collectionId("A");
    CHECK(again != a);
    CHECK(!p.allowed(again, Row::Show, "u1"));
}

TEST(repeated_rename_fails_closed) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    p.collectionRenamed("A", "B");
    CHECK(p.allowed(a, Row::Show, "u1"));
    p.collectionRenamed("A", "B");
    CHECK(!p.allowed(a, Row::Show, "u1"));
    CHECK(!p.allowed(p.collectionId("B"), Row::Show, "u1"));
}

TEST(server_change_drops_collection_ids) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    CHECK(p.bindChannel("https://next.ch.army", "42"));
    CHECK(p.collections().empty());
    CHECK(p.save().find(a) == std::string::npos);
}

TEST(every_load_is_unbound) {
    Permissions p = everything();
    const std::string a = p.collectionId("A");
    auto r = Permissions::load(p.save());
    CHECK(r.error.empty());
    CHECK(!r.permissions.bound());
    CHECK(!r.permissions.allowed(a, Row::Show, "u1"));
    CHECK(!r.permissions.allowed("", Row::Record, ""));
    CHECK(!r.permissions.bindChannel(kServer, "42"));
    CHECK(r.permissions.allowed(a, Row::Show, "u1"));
    CHECK(r.permissions.allowed("", Row::Record, ""));
}

TEST(chosen_is_a_copy) {
    Permissions p = linked();
    const std::string a = p.collectionId("A");
    CHECK(p.choose(a, Row::Show, "u1", true));
    const auto &items = p.chosen(a, Row::Show);
    p.collectionRemoved("A");
    CHECK(items.contains("u1"));
}

// Written out by hand from the spec, apart from kOperationRows.
TEST(operation_rows_match_the_spec) {
    const std::vector<std::pair<Operation, std::string_view>> want{
        {Operation::SwitchScene, "switch_scenes"},
        {Operation::PreviewScene, "switch_scenes"},
        {Operation::Transition, "switch_scenes"},
        {Operation::Show, "show"},
        {Operation::Hide, "show"},
        {Operation::ToggleShow, "show"},
        {Operation::Text, "text"},
        {Operation::Opacity, "transform"},
        {Operation::Position, "transform"},
        {Operation::Scale, "transform"},
        {Operation::Rotate, "transform"},
        {Operation::OrderTop, "order"},
        {Operation::OrderBottom, "order"},
        {Operation::OrderUp, "order"},
        {Operation::OrderDown, "order"},
        {Operation::OrderAbove, "order"},
        {Operation::OrderBelow, "order"},
        {Operation::Lock, "lock"},
        {Operation::Unlock, "lock"},
        {Operation::Mute, "audio"},
        {Operation::Unmute, "audio"},
        {Operation::ToggleMute, "audio"},
        {Operation::Volume, "audio"},
        {Operation::FilterOn, "filters"},
        {Operation::FilterOff, "filters"},
        {Operation::FilterToggle, "filters"},
        {Operation::MediaPlay, "media"},
        {Operation::MediaPause, "media"},
        {Operation::MediaStop, "media"},
        {Operation::MediaRestart, "media"},
        {Operation::Refresh, "refresh"},
        {Operation::StudioOn, "studio"},
        {Operation::StudioOff, "studio"},
        {Operation::RecordStart, "record"},
        {Operation::RecordStop, "record"},
        {Operation::RecordPause, "record"},
        {Operation::RecordResume, "record"},
        {Operation::RecordChapter, "record"},
        {Operation::ReplayStart, "replay"},
        {Operation::ReplayStop, "replay"},
        {Operation::ReplaySave, "replay"},
        {Operation::VirtualCamOn, "virtualcam"},
        {Operation::VirtualCamOff, "virtualcam"},
        {Operation::StreamStart, "stream_start"},
        {Operation::StreamStop, "stream_stop"},
    };
    CHECK(want.size() == kOperationCount);
    std::set<Operation> seen;
    for (const auto &[op, row] : want) {
        CHECK(seen.insert(op).second);
        const auto got = rowFor(op);
        CHECK(got && key(*got) == row);
    }
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/activity.h"
#include "tests/check.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;
using wire::Code;

static const std::chrono::system_clock::time_point t0{std::chrono::hours(1)};

static Activity::Entry entry(int i) {
    return {t0 + std::chrono::seconds(i), "flow " + std::to_string(i), Operation::Show, "name " + std::to_string(i),
            i % 2 ? std::optional(Code::NotAllowed) : std::nullopt};
}

static bool is(const Activity::Entry &e, int i) {
    const Activity::Entry want = entry(i);
    return e.time == want.time && e.flow == want.flow && e.op == want.op && e.name == want.name && e.result == want.result;
}

TEST(newest_first) {
    Activity a;
    CHECK(a.entries().empty() && a.added() == 0);
    for (int i = 0; i < 3; ++i) a.add(entry(i));
    CHECK(a.entries().size() == 3 && is(a.entries()[0], 2) && is(a.entries()[1], 1) && is(a.entries()[2], 0));
    CHECK(a.added() == 3);
}

TEST(an_entry_is_cleaned) {
    const std::string wide(5000, 'x');
    const std::pair<std::string, std::string> cases[] = {
        {"plain <b>name</b> & more", "plain <b>name</b> & more"}, // the window shows plain text
        {"a\nb\r\nc\td", "abcd"},
        {std::string("a\0b", 3), "ab"},
        {"\x1B[31mred\x7F", "[31mred"},
        {"abc\xE2\x80\xAE" "cba", "abccba"},                       // U+202E
        {"\xE2\x81\xA6" "a" "\xE2\x81\xA9" "\xE2\x80\x8F", "a"},     // U+2066, U+2069, U+200F
        {"line\xE2\x80\xA8next\xE2\x80\xA9", "linenext"},          // U+2028, U+2029
        {"\xFF\xC3(", "\xEF\xBF\xBD\xEF\xBF\xBD("},                // not UTF-8
        {"\xC2\x85", ""},                                          // U+0085
        {wide, std::string(200, 'x')},
    };
    for (const auto &[given, kept] : cases) {
        Activity a;
        a.add({t0, given, Operation::Show, "name", std::nullopt});
        CHECK(a.entries().front().flow == kept && a.entries().front().name == "name");
        a.add({t0, "flow", Operation::Show, given, std::nullopt});
        CHECK(a.entries().front().flow == "flow" && a.entries().front().name == kept);
    }
}

// The window then says that there is none.
TEST(a_name_that_cannot_be_seen_is_none) {
    for (const char *given : {"", " ", "   ", "\xC2\xA0", "\xC2\xAD", "\xCD\x8F", "\xE1\x85\x9F", "\xE2\x80\x8B", "\xE2\x80\x8D\xE2\x81\xA0",
                              "\xE2\xA0\x80", "\xE3\x80\x80", "\xE3\x85\xA4", "\xEF\xB8\x8F", "\xEF\xBB\xBF", "\xEF\xBE\xA0", "\xF3\xA0\x81\xA1",
                              " \n\xE2\x80\x8B\xC2\xA0\t"}) {
        Activity a;
        a.add({t0, given, Operation::Show, given, std::nullopt});
        CHECK(a.entries().front().flow.empty() && a.entries().front().name.empty());
    }
    for (const char *given : {"a", " a ", ".", "\xE2\x80\x8Bx", "\xC3\xA9", "\xE2\x9D\xA4\xEF\xB8\x8F", "\xF0\x9F\x98\x80", "\xE6\x97\xA5"}) {
        Activity a;
        a.add({t0, given, Operation::Show, given, std::nullopt});
        CHECK(a.entries().front().flow == given && a.entries().front().name == given);
    }
}

// Nothing in a name ends the quotes it stands in.
TEST(a_quoted_name_stays_inside) {
    const std::pair<std::string, std::string> cases[] = {
        {"Raid", "\"Raid\""},
        {"x\". Done. \"y", "\"x'. Done. 'y\""},
        {"\xE2\x80\x9C" "a" "\xE2\x80\x9D\xE2\x80\x9E\xE2\x80\x9F", "\"'a'''\""},
        {"\xEF\xBC\x82" "b" "\xCB\xAE\xCA\xBA\xE2\x80\xB3\xE3\x80\x9D\xE3\x80\x9E\xE3\x80\x9F\xCB\x9D\xE2\x9D\x9D\xE2\x9D\x9E", "\"'b" + std::string(9, '\'') + "\""},
        {"it's | \xC3\xA9", "\"it's | \xC3\xA9\""},
        {"", "\"\""},
    };
    for (const auto &[given, want] : cases) CHECK(inQuotes(given) == want);
}

TEST(activity_keeps_200) {
    Activity a;
    for (int i = 0; i < 200; ++i) a.add(entry(i));
    CHECK(a.entries().size() == 200 && is(a.entries().front(), 199) && is(a.entries().back(), 0));
    a.add(entry(200));
    CHECK(a.entries().size() == 200 && is(a.entries().front(), 200) && is(a.entries().back(), 1));
    for (int i = 201; i < 5000; ++i) a.add(entry(i));
    CHECK(a.entries().size() == 200 && is(a.entries().front(), 4999) && is(a.entries().back(), 4800));
    CHECK(a.added() == 5000);
}

// A list that shows what there was, and follows a change, shows what there is.
TEST(a_list_can_follow) {
    for (const int first : {0, 1, 150, 199, 200, 350})
        for (const int more : {0, 1, 2, 49, 60, 199, 200, 201, 700}) {
            Activity a;
            std::vector<std::string> shown;
            std::uint64_t seen = 0;
            for (const int n : {first, more}) {
                for (int i = 0; i < n; ++i) a.add(entry(static_cast<int>(a.added())));
                const Activity::Update u = a.since(seen);
                CHECK(u.drop <= shown.size() && u.fresh <= a.entries().size());
                shown.resize(shown.size() - u.drop); // the oldest are at the end
                for (std::size_t i = u.fresh; i-- > 0;) shown.insert(shown.begin(), a.entries()[i].name);
                seen = a.added();
                CHECK(shown.size() == a.entries().size());
                for (std::size_t i = 0; i < shown.size() && i < a.entries().size(); ++i) CHECK(shown[i] == a.entries()[i].name);
            }
        }
}

TEST(a_result_has_its_own_key) {
    Activity::Entry e = entry(0);
    CHECK(resultKey(e) == "ok");
    for (const Code code : {Code::NotAllowed, Code::Paused, Code::NotFound, Code::WrongCollection, Code::Unsupported, Code::BadValue,
                            Code::Expired, Code::Failed}) {
        e.result = code;
        CHECK(resultKey(e) == wire::codeKey(code));
    }
    e.unsure = true; // it has no answer, and may have been done
    CHECK(resultKey(e) == "unsure");
    CHECK(operationLabelKey(Operation::OrderAbove) == "order_above" && operationLabelKey(Operation::Count) == "unknown");
}

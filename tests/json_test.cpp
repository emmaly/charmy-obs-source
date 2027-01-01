// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/json.h"
#include "tests/check.h"

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

using namespace charmy;

static bool ok(std::string_view s) { return json::parse(s).error.empty(); }

TEST(reads_values) {
    auto r = json::parse(R"( {"a":[1,-2,3.5,true,false,null],"b":"x\n\u00e9\ud83d\ude00"} )");
    CHECK(r.error.empty());
    const auto *a = r.value.find("a");
    CHECK(a && a->array() && a->array()->size() == 6);
    if (!a || !a->array() || a->array()->size() != 6) return;
    CHECK(*(*a->array())[0].integer() == 1);
    CHECK(*(*a->array())[1].integer() == -2);
    CHECK(*(*a->array())[2].number() == 3.5);
    CHECK(*(*a->array())[3].boolean());
    CHECK((*a->array())[5].isNull());
    CHECK(*r.value.find("b")->string() == "x\n\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(r.value.find("c") == nullptr);
}

TEST(integers_stay_exact) {
    auto r = json::parse("[9223372036854775807,-9223372036854775808,9223372036854775808,1.0]");
    CHECK(r.error.empty());
    if (!r.value.array() || r.value.array()->size() != 4) return;
    const auto &a = *r.value.array();
    CHECK(a[0].integer() == std::numeric_limits<std::int64_t>::max());
    CHECK(a[1].integer() == std::numeric_limits<std::int64_t>::min());
    CHECK(!a[2].integer() && a[2].number());
    CHECK(!a[3].integer());
}

TEST(refuses_bad_syntax) {
    for (const char *s : {"", " ", "{", "[", "[1,]", "{\"a\":1,}", "{a:1}", "{\"a\"}", "'a'", "\"a",
                          "01", "-", "-01", "1.", ".5", "1e", "1e+", "+1", "0x1", "NaN", "Infinity", "1e999",
                          "tru", "truex", "nul", "\"\\x\"", "\"\\u12\"", "\"\\u12g4\"", "\"\t\"", "[1 2]",
                          "/*a*/1", "\xEF\xBB\xBF{}", "\v1"})
        CHECK(!ok(s));
    CHECK(!ok(std::string_view("\"\0\"", 3)));
    CHECK(!ok(std::string_view("1\0", 2)));
}

TEST(refuses_trailing_data) {
    CHECK(!ok("{} {}"));
    CHECK(!ok("1,"));
    CHECK(!ok("{}x"));
    CHECK(ok("{} \r\n\t"));
}

TEST(refuses_duplicate_keys) {
    CHECK(!ok(R"({"a":1,"a":1})"));
    CHECK(!ok(R"({"a":1,"b":2,"\u0061":3})"));
    CHECK(!ok(R"([{"x":{"a":1,"a":1}}])"));
    CHECK(ok(R"([{"a":1},{"a":1}])"));
}

TEST(refuses_bad_utf8) {
    for (const char *s : {"\"\x80\"", "\"\xC3\"", "\"\xC0\x80\"", "\"\xE0\x80\x80\"", "\"\xED\xA0\x80\"",
                          "\"\xED\xBF\xBF\"", "\"\xF4\x90\x80\x80\"", "\"\xF8\x88\x80\x80\x80\"", "\"\xFF\"",
                          "\"\xF0\x9F\x98\"", "{\"\x80\":1}"})
        CHECK(!ok(s));
    CHECK(ok("\"\xF4\x8F\xBF\xBF\xED\x9F\xBF\xEE\x80\x80\""));
}

TEST(refuses_lone_surrogates) {
    for (const char *s : {R"("\ud800")", R"("\udc00")", R"("\ud800x")", R"("\ud800\n")", R"("\ud800\u0041")",
                          R"("\ud800\ud800")", R"("\udc00\ud800")", R"({"\ud800":1})"})
        CHECK(!ok(s));
}

TEST(refuses_deep_nesting) {
    auto nest = [](std::size_t n) { return std::string(n, '[') + std::string(n, ']'); };
    CHECK(ok(nest(json::Limits{}.depth)));
    CHECK(!ok(nest(json::Limits{}.depth + 1)));
    CHECK(!ok(nest(1000000)));
    CHECK(!ok(std::string(1000000, '[')));
    std::string objects;
    for (int i = 0; i < 100000; ++i) objects += "{\"a\":";
    CHECK(!ok(objects));
    CHECK(!json::parse("[[]]", {.depth = 1}).error.empty());
}

TEST(refuses_huge) {
    CHECK(json::parse("\"1234\"", {.bytes = 6}).error.empty());
    CHECK(!json::parse("\"12345\"", {.bytes = 6}).error.empty());
    CHECK(!ok("\"" + std::string(json::Limits{}.bytes, 'a') + "\""));
}

TEST(a_failed_read_gives_null) {
    auto r = json::parse("{\"a\":1} x");
    CHECK(!r.error.empty());
    CHECK(r.value.isNull());
}

TEST(writes_what_it_reads) {
    json::Object o;
    o.push_back({"s", std::string("\"\\\x01\n\x7F\xF0\x9F\x98\x80") + '\0'});
    o.push_back({"n", std::int64_t{-5}});
    o.push_back({"d", 0.25});
    o.push_back({"b", true});
    o.push_back({"z", nullptr});
    o.push_back({"a", json::Array{json::Value("x"), json::Value(json::Object{})}});
    const std::string out = json::write(json::Value(o));
    auto back = json::parse(out);
    CHECK(back.error.empty());
    CHECK(json::write(back.value) == out);
    CHECK(back.value.find("s") && back.value.find("s")->string()->size() == 10);
    CHECK(out.find('\n') == std::string::npos);
}

TEST(pretty_only_adds_white_space) {
    CHECK(json::pretty(R"({"a":[1,{}],"b":"x,{[:\"","c":[]})") ==
          "{\n  \"a\": [\n    1,\n    {}\n  ],\n  \"b\": \"x,{[:\\\"\",\n  \"c\": []\n}");
    CHECK(json::pretty("").empty());
    const std::string spaced = R"({"a b":" c  d "})";
    const auto back = json::parse(json::pretty(spaced));
    CHECK(back.error.empty() && json::write(back.value) == spaced);
}

TEST(never_writes_invalid_json) {
    CHECK(json::write(json::Value(std::numeric_limits<double>::infinity())) == "null");
    CHECK(json::write(json::Value(std::numeric_limits<double>::quiet_NaN())) == "null");
    CHECK(json::write(json::Value("a\x80z")) == "\"a\xEF\xBF\xBDz\"");
}

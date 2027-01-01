// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/command.h"
#include "core/json.h"
#include "tests/check.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

using namespace charmy;
using namespace std::chrono_literals;
using wire::Code;
using Form = Inventory::Form;

static const std::string kPad = "\xF0\x9F\x8E\xAE"; // one emoji, U+1F3AE

static std::string repeat(std::string_view s, std::size_t n) {
    std::string out;
    while (n--) out += s;
    return out;
}

static std::string readFile(const std::filesystem::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct OpRow {
    std::string key, row;
    std::vector<std::string> args;
    bool takes(std::string_view arg) const { return std::find(args.begin(), args.end(), arg) != args.end(); }
};

static const std::vector<OpRow> &opsFile() {
    static const std::vector<OpRow> all = [] {
        std::vector<OpRow> out;
        const auto parsed = json::parse(readFile(CHARMY_TESTDATA "/ops.json"));
        const json::Value *ops = parsed.value.find("ops");
        if (!ops || !ops->array()) return out;
        for (const json::Value &op : *ops->array()) {
            OpRow r{*op.find("key")->string(), *op.find("row")->string(), {}};
            if (const json::Value *args = op.find("args"))
                for (const json::Value &a : *args->array()) r.args.push_back(*a.string());
            out.push_back(std::move(r));
        }
        return out;
    }();
    return all;
}

using Args = std::map<std::string, json::Value>;

static wire::Command make(const std::string &op, const Args &args) {
    wire::Command c;
    c.op = op;
    for (const auto &[k, v] : args) c.args.push_back({k, v});
    return c;
}

// full gives each argument the operation takes a good value.
static Args full(const OpRow &op) {
    static const Args all = {
        {"collection", "c-1"}, {"source", "u-1"}, {"holder", "u-2"}, {"item", std::int64_t{4}}, {"other_item", std::int64_t{7}},
        {"filter", "f-1"}, {"text", "hello"}, {"value", std::int64_t{50}}, {"unit", "db"}, {"x", 1.5}, {"y", -2.5},
        {"x_by", true}, {"y_by", true}, {"over_ms", std::int64_t{500}}, {"transition", "Fade"},
    };
    Args out;
    for (const std::string &a : op.args) out.emplace(a, all.at(a));
    if (op.key == "volume") out["value"] = std::int64_t{-6};
    return out;
}

static std::optional<Command> read(const std::string &op, const Args &args) {
    const auto r = readCommand(make(op, args));
    if (const Command *c = std::get_if<Command>(&r)) return *c;
    return std::nullopt;
}

static bool bad(const std::string &op, const Args &args) {
    const auto r = readCommand(make(op, args));
    const Code *c = std::get_if<Code>(&r);
    return c && *c == Code::BadValue;
}

static Args with(Args args, const std::string &key, json::Value v) {
    args[key] = std::move(v);
    return args;
}

static Args without(Args args, const std::string &key) {
    args.erase(key);
    return args;
}

static const OpRow &op(const std::string &key) {
    for (const OpRow &o : opsFile())
        if (o.key == key) return o;
    static const OpRow none;
    CHECK(!"an operation in ops.json");
    return none;
}

// A failing row of a table says which.
static void expect(bool ok, const std::string &what) {
    CHECK(ok);
    if (!ok) std::fprintf(stderr, "  %s\n", what.c_str());
}

TEST(the_operations_are_the_files) {
    const auto &ops = opsFile();
    CHECK(ops.size() == 45 && ops.size() == kOperationCount);
    std::vector<std::string> keys;
    for (std::size_t i = 0; i < ops.size() && i < kOperationCount; ++i) {
        const auto o = static_cast<Operation>(i);
        expect(key(o) == ops[i].key && operationFromKey(ops[i].key) == o, ops[i].key);
        expect(kOperationRows[i].first == o && key(kOperationRows[i].second) == ops[i].row, ops[i].key);
        keys.push_back(ops[i].key);
    }
    CHECK(supportedOperations() == keys);
    CHECK(key(Operation::Count).empty() && key(static_cast<Operation>(9999)).empty() && key(static_cast<Operation>(-1)).empty());
    for (const char *k : {"", "Scene", "scene ", "nope", "studio", "switch_scenes"}) CHECK(!operationFromKey(k));
}

TEST(every_fixture_reads) {
    std::set<std::string> covered;
    std::size_t n = 0;
    for (const auto &f : std::filesystem::directory_iterator(CHARMY_TESTDATA "/wire")) {
        if (!f.path().filename().string().starts_with("command")) continue;
        ++n;
        std::string text = readFile(f.path());
        const auto in = wire::parse(text);
        CHECK(in && in->type == wire::Incoming::Type::Command);
        if (!in) continue;
        const auto r = readCommand(in->command);
        const Command *c = std::get_if<Command>(&r);
        expect(c && key(c->op) == in->command.op, f.path().string());
        for (const json::Member &m : in->command.args) {
            expect(op(in->command.op).takes(m.key), m.key);
            covered.insert(m.key);
        }
    }
    CHECK(n == 10);
    for (const OpRow &o : opsFile())
        for (const std::string &a : o.args) expect(covered.contains(a), a);
}

TEST(a_fixture_reads_as_written) {
    const auto fixture = [](const char *name) -> Command {
        const auto in = wire::parse(readFile(std::string(CHARMY_TESTDATA "/wire/") + name + ".json"));
        if (!in) return {};
        const auto r = readCommand(in->command);
        const Command *c = std::get_if<Command>(&r);
        return c ? *c : Command{};
    };
    const std::string u1 = "11111111-1111-1111-1111-111111111111", u2 = "22222222-2222-2222-2222-222222222222";
    const Command text = fixture("command");
    CHECK(text.op == Operation::Text && text.collection == "c-1" && text.source == u1 && text.text == "Deaths: 3" && !text.over);
    const Command scene = fixture("command_scene");
    CHECK(scene.op == Operation::SwitchScene && scene.transition == "Fade" && scene.over == 500ms);
    const Command show = fixture("command_show");
    CHECK(show.op == Operation::ToggleShow && show.holder == u2 && show.item == 4 && !show.otherItem);
    const Command position = fixture("command_position");
    CHECK(position.x == -90001.0 && position.y == 120.5 && !position.xBy && position.yBy && position.over == 2000ms);
    const Command volume = fixture("command_volume_db");
    CHECK(volume.op == Operation::Volume && volume.value == -6.5 && volume.db && volume.over == 1000ms);
    const Command above = fixture("command_order_above");
    CHECK(above.op == Operation::OrderAbove && above.item == 4 && above.otherItem == 7);
    const Command filter = fixture("command_filter");
    CHECK(filter.op == Operation::FilterToggle && filter.filter == "33333333-3333-3333-3333-333333333333");
    const Command chapter = fixture("command_chapter");
    CHECK(chapter.op == Operation::RecordChapter && chapter.text == "Boss fight" && chapter.collection.empty());
    const Command transition = fixture("command_transition");
    CHECK(transition.op == Operation::Transition && transition.collection == "c-1" && transition.source.empty());
    const Command output = fixture("command_output");
    CHECK(output.op == Operation::StreamStop && output.collection.empty());
}

TEST(an_unknown_operation_is_unsupported) {
    for (const char *k : {"", "x", "Scene", "text_changed"}) {
        const auto r = readCommand(make(k, {{"collection", std::int64_t{1}}}));
        const Code *c = std::get_if<Code>(&r);
        CHECK(c && *c == Code::Unsupported);
    }
}

// Every argument, on every operation that takes it: what must be there, and
// every wrong type.
TEST(every_argument_of_every_operation) {
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    const json::Value everyType[] = {nullptr, true, std::int64_t{100}, 100.5, "s", json::Array{}, json::Object{}};
    const std::set<std::string> strings{"collection", "source", "holder", "filter", "text", "unit", "transition"};
    const std::set<std::string> ids{"collection", "source", "holder", "filter"};
    const std::set<std::string> whole{"item", "other_item", "over_ms"};
    const std::set<std::string> numbers{"value", "x", "y"};
    const std::set<std::string> bools{"x_by", "y_by"};
    for (const OpRow &o : opsFile()) {
        const Args good = full(o);
        expect(read(o.key, good).has_value(), o.key);
        for (const std::string &a : o.args) {
            const std::string where = o.key + " " + a;
            for (const json::Value &v : everyType) {
                const bool typed = strings.contains(a)   ? v.string() != nullptr
                                   : whole.contains(a)   ? v.integer().has_value()
                                   : numbers.contains(a) ? v.number().has_value()
                                                         : v.boolean().has_value();
                if (!typed) expect(bad(o.key, with(good, a, v)), where + " type " + json::write(v));
            }
            for (const double d : {inf, -inf, nan}) expect(bad(o.key, with(good, a, d)), where + " not finite");
            if (ids.contains(a)) {
                for (const std::string &v : {std::string(), std::string(65, 'a'), std::string("\xFF"), repeat(kPad, 65)})
                    expect(bad(o.key, with(good, a, v)), where + " id");
                expect(read(o.key, with(good, a, repeat(kPad, 64))).has_value(), where + " id of 64");
                expect(bad(o.key, with(good, a, std::string(1 << 20, 'a'))), where + " a huge id");
            }
            if (ids.contains(a) || a == "transition") {
                for (int c = 0; c < 0xA0; ++c) { // as code points: C0, DEL, and C1 are refused
                    std::string s = "a";
                    if (c >= 0x80) s += '\xC2';
                    s += static_cast<char>(c);
                    s += "b";
                    const bool control = c < 0x20 || c >= 0x7F;
                    expect(control ? bad(o.key, with(good, a, s)) : read(o.key, with(good, a, s)).has_value(),
                           where + " U+" + std::to_string(c));
                }
                expect(bad(o.key, with(good, a, std::string(1, '\0'))), where + " only NUL");
                expect(read(o.key, with(good, a, "a\xC2\xA0\xC3\x80")).has_value(), where + " U+00A0 and U+00C0");
            }
            const bool optional = a == "transition" || a == "over_ms" || a == "unit" || bools.contains(a) || a == "x" || a == "y";
            if (a == "unit") continue; // -6 is no percent
            if (a == "holder" || a == "item") {
                expect(bad(o.key, without(good, a)), where + " half a place");
                expect(read(o.key, without(without(good, "holder"), "item")).has_value() == !o.takes("other_item"), where + " no place");
            } else {
                expect(read(o.key, without(good, a)).has_value() == optional, where + " missing");
                if (!optional) expect(bad(o.key, without(good, a)), where + " missing is a bad value");
            }
        }
        if (!o.args.empty()) expect(bad(o.key, {}), o.key + " no arguments");
    }
    CHECK(bad("position", without(without(full(op("position")), "x"), "y")));
}

// What an operation does not take is not read, so it cannot be refused or kept.
TEST(other_arguments_are_ignored) {
    for (const OpRow &o : opsFile()) {
        Args args = full(o);
        for (const char *a : {"collection", "source", "holder", "item", "other_item", "filter", "text", "value", "unit", "x", "y", "x_by",
                              "y_by", "over_ms", "transition", "later"})
            if (!o.takes(a)) args[a] = json::Array{};
        const auto read1 = read(o.key, args);
        expect(read1 && key(read1->op) == o.key, o.key);
        for (auto &[k, v] : args)
            if (!o.takes(k)) v = "u-evil";
        const auto c = read(o.key, args);
        expect(c && c->collection != "u-evil" && c->source != "u-evil" && c->holder != "u-evil" && c->filter != "u-evil" &&
                   c->text != "u-evil" && c->transition != "u-evil",
               o.key);
    }
}

TEST(a_read_command_holds_every_argument) {
    const auto position = read("position", full(op("position")));
    CHECK(position && position->x == 1.5 && position->y == -2.5 && position->xBy && position->yBy && position->over == 500ms);
    CHECK(position && position->holder == "u-2" && position->item == 4);
    const auto plain = read("volume", {{"collection", "c-1"}, {"source", "u-1"}, {"value", 12.5}});
    CHECK(plain && plain->value == 12.5 && !plain->db && !plain->over && !plain->item && plain->holder.empty());
    const auto x = read("position", {{"collection", "c-1"}, {"source", "u-1"}, {"x", std::int64_t{0}}});
    CHECK(x && x->x == 0.0 && !x->y && !x->xBy);
}

TEST(numbers_are_held_to_their_ranges) {
    struct Range {
        const char *op, *arg;
        double low, high;
    };
    const Range ranges[] = {
        {"opacity", "value", 0, 100}, {"scale", "value", 1, 1000}, {"rotate", "value", -360, 360}, {"volume", "value", -100, 26},
        {"position", "x", -90001, 90001}, {"position", "y", -90001, 90001},
    };
    for (const Range &r : ranges) {
        const Args good = full(op(r.op));
        for (const double v : {r.low, r.high, (r.low + r.high) / 2}) expect(read(r.op, with(good, r.arg, v)).has_value(), r.op);
        for (const double v : {r.low - 0.001, r.high + 0.001, -1e300, 1e300}) expect(bad(r.op, with(good, r.arg, v)), r.op);
        expect(read(r.op, with(good, r.arg, static_cast<std::int64_t>(r.high))).has_value(), r.op);
        for (const std::int64_t v : {std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max()})
            expect(bad(r.op, with(good, r.arg, v)), r.op);
    }
    const Args percent = without(full(op("volume")), "unit");
    for (const double v : {0.0, 100.0}) CHECK(read("volume", with(percent, "value", v)).has_value());
    for (const double v : {-0.001, 100.001}) CHECK(bad("volume", with(percent, "value", v)));
    for (const char *unit : {"", "dB", "percent", "%", "db "}) CHECK(bad("volume", with(full(op("volume")), "unit", unit)));

    for (const OpRow &o : opsFile()) {
        if (!o.takes("over_ms")) continue;
        const std::int64_t most = o.key == "scene" ? 20'000 : 30'000;
        const Args good = full(o);
        for (const std::int64_t v : {std::int64_t{50}, most}) {
            const auto c = read(o.key, with(good, "over_ms", v));
            expect(c && c->over == std::chrono::milliseconds(v), o.key);
        }
        for (const std::int64_t v : {std::int64_t{49}, most + 1, std::int64_t{0}, std::int64_t{-1}, std::numeric_limits<std::int64_t>::min(),
                                     std::numeric_limits<std::int64_t>::max()})
            expect(bad(o.key, with(good, "over_ms", v)), o.key);
        expect(bad(o.key, with(good, "over_ms", 500.0)), o.key);
    }
    for (const char *a : {"item", "other_item"}) {
        const Args good = full(op("order_above"));
        for (const std::int64_t v : {std::int64_t{0}, std::int64_t{-1}, std::numeric_limits<std::int64_t>::min()})
            CHECK(bad("order_above", with(good, a, v)));
        CHECK(read("order_above", with(good, a, std::numeric_limits<std::int64_t>::max())).has_value());
    }
    CHECK(bad("order_above", with(full(op("order_above")), "other_item", std::int64_t{4}))); // itself
    CHECK(bad("order_below", with(full(op("order_below")), "other_item", std::int64_t{4})));
}

TEST(a_transition_is_a_name) {
    const Args good = full(op("scene"));
    CHECK(read("scene", with(good, "transition", repeat(kPad, 200)))->transition == repeat(kPad, 200));
    CHECK(bad("scene", with(good, "transition", repeat(kPad, 201))));
    CHECK(bad("scene", with(good, "transition", "")));
    CHECK(bad("scene", with(good, "transition", "a\xFF")));
    CHECK(bad("scene", with(good, "transition", std::string(1 << 20, 'a'))));
    CHECK(read("scene", without(good, "transition"))->transition.empty());
}

TEST(text_is_cleaned_and_held_to_2000_characters) {
    const Args good = full(op("text"));
    const auto text = [&](const std::string &s) { return read("text", with(good, "text", s)); };
    CHECK(text("") && text("")->text.empty()); // clears the source
    CHECK(text("a\r\nb\tc")->text == "a\nbc");
    CHECK(text("\t")->text.empty());
    CHECK(text(std::string(2000, 'a'))->text == std::string(2000, 'a'));
    CHECK(text(repeat(kPad, 2000))->text == repeat(kPad, 2000));
    CHECK(bad("text", with(good, "text", std::string(2001, 'a'))));
    CHECK(bad("text", with(good, "text", repeat(kPad, 2001))));
    CHECK(bad("text", with(good, "text", std::string(2001, '\n'))));
    CHECK(bad("text", with(good, "text", std::string(2001, '\x80')))); // not UTF-8 is counted by bytes
    CHECK(bad("text", with(good, "text", std::string(8 << 20, 'a'))));

    const auto chapter = [](const std::string &s) { return read("record_chapter", {{"text", s}}); };
    const auto badChapter = [](const std::string &s) { return bad("record_chapter", {{"text", s}}); };
    CHECK(chapter(repeat(kPad, 200))->text == repeat(kPad, 200));
    CHECK(badChapter(repeat(kPad, 201)));
    CHECK(chapter("Boss\tfight")->text == "Bossfight");
    for (const char *s : {"a\nb", "a\rb", "a\r\nb", "a\n", "a\xE2\x80\xA8"
                                                             "b",
                          "a\xE2\x80\xA9"
                          "b"})
        expect(badChapter(s), s);
    CHECK(badChapter("") && badChapter("\t")); // the server never sends one with no name
}

// The cases of TestCleanText in obsbridge/ops_test.go, and then what Go gives
// for every string of up to four of these bytes.
TEST(clean_text_is_gos) {
    const std::pair<std::string, std::string> cases[] = {
        {std::string("a\r\nb\0\tc", 7), "a\nbc"},
        {"a\rb", "a\nb"},
        {"x\xC2\x85y\x7Fz", "xyz"},
        {"hi \xF0\x9F\x98\x80 \xE2\x9D\xA4\xEF\xB8\x8F\xE2\x80\x8D", "hi \xF0\x9F\x98\x80 \xE2\x9D\xA4\xEF\xB8\x8F\xE2\x80\x8D"},
        {"", ""},
        {"a\xFF"
         "b",
         "ab"},
        {"a\xEF\xBF\xBD"
         "b",
         "a\xEF\xBF\xBD"
         "b"},                                         // a U+FFFD somebody wrote stays
        {"\r\xFF\n", "\n"},                            // invalid bytes go first
        {std::string("\r\0\n", 3), "\n\n"},            // control characters go last
        {"\r\r\n\n\r", "\n\n\n\n"},
        {"\xED\xA0\x80\xC0\x80\xF4\x90\x80\x80", ""},  // surrogate, overlong, past the end
        {"\xF0\x9F\x98", ""},
    };
    for (const auto &[in, want] : cases) expect(cleanText(in) == want, in);

    const unsigned char bytes[] = {'a', '\r', '\n', 0, '\t', 0x1F, 0x7F, 0x80, 0x85, 0x9F, 0xA0, 0xBF,
                                   0xC0, 0xC2, 0xE0, 0xE2, 0xED, 0xEF, 0xBD, 0xF0, 0xF4, 0xF5, 0xFF};
    std::uint64_t hash = 0xcbf29ce484222325u; // FNV-1a of each result and a 0xFF
    std::size_t n = 0;
    const auto add = [&](unsigned char b) { hash = (hash ^ b) * 0x100000001b3u; };
    const auto walk = [&](const auto &self, const std::string &s) -> void {
        ++n;
        for (const char c : cleanText(s)) add(static_cast<unsigned char>(c));
        add(0xFF);
        if (s.size() == 4) return;
        for (const unsigned char b : bytes) self(self, s + static_cast<char>(b));
    };
    walk(walk, "");
    CHECK(n == 292561);
    CHECK(hash == 0x4f803e092d3fbb1eu); // from Go's CleanText
}

// Whatever the arguments, reading ends, throws nothing, and keeps the limits.
TEST(hostile_arguments_never_break_the_reader) {
    std::mt19937 random(813);
    const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
    const json::Value values[] = {nullptr, true, false, std::int64_t{0}, std::int64_t{4}, std::numeric_limits<std::int64_t>::min(),
                                  std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -0.0, 1e308, "",
                                  "db", "c-1", "\xFF\xF0", std::string(3000, '\r'), json::Array{}, json::Object{}};
    const char *names[] = {"collection", "source", "holder", "item", "other_item", "filter", "text", "value", "unit",
                           "x", "y", "x_by", "y_by", "over_ms", "transition", ""};
    std::size_t good = 0, refused = 0;
    for (int round = 0; round < 40'000; ++round) {
        const OpRow &o = opsFile()[pick(opsFile().size())];
        wire::Command in = make(o.key, full(o));
        for (std::size_t k = pick(3); k > 0; --k) in.args.push_back({names[pick(std::size(names))], values[pick(std::size(values))]});
        if (!in.args.empty())
            for (std::size_t k = pick(3); k > 0; --k) in.args[pick(in.args.size())].value = values[pick(std::size(values))];
        if (!in.args.empty() && pick(4) == 0) in.args.erase(in.args.begin() + static_cast<std::ptrdiff_t>(pick(in.args.size())));
        const auto r = readCommand(in);
        if (const Code *code = std::get_if<Code>(&r)) {
            ++refused;
            CHECK(*code == Code::BadValue);
            continue;
        }
        ++good;
        const Command &c = std::get<Command>(r);
        CHECK(c.holder.empty() == !c.item && json::validUtf8(c.text) && c.text.size() <= 8000 && c.collection.size() <= 256);
        for (const auto &v : {c.value, c.x, c.y}) CHECK(!v || (*v >= -90001 && *v <= 90001));
        CHECK(!c.over || (*c.over >= 50ms && *c.over <= 30'000ms));
    }
    CHECK(good > 1000 && refused > 1000);
}

static ResolvedInventory studio() {
    Inventory inv;
    inv.collection = "Main";
    inv.items = {
        {"u-scene", "Live", "scene", Form::Scene, false, false, {}, {}},
        {"u-plain", "Picture", "image_source", Form::Source, false, false, {{"u-scene", 1}}, {}},
        {"u-text", "Deaths", "text_ft2_source", Form::Source, false, false, {{"u-scene", 2}}, {}},
        {"u-media", "Intro", "ffmpeg_source", Form::Source, true, true, {{"u-scene", 3}}, {}},
        {"u-web", "Alerts", "browser_source", Form::Source, true, false, {{"u-scene", 4}}, {}},
    };
    return resolve(std::move(inv));
}

struct Target {
    std::string fit, unfit;
};

static Target targetFor(Row row) {
    switch (row) {
    case Row::SwitchScenes: return {"u-scene", "u-plain"};
    case Row::Text: return {"u-text", "u-plain"};
    case Row::Audio:
    case Row::Media: return {"u-media", "u-plain"};
    case Row::Refresh: return {"u-web", "u-plain"};
    default: return {"u-plain", "u-scene"}; // a scene no other holds
    }
}

struct Gate {
    Permissions p;
    std::string coll, other;
    ResolvedInventory inv = studio();

    Gate() {
        p.bindChannel("https://ch.army", "42");
        coll = p.collectionId("Main");
        other = p.collectionId("Other");
    }
    std::optional<Code> operator()(const Command &c) const { return refuse(c, p, inv, coll); }
};

static Command commandFor(Operation o, const std::string &coll, const std::string &source) {
    Command c;
    c.op = o;
    if (itemised(*rowFor(o))) {
        c.collection = coll;
        c.source = source;
    }
    return c;
}

TEST(the_gate_over_every_operation_and_choice) {
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const auto o = static_cast<Operation>(i);
        const Row row = *rowFor(o);
        const std::string name(key(o));
        const Target t = targetFor(row);
        Gate g;
        // Every other row is All, so only the operation's own can let it pass.
        for (std::size_t r = 0; r < kRowCount; ++r) CHECK(g.p.set(g.coll, static_cast<Row>(r), Choice::All));
        CHECK(g.p.set(g.coll, row, Choice::Off));
        const Command c = commandFor(o, g.coll, t.fit);
        expect(g(c) == Code::NotAllowed, name + " off");

        if (!itemised(row)) {
            CHECK(g.p.set("", row, Choice::All));
            expect(!g(c), name + " on");
            Command elsewhere = c;
            elsewhere.collection = g.other;
            elsewhere.source = "u-none";
            expect(!g(elsewhere), name + " has no collection");
            expect(!refuse(c, g.p, g.inv, ""), name + " needs no active collection");
            g.p.setPaused(true);
            expect(g(c) == Code::Paused, name + " paused");
            g.p.unbind();
            expect(g(c) == Code::Paused, name + " paused comes first");
            g.p.setPaused(false);
            expect(g(c) == Code::NotAllowed, name + " unbound");
            continue;
        }

        const Command wrongKind = commandFor(o, g.coll, t.unfit);
        const Command gone = commandFor(o, g.coll, "u-none");
        const Command noSource = commandFor(o, g.coll, "");
        // Off: nothing tells a real UUID from another.
        expect(g(gone) == Code::NotAllowed && g(wrongKind) == Code::NotAllowed, name + " off probes");

        CHECK(g.p.set(g.coll, row, Choice::Chosen));
        expect(g(c) == Code::NotAllowed && g(gone) == Code::NotAllowed && g(wrongKind) == Code::NotAllowed, name + " chosen, none");
        CHECK(g.p.choose(g.coll, row, t.fit, true));
        expect(!g(c), name + " chosen");
        expect(g(gone) == Code::NotAllowed && g(wrongKind) == Code::NotAllowed, name + " chosen, another");
        CHECK(g.p.choose(g.coll, row, t.unfit, true) && g.p.choose(g.coll, row, "u-none", true));
        expect(g(gone) == Code::NotFound && g(wrongKind) == Code::NotAllowed, name + " chosen, gone and wrong kind");
        CHECK(g.p.set(g.coll, row, Choice::Off));
        expect(g(c) == Code::NotAllowed, name + " chosen items count only under Chosen");

        CHECK(g.p.set(g.coll, row, Choice::All));
        expect(!g(c), name + " all");
        expect(g(gone) == Code::NotFound, name + " all, gone");
        expect(g(wrongKind) == Code::NotAllowed, name + " all, wrong kind");
        expect(g(noSource) == Code::NotAllowed, name + " no source");

        // Another collection, even one that allows it.
        CHECK(g.p.set(g.other, row, Choice::All));
        for (const std::string &id : {g.other, std::string("nope"), std::string()})
            expect(g(commandFor(o, id, t.fit)) == Code::WrongCollection, name + " other collection");
        expect(g(commandFor(o, g.other, "u-none")) == Code::WrongCollection, name + " other collection, gone");
        expect(refuse(c, g.p, g.inv, g.other) == Code::WrongCollection, name + " collection switched");
        expect(refuse(c, g.p, g.inv, "") == Code::WrongCollection, name + " no active collection");
        expect(refuse(commandFor(o, "", t.fit), g.p, g.inv, "") == Code::WrongCollection, name + " no collection at all");
        // The inventory is of another collection than the active one.
        expect(refuse(commandFor(o, g.other, t.fit), g.p, g.inv, g.other) == Code::WrongCollection, name + " stale inventory");
        expect(refuse(commandFor(o, "nope", t.fit), g.p, g.inv, "nope") == Code::WrongCollection, name + " unknown collection");
        CHECK(g.p.set(g.other, row, Choice::Off));
        expect(refuse(commandFor(o, g.other, t.fit), g.p, g.inv, g.other) == Code::WrongCollection, name + " stale inventory, off");
        {
            Gate renamed = g;
            renamed.p.collectionRenamed("Main", "Main 2");
            expect(renamed(c) == Code::WrongCollection, name + " renamed since the inventory");
        }

        g.p.unbind();
        expect(g(c) == Code::NotAllowed && g(commandFor(o, g.other, t.fit)) == Code::NotAllowed, name + " unbound");
        g.p.setPaused(true);
        expect(g(c) == Code::Paused && g(commandFor(o, g.other, t.fit)) == Code::Paused && g(gone) == Code::Paused, name + " paused");
    }
}

TEST(a_transition_is_gated_on_the_scene_put_in_it) {
    Gate g;
    CHECK(g.p.set(g.coll, Row::SwitchScenes, Choice::Chosen));
    Command c = *read("transition", {{"collection", g.coll}, {"source", "u-scene"}});
    CHECK(g(c) == Code::NotAllowed); // the server cannot name the scene
    c.source = "u-scene";
    CHECK(g(c) == Code::NotAllowed);
    CHECK(g.p.choose(g.coll, Row::SwitchScenes, "u-scene", true));
    CHECK(!g(c));
}

// Only clear makes a Cleared, and only placeOf, from a Cleared, makes a Place.
template <class T> constexpr bool kSealed = !std::is_constructible_v<T, Command> && !std::is_default_constructible_v<T> &&
                                            !std::is_aggregate_v<T> && !std::is_assignable_v<T &, Command> &&
                                            std::is_same_v<decltype(*std::declval<T &>()), const Command &> &&
                                            std::is_same_v<decltype(std::declval<T &>().operator->()), const Command *>;
static_assert(kSealed<Cleared> && kSealed<Place>);
// Used once, and never kept beside another.
template <class T> constexpr bool kMoveOnly = !std::is_copy_constructible_v<T> && !std::is_copy_assignable_v<T> &&
                                              std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>;
static_assert(kMoveOnly<Cleared>);
static_assert(kMoveOnly<Place>);
static_assert(!std::is_constructible_v<Place, Cleared> && !std::is_constructible_v<Cleared, Place>);
static_assert(std::is_invocable_v<decltype(placeOf), const ResolvedInventory &, const Cleared &, std::string_view>);
static_assert(!std::is_invocable_v<decltype(placeOf), const ResolvedInventory &, const Command &, std::string_view>);
static_assert(!std::is_invocable_v<decltype(placeOf), const Inventory &, const Cleared &, std::string_view>);

TEST(clear_says_what_refuse_says) {
    Gate g;
    Command c = *read("text", {{"collection", g.coll}, {"source", "u-text"}, {"text", "hi"}});
    auto r = clear(c, g.p, g.inv, g.coll);
    CHECK(std::get_if<Code>(&r) && std::get<Code>(r) == Code::NotAllowed);
    CHECK(g.p.set(g.coll, Row::Text, Choice::All));
    r = clear(c, g.p, g.inv, g.coll);
    const Cleared *ok = std::get_if<Cleared>(&r);
    CHECK(ok && (*ok)->text == "hi" && (**ok).source == "u-text" && (*ok)->op == Operation::Text);
    c.source = "u-none";
    r = clear(c, g.p, g.inv, g.coll);
    CHECK(std::get_if<Code>(&r) && std::get<Code>(r) == Code::NotFound);
    g.p.setPaused(true);
    r = clear(c, g.p, g.inv, g.coll);
    CHECK(std::get_if<Code>(&r) && std::get<Code>(r) == Code::Paused);
}

// A command is placed in the inventory it was cleared with, and in no other,
// even one with the same words in it.
TEST(a_place_is_found_only_in_the_inventory_it_was_cleared_with) {
    Gate g;
    for (std::size_t r = 0; r < kRowCount; ++r) CHECK(g.p.set(g.coll, static_cast<Row>(r), Choice::All));
    CHECK(g.p.set("", Row::Studio, Choice::All));
    const ResolvedInventory twin = studio();
    const ResolvedInventory copy = g.inv; // the same one, which nothing changes
    for (const Operation op : {Operation::Show, Operation::Text, Operation::SwitchScene, Operation::Mute, Operation::StudioOn}) {
        const bool items = itemised(*rowFor(op));
        auto r = clear(commandFor(op, g.coll, items ? targetFor(*rowFor(op)).fit : ""), g.p, g.inv, g.coll);
        const Cleared *cleared = std::get_if<Cleared>(&r);
        CHECK(cleared != nullptr);
        if (!cleared) continue;
        CHECK(std::holds_alternative<Place>(placeOf(g.inv, *cleared, "u-scene")));
        CHECK(std::holds_alternative<Place>(placeOf(copy, *cleared, "u-scene")));
        const auto other = placeOf(twin, *cleared, "u-scene");
        expect(std::get_if<Code>(&other) && std::get<Code>(other) == Code::NotFound, std::string(key(op)));
    }
}

// Two scenes, and a group in the first. u-a is in both scenes, and twice in the
// second. u-g is in the group only. u-x has a place of u-b's, as no OBS gives.
static Inventory stage() {
    Inventory inv;
    inv.collection = "Main";
    inv.transitions = {"Cut", "Fade", "Twice", "Twice"};
    inv.items = {
        {"u-live", "Live", "scene", Form::Scene, false, false, {}, {}},
        {"u-next", "Next", "scene", Form::Scene, false, false, {{"u-live", 9}}, {}},
        {"u-group", "Group", "group", Form::Group, false, false, {{"u-live", 5}}, {}},
        {"u-a", "A", "image_source", Form::Source, false, false, {{"u-live", 1}, {"u-next", 1}, {"u-next", 2}, {"u-gone", 8}},
         {{"f-a", "Charmy opacity"}, {"f-twice", "one"}, {"f-twice", "two"}}},
        {"u-b", "B", "image_source", Form::Source, false, false, {{"u-live", 2}, {"u-live", 7}}, {{"f-b", "Blur"}}},
        {"u-g", "G", "image_source", Form::Source, false, false, {{"u-group", 1}, {"u-group", 3}}, {}},
        {"u-h", "H", "image_source", Form::Source, false, false, {{"u-group", 4}, {"u-next", 6}}, {}},
        {"u-x", "X", "image_source", Form::Source, false, false, {{"u-live", 7}, {"u-next", 11}, {"u-next", 11}}, {}},
        {"u-loose", "Loose", "image_source", Form::Source, false, false, {}, {}},
    };
    return inv;
}

struct Stage : Gate {
    Stage() {
        inv = resolve(stage());
        for (std::size_t r = 0; r < kRowCount; ++r) CHECK(p.set(coll, static_cast<Row>(r), Choice::All));
    }
    // place gives the holder and item found, or nothing for NotFound.
    std::optional<Command> place(const Command &c, std::string_view program = "u-live") const {
        const auto cleared = clear(c, p, inv, coll);
        CHECK(std::holds_alternative<Cleared>(cleared));
        if (!std::holds_alternative<Cleared>(cleared)) return std::nullopt;
        const auto found = placeOf(inv, std::get<Cleared>(cleared), program);
        if (const Place *at = std::get_if<Place>(&found)) return **at;
        CHECK(std::get<Code>(found) == Code::NotFound);
        return std::nullopt;
    }
};

static std::vector<Operation> placed(bool otherItem) {
    std::vector<Operation> out;
    for (const OpRow &o : opsFile())
        if (o.takes("holder") && o.takes("other_item") == otherItem) out.push_back(*operationFromKey(o.key));
    return out;
}

TEST(an_item_is_found_only_among_its_sources_places) {
    Stage s;
    struct Case {
        const char *what, *source, *holder;
        std::int64_t item;
        bool found;
    };
    const Case cases[] = {
        {"its place", "u-a", "u-live", 1, true},
        {"its place in another scene", "u-a", "u-next", 1, true},
        {"its copy in another scene", "u-a", "u-next", 2, true},
        {"another source's place", "u-a", "u-live", 2, false},
        {"another source's place, the other way", "u-b", "u-live", 1, false},
        {"another holder's item", "u-b", "u-next", 2, false},
        {"an item of its other holder only", "u-a", "u-live", 9, false},
        {"a group's item", "u-g", "u-group", 1, true},
        {"a group's other copy", "u-g", "u-group", 3, true},
        {"a group's item, named in the scene that holds the group", "u-g", "u-live", 1, false},
        {"a scene's item, named in the group", "u-a", "u-group", 1, false},
        {"a group itself", "u-group", "u-live", 5, true},
        {"a group in itself", "u-group", "u-group", 1, false},
        {"a nested scene", "u-next", "u-live", 9, true},
        {"a holder that is not here", "u-a", "u-gone", 8, false},
        {"a holder that is a source", "u-a", "u-b", 1, false},
        {"no such item", "u-a", "u-live", 99, false},
        {"item 0", "u-a", "u-live", 0, false},
        {"two sources with one place", "u-b", "u-live", 7, false},
        {"two sources with one place, the other", "u-x", "u-live", 7, false},
        {"one place given twice", "u-x", "u-next", 11, false},
        {"a source in no scene", "u-loose", "u-live", 1, false},
    };
    for (const Operation o : placed(false))
        for (const Case &c : cases)
            for (const char *program : {"u-live", "u-next", "", "u-gone"}) { // which is program says nothing here
                Command command = commandFor(o, s.coll, c.source);
                command.holder = c.holder;
                command.item = c.item;
                const auto at = s.place(command, program);
                expect(at.has_value() == c.found, std::string(key(o)) + " " + c.what);
                if (at) expect(at->source == c.source && at->holder == c.holder && at->item == c.item, c.what);
            }
}

TEST(an_item_with_no_ids_is_the_one_in_the_program_scene) {
    Stage s;
    struct Case {
        const char *source, *program;
        std::optional<std::int64_t> item;
    };
    const Case cases[] = {
        {"u-a", "u-live", 1},                // it is in another scene as well
        {"u-a", "u-next", std::nullopt},     // two copies
        {"u-b", "u-next", std::nullopt},     // not there
        {"u-b", "u-live", std::nullopt},     // two, one of them another source's as well
        {"u-g", "u-live", std::nullopt},     // only in a group in it
        {"u-g", "u-group", std::nullopt},    // a group is no program scene
        {"u-h", "u-group", std::nullopt},
        {"u-h", "u-next", 6},
        {"u-h", "u-live", std::nullopt},
        {"u-group", "u-live", 5},
        {"u-next", "u-live", 9},
        {"u-next", "u-next", std::nullopt},
        {"u-x", "u-live", std::nullopt},     // another source's as well
        {"u-x", "u-next", std::nullopt},     // given twice
        {"u-loose", "u-live", std::nullopt},
        {"u-a", "", std::nullopt},
        {"u-a", "u-gone", std::nullopt},
        {"u-a", "u-b", std::nullopt},
    };
    for (const Operation o : placed(false))
        for (const Case &c : cases) {
            const auto at = s.place(commandFor(o, s.coll, c.source), c.program);
            const std::string what = std::string(key(o)) + " " + c.source + " in " + c.program;
            expect(at.has_value() == c.item.has_value(), what);
            if (at) expect(at->holder == c.program && at->item == c.item, what);
        }
    // Half a place is no place, and is not filled in.
    for (const Operation o : placed(false)) {
        Command command = commandFor(o, s.coll, "u-a");
        command.holder = "u-live";
        CHECK(!s.place(command));
        command.holder.clear();
        command.item = 1;
        CHECK(!s.place(command));
    }
}

TEST(another_item_is_in_the_same_holder) {
    Stage s;
    struct Case {
        const char *what, *source, *holder;
        std::int64_t item;
        std::optional<std::int64_t> other;
        bool found;
    };
    const Case cases[] = {
        {"another source's", "u-a", "u-live", 1, 2, true},
        {"the group's", "u-a", "u-live", 1, 5, true},
        {"its own copy", "u-a", "u-next", 1, 2, true},
        {"in a group", "u-g", "u-group", 1, 4, true},
        {"itself", "u-a", "u-live", 1, 1, false},
        {"in another scene", "u-a", "u-live", 1, 6, false},
        {"in the group in it", "u-a", "u-live", 1, 4, false},
        {"in the scene of its group", "u-g", "u-group", 1, 5, false},
        {"not there", "u-a", "u-live", 1, 99, false},
        {"of two sources", "u-a", "u-live", 1, 7, false},
        {"given twice", "u-a", "u-next", 1, 11, false},
        {"none", "u-a", "u-live", 1, std::nullopt, false},
        {"its own is another source's", "u-a", "u-live", 2, 1, false},
    };
    const auto ops = placed(true);
    CHECK(ops.size() == 2);
    for (const Operation o : ops)
        for (const Case &c : cases) {
            Command command = commandFor(o, s.coll, c.source);
            command.holder = c.holder;
            command.item = c.item;
            command.otherItem = c.other;
            const auto at = s.place(command);
            expect(at.has_value() == c.found, std::string(key(o)) + " " + c.what);
            if (at) expect(at->otherItem == c.other && at->item == c.item, c.what);
        }
}

TEST(a_filter_is_the_sources_own) {
    Stage s;
    const std::tuple<const char *, const char *, bool> cases[] = {
        {"u-a", "f-a", true}, {"u-b", "f-b", true}, {"u-a", "f-b", false}, {"u-b", "f-a", false}, {"u-a", "f-none", false},
        {"u-a", "", false}, {"u-a", "Charmy opacity", false}, {"u-a", "f-twice", false}, {"u-g", "f-a", false},
    };
    for (const Operation o : {Operation::FilterOn, Operation::FilterOff, Operation::FilterToggle})
        for (const auto &[source, filter, found] : cases) {
            Command command = commandFor(o, s.coll, source);
            command.filter = filter;
            expect(s.place(command).has_value() == found, std::string(key(o)) + " " + source + " " + filter);
        }
}

TEST(a_transition_is_in_the_inventory) {
    Stage s;
    const std::pair<const char *, bool> cases[] = {
        {"", true}, {"Cut", true}, {"Fade", true}, {"fade", false}, {"Fade ", false}, {"Fad", false}, {"Wipe", false}, {"Twice", false},
    };
    for (const auto &[name, found] : cases) {
        Command command = commandFor(Operation::SwitchScene, s.coll, "u-live");
        command.transition = name;
        expect(s.place(command).has_value() == found, name);
    }
}

TEST(what_names_no_place_is_placed_as_it_is) {
    Stage s;
    for (const OpRow &o : opsFile()) {
        if (o.takes("holder") || o.takes("filter")) continue;
        const Operation op = *operationFromKey(o.key);
        const bool needs = itemised(*rowFor(op));
        Command command = commandFor(op, s.coll, needs ? targetFor(*rowFor(op)).fit : "");
        if (needs && *rowFor(op) != Row::SwitchScenes) continue; // kinds the stage has not; below
        if (needs) command.source = "u-live";
        if (!needs) CHECK(s.p.set("", *rowFor(op), Choice::All));
        const auto at = s.place(command, "");
        expect(at && at->op == op && at->source == command.source && !at->item && at->holder.empty(), o.key);
    }
    Gate g;
    CHECK(g.p.set(g.coll, Row::Audio, Choice::All));
    const auto cleared = clear(commandFor(Operation::Volume, g.coll, "u-media"), g.p, g.inv, g.coll);
    const auto found = placeOf(g.inv, std::get<Cleared>(cleared), "");
    CHECK(std::holds_alternative<Place>(found));
    const auto other = placeOf(s.inv, std::get<Cleared>(cleared), "");
    CHECK(std::get_if<Code>(&other) && std::get<Code>(other) == Code::NotFound);
}

TEST(an_operation_that_does_not_exist_is_refused) {
    Gate g;
    for (std::size_t r = 0; r < kRowCount; ++r) CHECK(g.p.set(g.coll, static_cast<Row>(r), Choice::All));
    for (const Operation o : {Operation::Count, static_cast<Operation>(9999), static_cast<Operation>(-1)}) {
        Command c;
        c.op = o;
        c.collection = g.coll;
        c.source = "u-plain";
        CHECK(g(c) == Code::NotAllowed);
    }
    CHECK(g(Command{}) == Code::NotAllowed);
}

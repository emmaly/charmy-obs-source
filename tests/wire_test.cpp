// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/wire.h"
#include "tests/check.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <utility>

using namespace charmy;

static const std::string kPad = "\xF0\x9F\x8E\xAE"; // one emoji, U+1F3AE

static std::string repeat(std::string_view s, std::size_t n) {
    std::string out;
    while (n--) out += s;
    return out;
}

static std::map<std::string, std::string> fixtures() {
    std::map<std::string, std::string> all;
    for (const auto &f : std::filesystem::directory_iterator(CHARMY_TESTDATA "/wire")) {
        if (f.path().extension() != ".json") continue;
        std::ifstream in(f.path(), std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(in), {}};
        while (text.ends_with('\n')) text.pop_back();
        all[f.path().stem().string()] = text;
    }
    return all;
}

static std::string command(const std::string &body) { return R"({"type":"command","id":"c1","command":)" + body + "}"; }

// with adds each field, so that no initializer leaves a member out.
template <class F> static wire::Event eventWith(std::string kind, F f) {
    wire::Event e;
    e.kind = std::move(kind);
    f(e);
    return e;
}

TEST(every_fixture_parses) {
    const auto all = fixtures();
    CHECK(all.size() == 42);
    for (const auto &[name, text] : all) {
        const auto in = wire::parse(text);
        CHECK(in.has_value());
        if (!in) continue;
        const auto want = name == "ping"                ? wire::Incoming::Type::Ping
                          : name.starts_with("command") ? wire::Incoming::Type::Command
                                                        : wire::Incoming::Type::Ignored;
        CHECK(in->type == want);
    }
}

TEST(reads_a_command) {
    const auto in = wire::parse(fixtures()["command"]);
    CHECK(in && in->id == "cmd-7" && in->command.op == "text" && in->command.flow == "Death counter");
    CHECK(in && in->command.ttlMs == 3000 && in->command.args.size() == 3);
    CHECK(in && in->command.args.size() == 3 && *in->command.args[2].value.string() == "Deaths: 3");

    const auto bare = wire::parse(command(R"({"op":"studio_on"})"));
    CHECK(bare && bare->command.flow.empty() && bare->command.ttlMs == 3000 && bare->command.args.empty());
}

TEST(ignores_unknown_types_and_fields) {
    const auto type = wire::parse(R"({"type":"open_window","id":"1","extra":[1]})");
    CHECK(type && type->type == wire::Incoming::Type::Ignored);
    const auto field = wire::parse(R"({"new":{"a":1},"type":"command","id":"c1","command":{"op":"x","later":null}})");
    CHECK(field && field->type == wire::Incoming::Type::Command && field->command.op == "x");
}

TEST(a_flow_name_is_cleaned) {
    const auto in = wire::parse(command("{\"op\":\"x\",\"flow\":\"a\\u0000\\n\xE2\x80\xAE" + std::string(300, 'b') + "\"}"));
    CHECK(in && in->command.flow == "a" + std::string(199, 'b'));
}

TEST(refuses_hostile_frames) {
    const std::string deep = repeat("[", 5) + repeat("]", 5);
    CHECK(wire::parse(command(R"({"op":"x","args":{"a":)" + deep + "}}")).has_value()); // depth 8
    const std::string hostile[] = {
        "",
        " ",
        "null",
        "[]",
        "\"ping\"",
        "{}",
        "{",
        "\xFF",
        R"({"type":""})",
        R"({"type":1})",
        R"({"type":null})",
        R"({"Type":"ping"})",
        R"({"type":"ping"}{"type":"ping"})",
        R"({"type":"ping"} x)",
        R"({"type":"ping",})",
        R"({"type":"ping","type":"command"})",
        R"({"type":"ping","x":{"a":1,"a":2}})",
        R"({"type":"ping","id":7})",
        R"({"type":"ping","id":null})",
        R"({"type":"ping","x":NaN})",
        R"({"type":"ping","x":Infinity})",
        R"({"type":"ping","x":1e999})",
        "{\"type\":\"ping\",\"x\":\"\xC0\x80\"}",
        "{\"type\":\"ping\",\"x\":\"\xED\xA0\x80\"}",
        R"({"type":"ping","x":"\ud800"})",
        "{\"type\":\"ping\",\"x\":\"\n\"}",
        "\xEF\xBB\xBF{\"type\":\"ping\"}",
        std::string("{\"type\":\"ping\"}\0", 16),
        command(R"({"op":"x","args":{"a":[)" + deep + "]}}"), // depth 9
        std::string(200000, '['),
        R"({"type":"command"})",
        R"({"type":"command","id":"c1"})",
        R"({"type":"command","command":{"op":"x"}})",
        R"({"type":"command","id":"","command":{"op":"x"}})",
        R"({"type":"command","id":")" + std::string(65, 'a') + R"(","command":{"op":"x"}})",
        command("null"),
        command("[]"),
        command("{}"),
        command(R"({"op":""})"),
        command(R"({"op":1})"),
        command(R"({"op":")" + std::string(65, 'a') + "\"}"),
        command(R"({"op":"x","flow":1})"),
        command(R"({"op":"x","flow":null})"),
        command(R"({"op":"x","ttl_ms":"5"})"),
        command(R"({"op":"x","ttl_ms":1.5})"),
        command(R"({"op":"x","ttl_ms":1e3})"),
        command(R"({"op":"x","ttl_ms":99999999999999999999})"),
        command(R"({"op":"x","args":[]})"),
        command(R"({"op":"x","args":null})"),
        command(R"({"op":"x","args":{"a":1,"a":2}})"),
    };
    for (const auto &frame : hostile) {
        const bool refused = !wire::parse(frame);
        CHECK(refused);
        if (!refused) std::fprintf(stderr, "  %.100s\n", frame.c_str());
    }
}

TEST(a_frame_is_at_most_256_kib) {
    const std::string head = R"({"type":"ping","x":")", tail = "\"}";
    const std::string most = head + std::string(wire::kMaxFrame - head.size() - tail.size(), 'a') + tail;
    CHECK(most.size() == 256 * 1024);
    CHECK(wire::parse(most).has_value());
    CHECK(!wire::parse(most + " "));
}

TEST(a_ttl_is_clamped) {
    const std::pair<const char *, std::int64_t> ttls[] = {
        {"-9223372036854775808", 1}, {"-1", 1},      {"0", 3000},    {"1", 1},
        {"2999", 2999},              {"3000", 3000}, {"3001", 3000}, {"9223372036854775807", 3000},
    };
    for (const auto &[ttl, want] : ttls) {
        const auto in = wire::parse(command(std::string(R"({"op":"x","ttl_ms":)") + ttl + "}"));
        CHECK(in && in->command.ttlMs == want);
    }
}

TEST(only_a_command_has_an_id) {
    for (const char *type : {"ping", "hello", "report", "unheard_of"}) {
        const auto in = wire::parse(std::string(R"({"id":"c1","type":")") + type + "\"}");
        CHECK(in && in->id.empty());
    }
}

TEST(a_result_needs_a_usable_id) {
    CHECK(!wire::result("", std::nullopt));
    CHECK(!wire::result(std::string(65, 'a'), wire::Code::Failed));
    CHECK(!wire::result("\xFF", std::nullopt));
    CHECK(wire::result(std::string(64, 'a'), std::nullopt).has_value());
}

TEST(an_id_is_counted_in_characters) {
    const std::string id = repeat(kPad, 64);
    const auto in = wire::parse(R"({"type":"command","id":")" + id + R"(","command":{"op":"x"}})");
    CHECK(in && in->id == id);
}

TEST(builders_give_the_fixtures) {
    auto all = fixtures();
    wire::Hello h;
    h.plugin = "0.1.0";
    h.obs = "31.0.0";
    h.instance = "7c1e5a2e-3f1d-4a55-9d0e-2f4a8b6c9d10";
    h.supports = {"scene", "show", "text"};
    CHECK(wire::hello(h) == all["hello"]);
    CHECK(wire::paused() == all["paused"]);
    CHECK(wire::pong() == all["pong"]);
    CHECK(wire::result("cmd-7", wire::Code::NotAllowed) == all["result"]);
    const wire::Event e = eventWith("scene_changed", [](wire::Event &v) {
        v.collection = "col-1";
        v.uuid = "11111111-1111-1111-1111-111111111111";
        v.fromUuid = "22222222-2222-2222-2222-222222222222";
        v.cause = "cmd-7";
        v.seq = 40;
        v.values = {{"scene", "Main"}, {"from_scene", "Starting soon"}};
    });
    CHECK(wire::event(e) == all["event_scene_changed"]);
    const wire::Event moved = eventWith("moved", [](wire::Event &v) {
        v.collection = "col-1";
        v.uuid = "11111111-1111-1111-1111-111111111111";
        v.sceneUuid = "22222222-2222-2222-2222-222222222222";
        v.seq = 47;
        v.values = {{"source", "Webcam"}, {"scene", "Main"}, {"x", std::int64_t{960}}, {"y", std::int64_t{-20}}};
    });
    CHECK(wire::event(moved) == all["event_moved"]);
}

TEST(builders_leave_out_what_is_empty) {
    CHECK(wire::hello({}) == R"({"type":"hello","hello":{"version":1,"paused":false}})");
    CHECK(wire::result("a", std::nullopt) == R"({"type":"result","id":"a","result":{"ok":true}})");
    CHECK(wire::event(eventWith("connected", [](wire::Event &) {})) == R"({"type":"event","event":{"kind":"connected"}})");
}

TEST(every_code_is_the_wires) {
    const std::pair<wire::Code, const char *> codes[] = {
        {wire::Code::NotAllowed, "not_allowed"},  {wire::Code::Paused, "paused"},
        {wire::Code::NotFound, "not_found"},      {wire::Code::WrongCollection, "wrong_collection"},
        {wire::Code::Unsupported, "unsupported"}, {wire::Code::BadValue, "bad_value"},
        {wire::Code::Expired, "expired"},         {wire::Code::Failed, "failed"},
    };
    for (const auto &[code, text] : codes)
        CHECK(wire::result("a", code) == std::string(R"({"type":"result","id":"a","result":{"ok":false,"code":")") + text + "\"}}");
}

TEST(a_hello_stays_in_the_limits) {
    wire::Hello h;
    h.plugin = std::string(1000, 'p');
    h.obs = "\xFF\n";
    h.instance = std::string(65, 'i');
    h.supports.assign(1000, repeat(kPad, 64));
    h.supports.insert(h.supports.begin(), std::string(65, 'x'));
    const std::string text = wire::hello(h);
    CHECK(text.size() <= wire::kMaxFrame && wire::parse(text).has_value());
    CHECK(text.find(std::string(200, 'p')) != std::string::npos);
    CHECK(text.find(std::string(201, 'p')) == std::string::npos);
    CHECK(text.find("xx") == std::string::npos && text.find("ii") == std::string::npos);
}

TEST(an_event_past_a_limit_is_not_built) {
    const auto values = [](json::Object v) { return wire::event(eventWith("a", [&](wire::Event &e) { e.values = v; })); };
    CHECK(!values({{"text", std::string(wire::kMaxFrame, 'a')}}));
    json::Value deep = "x";
    for (int i = 0; i < 5; ++i) {
        json::Array around;
        around.push_back(deep);
        deep = around;
    }
    CHECK(values({{"v", deep}}).has_value());
    json::Array deeper;
    deeper.push_back(deep);
    CHECK(!values({{"v", deeper}}));
    CHECK(!values({{"v", 1.0}, {"v", 2.0}}));
    CHECK(!wire::event(eventWith("a", [](wire::Event &e) { e.uuid = std::string(65, 'u'); })));
    CHECK(!wire::event(eventWith("a", [](wire::Event &e) { e.sceneUuid = std::string(65, 'u'); })));
    CHECK(!wire::event(eventWith("a", [](wire::Event &e) { e.collection = std::string(65, 'u'); })));
    CHECK(!wire::event(eventWith("a", [](wire::Event &e) { e.fromUuid = std::string(65, 'u'); })));
    CHECK(!wire::event(eventWith("a", [](wire::Event &e) { e.cause = std::string(65, 'u'); })));
    CHECK(!wire::event(eventWith("", [](wire::Event &) {})));
}

TEST(names_are_cleaned) {
    CHECK(wire::cleanName("").empty());
    CHECK(wire::cleanName("a\xFF"
                          "b\xE2\x80") == "a\xEF\xBF\xBD"
                                          "b\xEF\xBF\xBD\xEF\xBF\xBD");
    CHECK(wire::cleanName(std::string("a\0\t\n\x7F\xC2\x85"
                                      "b",
                                      8)) == "ab");
    CHECK(wire::cleanName("a\xE2\x80\xAE\xE2\x80\x8E\xD8\x9C\xE2\x81\xA6"
                          "b") == "ab");
    CHECK(wire::cleanName("a\xE2\x80\xA8\xE2\x80\xA9"
                          "b") == "ab");                                     // U+2028 and U+2029
    CHECK(wire::cleanName("\xE2\x80\xA7\xE2\x80\xAF") == "\xE2\x80\xA7\xE2\x80\xAF"); // their neighbors stay
    CHECK(wire::cleanName("<b>\xE6\x97\xA5</b>") == "<b>\xE6\x97\xA5</b>");
    CHECK(wire::cleanName(std::string(201, 'a')) == std::string(200, 'a'));
    CHECK(wire::cleanName(repeat(kPad, 201)) == repeat(kPad, 200));
    CHECK(wire::cleanName(std::string(199, 'a') + kPad + kPad) == std::string(199, 'a') + kPad);
    const std::string family = "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"; // a ZWJ is kept, and may be cut before
    CHECK(wire::cleanName(family) == family);
    CHECK(wire::cleanName(std::string(199, 'a') + family) == std::string(199, 'a') + family.substr(0, 4));
    CHECK(wire::cleanName(std::string(300, '\xFF')) == repeat("\xEF\xBF\xBD", 200));
}

// Run under the sanitizers this is a small fuzzer. The seed is fixed, so a
// failure happens again.
TEST(mutated_fixtures_never_break_the_reader) {
    std::mt19937 random(812);
    const auto pick = [&](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
    const std::string seeds[] = {"\"", "{",    "}",     "[", "]",        ":",   ",", "\\u", "\\ud83d",
                                 "null", "1e999", "-", "\xF0\x9F", "\xC0"};
    const auto all = fixtures();
    std::size_t commands = 0;
    for (int round = 0; round < 3000; ++round) {
        for (const auto &[name, original] : all) {
            std::string s = original;
            for (std::size_t k = pick(6) + 1; k > 0 && !s.empty(); --k) {
                const std::size_t at = pick(s.size());
                switch (pick(5)) {
                case 0: s[at] = static_cast<char>(static_cast<unsigned char>(pick(256))); break;
                case 1: s.erase(at, pick(8) + 1); break;
                case 2: s.insert(at, seeds[pick(std::size(seeds))]); break;
                case 3: s.resize(at); break;
                default: s.insert(at, s.substr(pick(s.size()), pick(40))); break;
                }
            }
            const auto in = wire::parse(s);
            if (!in) continue;
            CHECK(json::validUtf8(s));
            if (in->type != wire::Incoming::Type::Command) continue;
            ++commands;
            CHECK(!in->id.empty() && !in->command.op.empty() && in->command.ttlMs >= 1 && in->command.ttlMs <= 3000);
            CHECK(json::validUtf8(in->id) && json::validUtf8(in->command.flow));
            const auto answer = wire::result(in->id, std::nullopt);
            CHECK(answer && wire::parse(*answer).has_value());
        }
    }
    CHECK(commands > 0);
}

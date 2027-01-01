// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/wire.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <utility>

namespace charmy::wire {

namespace {

constexpr json::Limits kLimits{kMaxFrame, kMaxDepth};

// decode gives the code point of the well-formed sequence s.
char32_t decode(std::string_view s) {
    const auto lead = static_cast<unsigned char>(s[0]);
    if (s.size() == 1) return lead;
    char32_t cp = lead & (0xFFu >> (s.size() + 1));
    for (const char c : s.substr(1)) cp = cp << 6 | (static_cast<unsigned char>(c) & 0x3Fu);
    return cp;
}

// hidden matches what cleanName in wire.go takes out.
bool hidden(char32_t c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x200E || c == 0x200F || c == 0x061C ||
           (c >= 0x2028 && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
}

// unseen matches Unicode's spaces, its code points that are ignored by default,
// and the fillers and the blank pattern that have no ink.
bool unseen(char32_t c) {
    struct Range {
        char32_t first, last;
    };
    static constexpr Range ranges[] = {
        {0x20, 0x20},     {0xA0, 0xA0},     {0xAD, 0xAD},     {0x34F, 0x34F},     {0x61C, 0x61C},     {0x115F, 0x1160},
        {0x1680, 0x1680}, {0x17B4, 0x17B5}, {0x180B, 0x180F}, {0x2000, 0x200F},   {0x2028, 0x202F},   {0x205F, 0x206F},
        {0x2800, 0x2800}, {0x3000, 0x3000}, {0x3164, 0x3164}, {0xFE00, 0xFE0F},   {0xFEFF, 0xFEFF},   {0xFFA0, 0xFFA0},
        {0xFFF0, 0xFFFB}, {0x1BCA0, 0x1BCA3}, {0x1D159, 0x1D159}, {0x1D173, 0x1D17A}, {0xE0000, 0xE0FFF},
    };
    return std::any_of(std::begin(ranges), std::end(ranges), [c](const Range &r) { return c >= r.first && c <= r.last; });
}

void add(json::Object &o, const char *key, std::string value) {
    if (!value.empty()) o.push_back({key, std::move(value)});
}

std::string frame(const char *type, json::Object body) {
    json::Object root;
    root.push_back({"type", type});
    if (!body.empty()) root.push_back({type, std::move(body)});
    return json::write(root);
}

// optionalString reads a field that may be absent, and is a string when not.
bool optionalString(const json::Value &from, std::string_view key, std::string &out) {
    const json::Value *v = from.find(key);
    if (!v) return true;
    const std::string *s = v->string();
    if (s) out = *s;
    return s != nullptr;
}

bool readCommand(const json::Value &body, Command &out) {
    if (!body.object()) return false;
    if (!optionalString(body, "op", out.op) || !usableId(out.op)) return false;
    if (!optionalString(body, "flow", out.flow)) return false;
    out.flow = cleanName(out.flow);
    if (const json::Value *ttl = body.find("ttl_ms")) {
        const auto ms = ttl->integer();
        if (!ms) return false;
        out.ttlMs = *ms == 0 ? kMaxTtlMs : std::clamp(*ms, std::int64_t{1}, kMaxTtlMs);
    }
    if (const json::Value *args = body.find("args")) {
        if (!args->object()) return false;
        out.args = *args->object();
    }
    return true;
}

} // namespace

std::string_view codeKey(Code c) {
    switch (c) {
    case Code::NotAllowed: return "not_allowed";
    case Code::Paused: return "paused";
    case Code::NotFound: return "not_found";
    case Code::WrongCollection: return "wrong_collection";
    case Code::Unsupported: return "unsupported";
    case Code::BadValue: return "bad_value";
    case Code::Expired: return "expired";
    case Code::Failed: return "failed";
    }
    return "failed";
}

std::string cleanName(std::string_view s) {
    std::string out;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < s.size() && kept < kMaxName;) {
        const std::size_t n = json::utf8Length(s, i);
        if (n == 0) {
            out += "\xEF\xBF\xBD";
            ++kept;
            ++i;
            continue;
        }
        if (!hidden(decode(s.substr(i, n)))) {
            out += s.substr(i, n);
            ++kept;
        }
        i += n;
    }
    return out;
}

bool blank(std::string_view name) {
    for (std::size_t i = 0; i < name.size();) {
        const std::size_t n = json::utf8Length(name, i);
        if (n == 0 || !unseen(decode(name.substr(i, n)))) return false;
        i += n;
    }
    return true;
}

bool usableId(std::string_view s) {
    if (s.empty() || s.size() > kMaxId * 4 || !json::validUtf8(s)) return false;
    const auto starts = std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; });
    return static_cast<std::size_t>(starts) <= kMaxId;
}

std::string hello(const Hello &h) {
    json::Object body;
    body.push_back({"version", std::int64_t{kVersion}});
    add(body, "plugin", cleanName(h.plugin));
    add(body, "obs", cleanName(h.obs));
    if (usableId(h.instance)) add(body, "instance", h.instance);
    json::Array supports;
    for (const std::string &s : h.supports)
        if (supports.size() < kMaxSupports && usableId(s)) supports.emplace_back(s);
    if (!supports.empty()) body.push_back({"supports", std::move(supports)});
    body.push_back({"paused", h.paused});
    return frame("hello", std::move(body));
}

std::string paused() { return frame("paused", {}); }

std::string pong() { return frame("pong", {}); }

std::optional<std::string> result(const std::string &id, std::optional<Code> code) {
    if (!usableId(id)) return std::nullopt;
    json::Object body;
    body.push_back({"ok", !code});
    if (code) body.push_back({"code", std::string(codeKey(*code))});
    json::Object root;
    root.push_back({"type", "result"});
    root.push_back({"id", id});
    root.push_back({"result", std::move(body)});
    return json::write(root);
}

std::optional<std::string> event(const Event &e) {
    if (!usableId(e.kind)) return std::nullopt;
    for (const std::string *id : {&e.collection, &e.uuid, &e.sceneUuid, &e.fromUuid, &e.cause})
        if (!id->empty() && !usableId(*id)) return std::nullopt;
    json::Object body;
    add(body, "kind", e.kind);
    add(body, "collection", e.collection);
    add(body, "uuid", e.uuid);
    add(body, "scene_uuid", e.sceneUuid);
    add(body, "from_uuid", e.fromUuid);
    add(body, "cause", e.cause);
    constexpr std::uint64_t most = std::numeric_limits<std::int64_t>::max();
    if (e.seq > 0) body.push_back({"seq", static_cast<std::int64_t>(std::min(e.seq, most))});
    if (!e.values.empty()) body.push_back({"values", e.values});
    std::string text = frame("event", std::move(body));
    if (!json::parse(text, kLimits).error.empty()) return std::nullopt;
    return text;
}

std::optional<Incoming> parse(std::string_view frame) {
    const json::ParseResult parsed = json::parse(frame, kLimits);
    const json::Value &root = parsed.value;
    if (!parsed.error.empty() || !root.object()) return std::nullopt;
    Incoming in;
    std::string type, id;
    if (!optionalString(root, "type", type) || type.empty()) return std::nullopt;
    if (!optionalString(root, "id", id)) return std::nullopt;
    if (type == "ping") {
        in.type = Incoming::Type::Ping;
    } else if (type == "command") {
        in.type = Incoming::Type::Command;
        const json::Value *body = root.find("command");
        if (!body || !usableId(id) || !readCommand(*body, in.command)) return std::nullopt;
        in.id = std::move(id);
    }
    return in;
}

} // namespace charmy::wire

// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/activity.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace charmy {

namespace {

std::string shown(std::string_view name) {
    std::string out = wire::cleanName(name);
    if (wire::blank(out)) out.clear();
    return out;
}

} // namespace

void Activity::add(Entry entry) {
    entry.flow = shown(entry.flow);
    entry.name = shown(entry.name);
    entries_.push_front(std::move(entry));
    if (entries_.size() > kMost) entries_.pop_back();
    ++added_;
}

Activity::Update Activity::since(std::uint64_t seen) const {
    const auto held = [](std::uint64_t n) { return static_cast<std::size_t>(std::min<std::uint64_t>(n, kMost)); };
    const std::size_t fresh = held(added_ - seen);
    return {held(seen) + fresh - entries_.size(), fresh};
}

std::string inQuotes(std::string_view name) {
    // U+0022, U+02BA, U+02DD, U+02EE, U+201C to U+201F, U+2033, U+275D, U+275E,
    // U+301D to U+301F, and U+FF02, in UTF-8.
    static constexpr std::string_view marks[] = {
        "\"",           "\xCA\xBA",     "\xCB\x9D",     "\xCB\xAE",     "\xE2\x80\x9C", "\xE2\x80\x9D", "\xE2\x80\x9E", "\xE2\x80\x9F",
        "\xE2\x80\xB3", "\xE2\x9D\x9D", "\xE2\x9D\x9E", "\xE3\x80\x9D", "\xE3\x80\x9E", "\xE3\x80\x9F", "\xEF\xBC\x82",
    };
    std::string out = "\"";
    while (!name.empty()) {
        const auto mark = std::find_if(std::begin(marks), std::end(marks), [&](std::string_view m) { return name.starts_with(m); });
        const bool found = mark != std::end(marks);
        out += found ? '\'' : name.front();
        name.remove_prefix(found ? mark->size() : 1);
    }
    return out + '"';
}

std::string_view resultKey(const Activity::Entry &entry) {
    if (entry.unsure) return "unsure";
    return entry.result ? wire::codeKey(*entry.result) : "ok";
}

std::string_view operationLabelKey(Operation op) {
    const std::string_view known = key(op);
    return known.empty() ? "unknown" : known;
}

} // namespace charmy

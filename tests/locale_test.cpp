// SPDX-License-Identifier: GPL-2.0-or-later
// The window's words: every key in the code has text, and every row is named
// as CharmCrafterLite's web-next/src/lib/obs.ts names it, and every operation as
// obsstep.ts does.
#include "core/activity.h"
#include "core/permissions.h"
#include "tests/check.h"

#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <utility>

using namespace charmy;

static std::string slurp(const std::string &path) {
    std::ifstream in(std::string(CHARMY_SOURCE) + path, std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

static std::map<std::string, std::string> texts() {
    std::map<std::string, std::string> out;
    const std::string file = slurp("/data/locale/en-US.ini");
    // By hand, since some libraries' std::regex runs out of stack on a long line.
    const auto split = [](const std::string &text) -> std::optional<std::pair<std::string, std::string>> {
        const std::size_t is = text.find("=\"");
        if (is == 0 || is == std::string::npos || text.back() != '"' || text.size() < is + 3) return std::nullopt;
        for (const char c : text.substr(0, is))
            if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') && c != '_' && c != '.') return std::nullopt;
        const std::string value = text.substr(is + 2, text.size() - is - 3);
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (value[i] == '"') return std::nullopt;
            if (value[i] == '\\' && (++i == value.size() || (value[i] != '"' && value[i] != 'n'))) return std::nullopt;
        }
        return std::pair{text.substr(0, is), value};
    };
    std::size_t begin = 0;
    while (begin < file.size()) {
        const std::size_t end = file.find('\n', begin);
        const std::string text = file.substr(begin, end - begin);
        begin = end == std::string::npos ? file.size() : end + 1;
        if (text.empty()) continue;
        const auto pair = split(text);
        CHECK(pair);
        if (pair) CHECK(out.insert(*pair).second);
    }
    return out;
}

// Copied from obs.ts.
static const std::map<std::string, std::string> kRows{
    {"see_scenes", "Scene names and scene changes"},
    {"see_sources", "Source names, show or hide, order, position, and size"},
    {"see_audio", "Mute and volume"},
    {"see_text", "Text contents"},
    {"see_filters", "Filters on or off"},
    {"see_media", "Media state"},
    {"see_outputs", "Streaming, recording, replay buffer, virtual camera, and studio mode"},
    {"switch_scenes", "Switch scenes"},
    {"show", "Show or hide"},
    {"text", "Text"},
    {"transform", "Position, size, rotation, and opacity"},
    {"order", "Order in scene"},
    {"lock", "Lock"},
    {"audio", "Mute and volume"},
    {"filters", "Filters on or off"},
    {"media", "Media play, pause, stop, and restart"},
    {"refresh", "Refresh a browser source"},
    {"studio", "Studio mode"},
    {"record", "Recording, pause, and chapter"},
    {"replay", "Replay buffer and saving a replay"},
    {"virtualcam", "Virtual camera"},
    {"stream_start", "Start streaming"},
    {"stream_stop", "Stop streaming"},
};

// Copied from obsstep.ts.
static const std::map<std::string, std::string> kOps{
    {"scene", "Switch to a scene"},
    {"preview", "Put a scene in the preview (studio mode)"},
    {"transition", "Switch to what is in the preview (studio mode)"},
    {"show", "Show a source"},
    {"hide", "Hide a source"},
    {"show_toggle", "Show a source, or hide it when it is showing"},
    {"text", "Change the text of a source"},
    {"opacity", "Set the opacity of a source (how solid it looks)"},
    {"position", "Move a source"},
    {"scale", "Set the size of a source"},
    {"rotate", "Turn a source to an angle"},
    {"order_top", "Put a source in front of all others"},
    {"order_bottom", "Put a source behind all others"},
    {"order_up", "Move a source up one place"},
    {"order_down", "Move a source down one place"},
    {"order_above", "Put a source just above another"},
    {"order_below", "Put a source just below another"},
    {"lock", "Lock a source in place"},
    {"unlock", "Unlock a source"},
    {"mute", "Mute a source"},
    {"unmute", "Unmute a source"},
    {"mute_toggle", "Mute a source, or unmute it when it is muted"},
    {"volume", "Set the volume of a source"},
    {"filter_on", "Turn on a filter"},
    {"filter_off", "Turn off a filter"},
    {"filter_toggle", "Turn a filter on, or off when it is on"},
    {"media_play", "Play media"},
    {"media_pause", "Pause media"},
    {"media_stop", "Stop media"},
    {"media_restart", "Restart media"},
    {"refresh", "Refresh a browser source"},
    {"studio_on", "Turn on studio mode"},
    {"studio_off", "Turn off studio mode"},
    {"record_start", "Start recording"},
    {"record_stop", "Stop recording"},
    {"record_pause", "Pause recording"},
    {"record_resume", "Resume recording"},
    {"record_chapter", "Add a chapter to the recording"},
    {"replay_start", "Start the replay buffer"},
    {"replay_stop", "Stop the replay buffer"},
    {"replay_save", "Save a replay"},
    {"virtualcam_on", "Turn on the virtual camera"},
    {"virtualcam_off", "Turn off the virtual camera"},
    {"stream_start", "Start streaming"},
    {"stream_stop", "Stop streaming"},
};

static std::set<std::string> results() {
    std::set<std::string> out;
    Activity::Entry e;
    out.emplace(resultKey(e));
    for (int i = 0; i <= static_cast<int>(wire::Code::Failed); ++i) {
        e.result = static_cast<wire::Code>(i);
        out.emplace(resultKey(e));
    }
    e.unsure = true;
    out.emplace(resultKey(e));
    return out;
}

TEST(operations_are_named_as_the_page_names_them) {
    const auto all = texts();
    CHECK(kOps.size() == kOperationCount);
    for (std::size_t i = 0; i < kOperationCount; ++i) {
        const std::string k(operationLabelKey(static_cast<Operation>(i)));
        const auto op = kOps.find(k);
        const auto text = all.find("Op." + k);
        CHECK(op != kOps.end() && text != all.end() && op->second == text->second);
    }
    CHECK(all.contains("Op." + std::string(operationLabelKey(Operation::Count))));
}

TEST(a_result_is_a_sentence) {
    const auto all = texts();
    CHECK(results().size() == 10);
    for (const std::string &k : results()) {
        const std::string text = all.contains("Result." + k) ? all.at("Result." + k) : std::string();
        CHECK(text.size() > 10 && text.back() == '.' && text.find('_') == std::string::npos);
    }
}

// A screen reader says a bar, and a name may hold one.
TEST(an_activity_line_is_sentences) {
    const auto all = texts();
    for (const char *k : {"Activity.Line", "Activity.Named", "Activity.Flow"}) CHECK(all.at(k).find('|') == std::string::npos);
    CHECK(all.at("Activity.Line") == "%1. %2. %3. %4");
}

TEST(rows_are_named_as_the_page_names_them) {
    const auto all = texts();
    CHECK(kRows.size() == kRowCount);
    for (std::size_t i = 0; i < kRowCount; ++i) {
        const std::string k(key(static_cast<Row>(i)));
        const auto row = kRows.find(k);
        const auto text = all.find("Row." + k);
        CHECK(row != kRows.end() && text != all.end() && row->second == text->second);
    }
    CHECK(all.at("See") == "See" && all.at("Change") == "Change" && all.at("Charmy") == "Charmy");
    CHECK(all.at("Choice.Off") == "Off" && all.at("Choice.Chosen") == "Only chosen" && all.at("Choice.All") == "Everything");
}

TEST(every_key_is_used_and_has_text) {
    const auto all = texts();
    std::set<std::string> used{"Warning.stream_start", "Warning.stream_stop"};
    for (const auto &[k, v] : kRows) {
        used.insert("Row." + k);
        if (k.starts_with("see_")) used.insert("Help." + k); // each See row says what is sent
    }
    for (const auto &[k, v] : kOps) used.insert("Op." + k);
    used.insert("Op." + std::string(operationLabelKey(Operation::Count)));
    for (const std::string &k : results()) used.insert("Result." + k);
    const std::string code = slurp("/plugin/window.cpp") + slurp("/plugin/controller.cpp") + slurp("/plugin/plugin-main.cpp");
    const std::regex quoted(R"re("([A-Z][A-Za-z]*(\.[A-Za-z_]+)?)")re");
    for (std::sregex_iterator at(code.begin(), code.end(), quoted), end; at != end; ++at) used.insert((*at)[1]);
    for (const auto &[k, v] : all) {
        CHECK(!v.empty());
        if (!used.contains(k)) std::fprintf(stderr, "not used: %s\n", k.c_str());
        CHECK(used.contains(k));
    }
    const std::set<std::string> other{"Hotkeys", "Emmaly"};
    for (const std::string &k : used) {
        if (other.contains(k)) continue;
        if (!all.contains(k)) std::fprintf(stderr, "no text: %s\n", k.c_str());
        CHECK(all.contains(k));
    }
}

TEST(no_text_has_a_dash_longer_than_a_hyphen) {
    for (const auto &[k, v] : texts()) CHECK(v.find("\xE2\x80\x93") == std::string::npos && v.find("\xE2\x80\x94") == std::string::npos);
}

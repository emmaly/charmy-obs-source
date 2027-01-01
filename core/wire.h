// SPDX-License-Identifier: GPL-2.0-or-later
// Wire v1, one JSON text frame for each message. The authority is
// CharmCrafterLite's obsbridge/wire.go: a change is made there first, and then
// copied here with testdata/wire. The report frame is in report.h.
#pragma once

#include "core/json.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace charmy::wire {

inline constexpr int kVersion = 1;

// Limits of wire v1. Characters are code points.
inline constexpr std::size_t kMaxFrame = std::size_t{256} * 1024; // bytes in one frame
inline constexpr std::size_t kMaxDepth = 8;                       // JSON nesting
inline constexpr std::size_t kMaxItems = 500;                     // reported items
inline constexpr std::size_t kMaxName = 200;                      // characters in any name
inline constexpr std::size_t kMaxId = 64;                         // characters in any ID or UUID
inline constexpr std::size_t kMaxTransitions = 200;
inline constexpr std::size_t kMaxPlaces = 200; // scenes that hold one item
inline constexpr std::size_t kMaxFilters = 50; // filters on one item
inline constexpr std::size_t kMaxDropped = 1'000'000;
inline constexpr std::size_t kMaxSupports = 200; // as obsbridge/hub.go keeps
inline constexpr std::int64_t kMaxTtlMs = 3000; // CommandTTL in obsbridge/ops.go

// cleanName takes out control characters, line and paragraph separators, and
// the bidirectional controls that make a name read in another order, makes each byte that is not UTF-8 U+FFFD,
// and cuts at 200 characters. The server does the same to what it keeps.
std::string cleanName(std::string_view s);

// blank holds for a cleaned name with nothing in it that can be seen.
bool blank(std::string_view name);

// usableId holds for valid UTF-8 of 1 to 64 characters.
bool usableId(std::string_view s);

// Hello says who connected and what this build can do. The instance is made
// once for each OBS process.
struct Hello {
    std::string plugin;
    std::string obs;
    std::string instance;
    std::vector<std::string> supports; // step and event names
    bool paused = false;
};

// Event is one change. The cause is empty, or the ID of the command that made
// it. tellable (core/event.h) makes the ones that are sent.
struct Event {
    std::string kind;
    std::string collection; // an ID, and empty for an output's
    std::string uuid;
    std::string sceneUuid;
    std::string fromUuid; // scene_changed only
    std::string cause;
    std::uint64_t seq = 0;
    json::Object values;
};

enum class Code { NotAllowed, Paused, NotFound, WrongCollection, Unsupported, BadValue, Expired, Failed };
std::string_view codeKey(Code c); // as the wire has it

// The builders give one frame. Anything empty is left out.
std::string hello(const Hello &h); // an ID past a limit is left out
std::string paused();
std::string pong();
std::optional<std::string> result(const std::string &id, std::optional<Code> code); // no code is ok, nothing for a bad ID
std::optional<std::string> event(const Event &e);                    // nothing when past a limit

struct Command {
    std::string op;
    std::string flow; // cleaned, for the activity list
    std::int64_t ttlMs = kMaxTtlMs; // held to 1 to kMaxTtlMs; 0 or not given is kMaxTtlMs
    json::Object args;
};

// Incoming is one frame from the server. Ignored is any type the plugin does
// not act on, known or not.
struct Incoming {
    enum class Type { Ignored, Ping, Command };
    Type type = Type::Ignored;
    std::string id; // set for a command
    Command command;
};

// parse reads one frame, and returns nothing for one that is not valid wire
// v1: over 256 KiB, nested deeper than 8, not UTF-8, a number that is not
// finite, a key given twice, anything but one JSON object, no type, a field of
// the wrong type, or a command without a usable ID and operation. Fields it
// does not know are ignored, and so is the body of a frame it ignores.
std::optional<Incoming> parse(std::string_view frame);

} // namespace charmy::wire

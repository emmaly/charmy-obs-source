// SPDX-License-Identifier: GPL-2.0-or-later
// The order in which a command is checked and done. Nothing here calls OBS.
#pragma once

#include "core/arrival.h"
#include "core/command.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace charmy {

// built tells whether this version does an operation, and builtOperations is
// the keys of those. Any other is Unsupported, and Hello does not name it.
bool built(Operation op);
std::vector<std::string> builtOperations();

// receive is readCommand for the built operations. It runs on the network
// thread, and permits nothing.
[[nodiscard]] std::variant<Command, wire::Code> receive(const wire::Command &in);

// Queued is a command on its way to the UI thread.
struct Queued {
    std::uint64_t session = 0;
    Command command;
    std::chrono::milliseconds ttl{wire::kMaxTtlMs};
    Came came;
    std::string id;
};

// Look is OBS as it is now, all of it read in one call.
struct Look {
    ResolvedInventory inventory;
    std::string collection; // the plugin's ID for it, or empty
    std::string program;    // a scene's UUID, or empty
    std::string preview;    // empty outside studio mode; the scene itself, and no copy of it
    bool studio = false;
};

// Stage is what run needs of OBS and the plugin.
class Stage {
public:
    virtual ~Stage() = default;
    virtual bool over() const = 0; // OBS is closing, or is between two collections
    virtual bool holds(std::uint64_t session) const = 0;
    virtual std::chrono::nanoseconds asleep() const = 0; // how long the computer has slept
    virtual const Permissions &permissions() const = 0; // live
    virtual std::optional<Look> look() = 0;
    virtual std::optional<wire::Code> act(const Place &place, const std::string &id) = 0; // the ID is the command's

private:
    friend struct Acting;
    bool acting_ = false; // in act, so that OBS's own dialog runs no other command
};

// Outcome has no answer when something went wrong on the way and the command
// may have been done. Otherwise no code is ok, and a code says that nothing was
// done.
struct Outcome {
    bool answered = true;
    std::optional<wire::Code> code;
};

// run does one command, on the UI thread, in one call. Nothing in act comes
// before the gate, and it looks at OBS only when the gate needs that. A command
// that comes inside another's act is Failed, and nothing of it is looked at. It
// throws nothing.
[[nodiscard]] Outcome run(const Queued &queued, Stage &stage, MonotonicTime now) noexcept;

// nameFor is the name of what a command is about, for the window, and empty
// when there is none. The inventory may be null.
std::string nameFor(const Command &command, const ResolvedInventory *inventory);

// orderPosition is where an item goes, in a holder's items without it, to be
// just above or below another. The items are from the bottom to the top. It
// gives nothing when one of the two is not there.
std::optional<int> orderPosition(const std::vector<std::int64_t> &items, std::int64_t item, std::int64_t other, bool above);

} // namespace charmy

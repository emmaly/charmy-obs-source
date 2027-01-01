// SPDX-License-Identifier: GPL-2.0-or-later
// What Charmy did here, for the window. It is kept in memory only.
#pragma once

#include "core/permissions.h"
#include "core/wire.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace charmy {

// Activity holds the last 200 commands. It does not lock: the UI thread owns it.
class Activity {
public:
    static constexpr std::size_t kMost = 200;

    // Entry holds no step's text, value, or ID.
    struct Entry {
        std::chrono::system_clock::time_point time;
        std::string flow;                 // or empty, also for one that cannot be seen
        Operation op = Operation::Count;  // Count is one this version does not know
        std::string name;                 // of the scene or source, or empty
        std::optional<wire::Code> result; // none is ok
        bool unsure = false;              // something went wrong, and it may have been done
    };

    void add(Entry entry); // cleans the names
    const std::deque<Entry> &entries() const { return entries_; } // newest first
    std::uint64_t added() const { return added_; }                // ever

    // Update takes a list from what it showed to the entries: the oldest to
    // drop, then the newest to put on top.
    struct Update {
        std::size_t drop = 0, fresh = 0;
    };
    Update since(std::uint64_t seen) const; // seen is added as it was then

private:
    std::deque<Entry> entries_;
    std::uint64_t added_ = 0;
};

// inQuotes puts a name in double quotes, with any in it made single, so that no
// name looks like more of the line it is in.
std::string inQuotes(std::string_view name);

// The ends of the keys the window has words under.
std::string_view resultKey(const Activity::Entry &entry);
std::string_view operationLabelKey(Operation op);

} // namespace charmy

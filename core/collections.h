// SPDX-License-Identifier: GPL-2.0-or-later
// Which scene collections were renamed or removed, from OBS's events.
#pragma once

#include <set>
#include <string>
#include <vector>

namespace charmy {

// CollectionTracker follows OBS's scene collections by name. The events, in
// OBS 31.1 to 33 (OBSBasic_SceneCollections.cpp), are
//
//   switch or new  CHANGING, CLEANUP, LIST_CHANGED, CHANGED
//   duplicate      CLEANUP, LIST_CHANGED, CHANGED
//   remove         CHANGING, CLEANUP, LIST_CHANGED, CHANGED
//   rename         CLEANUP, LIST_CHANGED, CHANGED, RENAMED
//
// In a rename the old name is gone and the new one is there before RENAMED
// says what it was. So a missing name is only held as missing, and settle,
// called when the event loop has turned (or the next change begins), says it
// was removed. RENAMED follows CHANGED in the same turn.
class CollectionTracker {
public:
    struct Change {
        std::string from;
        std::string to; // "" when removed
        bool operator==(const Change &) const = default;
    };

    // known is the names the permissions hold. Any that OBS does not have at
    // the first settle were removed while the plugin was not running.
    explicit CollectionTracker(std::set<std::string> known = {}) : known_(std::move(known)) {}

    // observed takes what OBS has now. An empty list or current name is OBS
    // unable to say, and is ignored.
    void observed(std::set<std::string> names, std::string current);
    // renamed takes what OBS has at RENAMED, and settles.
    std::vector<Change> renamed(std::set<std::string> names, std::string current);
    std::vector<Change> settle();

    const std::string &current() const { return current_; } // as settled

private:
    std::set<std::string> known_;
    std::string current_;
    bool pending_ = false;
    std::set<std::string> names_; // as observed
    std::string now_;
};

} // namespace charmy

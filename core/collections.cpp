// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/collections.h"

#include <utility>

namespace charmy {

void CollectionTracker::observed(std::set<std::string> names, std::string current) {
    if (names.empty() || current.empty()) return;
    names_ = std::move(names);
    now_ = std::move(current);
    pending_ = true;
}

std::vector<CollectionTracker::Change> CollectionTracker::renamed(std::set<std::string> names, std::string current) {
    observed(std::move(names), std::move(current));
    std::vector<Change> out;
    // OBS renames the current collection, to a name it did not have. Anything
    // else settles as what it looks like.
    if (pending_ && !current_.empty() && !names_.contains(current_) && names_.contains(now_) && !known_.contains(now_)) {
        out.push_back({current_, now_});
        known_.erase(current_);
    }
    for (Change &c : settle()) out.push_back(std::move(c));
    return out;
}

std::vector<CollectionTracker::Change> CollectionTracker::settle() {
    if (!pending_) return {};
    pending_ = false;
    std::vector<Change> out;
    for (const std::string &name : known_)
        if (!names_.contains(name)) out.push_back({name, {}});
    known_ = names_;
    current_ = now_;
    return out;
}

} // namespace charmy

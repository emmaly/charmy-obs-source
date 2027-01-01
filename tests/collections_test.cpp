// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/collections.h"
#include "core/permissions.h"
#include "tests/check.h"

using namespace charmy;
using Change = CollectionTracker::Change;
using Changes = std::vector<Change>;

static CollectionTracker at(std::set<std::string> names, std::string current) {
    CollectionTracker t(names);
    t.observed(std::move(names), std::move(current));
    CHECK(t.settle().empty());
    return t;
}

TEST(a_switch_changes_nothing) {
    CollectionTracker t = at({"A", "B"}, "A");
    t.observed({"A", "B"}, "B");
    t.observed({"A", "B"}, "B");
    CHECK(t.settle().empty());
    CHECK(t.current() == "B");
}

TEST(a_new_or_duplicated_one_is_not_a_rename) {
    CollectionTracker t = at({"A"}, "A");
    t.observed({"A", "A 2"}, "A 2");
    CHECK(t.settle().empty());
    CHECK(t.current() == "A 2");
}

TEST(a_removed_one_is_removed) {
    CollectionTracker t = at({"A", "B"}, "B");
    t.observed({"A"}, "A");
    CHECK(t.settle() == Changes{{"B", ""}});
    CHECK(t.settle().empty());
}

TEST(one_removed_that_is_not_current) {
    CollectionTracker t = at({"A", "B"}, "A");
    t.observed({"A"}, "A");
    CHECK(t.settle() == Changes{{"B", ""}});
}

TEST(a_rename_keeps) {
    CollectionTracker t = at({"A", "B"}, "A");
    t.observed({"B", "C"}, "C"); // LIST_CHANGED
    t.observed({"B", "C"}, "C"); // CHANGED
    CHECK(t.renamed({"B", "C"}, "C") == Changes{{"A", "C"}});
    CHECK(t.settle().empty());
    CHECK(t.current() == "C");
}

TEST(a_rename_after_a_switch) {
    CollectionTracker t = at({"A", "B"}, "A");
    t.observed({"A", "B"}, "B");
    CHECK(t.settle().empty()); // at the next CLEANUP
    t.observed({"A", "C"}, "C");
    CHECK(t.renamed({"A", "C"}, "C") == Changes{{"B", "C"}});
}

TEST(an_import_seen_at_a_removal_is_not_a_rename) {
    CollectionTracker t = at({"A", "Z"}, "Z");
    t.observed({"A", "Imported"}, "A");
    CHECK(t.settle() == Changes{{"Z", ""}});
    CollectionTracker u = at({"M"}, "M");
    u.observed({"Imported"}, "Imported"); // the shape of a rename, with no RENAMED
    CHECK(u.settle() == Changes{{"M", ""}});
}

TEST(a_rename_that_is_not_one_settles_as_it_looks) {
    CollectionTracker t = at({"A", "B"}, "A");
    CHECK(t.renamed({"A", "B"}, "B").empty());
    CHECK(t.renamed({"A"}, "A") == Changes{{"B", ""}});
}

TEST(a_rename_before_the_first_settle_renames_nothing) {
    CollectionTracker t({"A"});
    CHECK(t.renamed({"B"}, "B") == Changes{{"A", ""}});
}

TEST(removed_while_not_running) {
    CollectionTracker t({"A", "Gone"});
    t.observed({"A", "New"}, "A");
    CHECK(t.settle() == Changes{{"Gone", ""}});
}

TEST(obs_unable_to_say_removes_nothing) {
    CollectionTracker t = at({"A", "B"}, "A");
    t.observed({}, "A");
    t.observed({"A"}, "");
    CHECK(t.settle().empty());
    CHECK(t.renamed({}, "").empty());
    CHECK(t.current() == "A");
}

// What the permissions make of it.
TEST(grants_follow_a_rename_and_not_a_duplicate_or_a_removal) {
    Permissions p;
    p.bindChannel("https://ch.army", "42");
    const std::string a = p.collectionId("A");
    CHECK(p.set(a, Row::Show, Choice::All));
    CollectionTracker t = at({"A"}, "A");
    const auto apply = [&](const Changes &changes) {
        for (const Change &c : changes) {
            if (c.to.empty()) p.collectionRemoved(c.from);
            else p.collectionRenamed(c.from, c.to);
        }
    };
    t.observed({"B"}, "B");
    apply(t.renamed({"B"}, "B"));
    CHECK(p.collectionId("B") == a);
    t.observed({"B", "B copy"}, "B copy");
    apply(t.settle());
    CHECK(p.choice(p.collectionId("B copy"), Row::Show) == Choice::Off);
    CHECK(p.choice(a, Row::Show) == Choice::All);
    t.observed({"B copy"}, "B copy");
    apply(t.settle());
    CHECK(p.collectionId("B") != a);
}

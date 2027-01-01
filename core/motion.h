// SPDX-License-Identifier: GPL-2.0-or-later
// Moving, scaling, rotating, opacity, and volume, at once or over time, and
// what stops what is moving. Nothing here calls OBS.
#pragma once

#include "core/animate.h"
#include "core/run.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace charmy {

// Change is one value to set, and how far that is from the one before.
struct Change {
    Property property;
    double value, step;
};

// kMostExtent is as wide or tall as a command may make what OBS draws into a
// texture of its own: a group, and a source with a filter.
inline constexpr double kMostExtent = 8192;

// Box is where a group's child is. Its size is before the scale, and it is
// turned about its place, which is at its left or top (-1), its middle (0), or
// its right or bottom (1).
struct Box {
    double x = 0, y = 0;
    double width = 0, height = 0;
    double scaleX = 1, scaleY = 1;
    double rotation = 0; // in degrees
    int alignX = -1, alignY = -1;
};

// changed is a child's box after changes of its place, scale, or rotation.
Box changed(Box box, const std::vector<Change> &changes);

// groupHolds tells whether a group of these, from edge to edge, is within
// kMostExtent both ways, or, where it was more already, no bigger than before.
// With a number that is not finite it is not.
bool groupHolds(const std::vector<Box> &children, const std::vector<Box> &before = {});

// groupTakes tells whether a group's child may be changed so. It is asked when a
// command starts, and at each tick of the group as it is then.
bool groupTakes(const std::vector<Box> &group, std::size_t child, const std::vector<Change> &changes);

// Readings is what a place's command is about, as OBS has it now. The rest is
// not read.
struct Readings {
    double x = 0, y = 0;
    double scaleX = 1, scaleY = 1;
    bool grouped = false; // the item is in a group
    bool bounds = false;  // the item has a bounding box, which sets its size
    double rotation = 0;
    double volume = 1;    // the multiplier
    double opacity = 100; // of what can be seen: 100 without the filter, or with it off
    double width = 0, height = 0; // of the source, for an opacity
    std::vector<Box> group;       // every child's, the item's own too, for an item in a group
    std::size_t child = 0;        // the item's, in group
};

// movesFor gives where a command takes each of its properties, and from where.
// Every number is one a float can hold.
//
// - "by" counts from the reading.
// - A scale keeps an item that is mirrored so.
// - A place, scale, or rotation that makes a group too big, or bigger when it is
//   already, is BadValue, and so is the opacity of a source that is too big.
// - A scale with a bounding box is BadValue, and "by" from a reading that is
//   not finite is Failed. Anything else leaves such a reading at once.
[[nodiscard]] std::variant<std::vector<Animator::Move>, wire::Code> movesFor(const Command &command, const Readings &now);

// positionAfter is where an item goes on one axis. OBS moves all of a group's
// children whenever the group's edge moves, so that the edge is at 0. A place in
// a group thus means something else from one frame to the next, and the step is
// counted from where the child is now.
double positionAfter(double now, const Change &change, bool grouped);

// Motion does the operations that may take time. What it holds is never saved,
// and each tick clears it again. It does not lock: the UI thread owns it.
class Motion {
public:
    using Values = std::vector<Change>;

    // World is what it needs of OBS and the plugin.
    class World {
    public:
        virtual ~World() = default;
        virtual bool over() const = 0;                       // OBS is closing, or is between two collections
        virtual const Permissions &permissions() const = 0;  // live
        virtual std::uint64_t generation() const = 0;        // another one, once a look may be out of date
        virtual std::optional<Look> look() = 0;
        virtual std::variant<Readings, wire::Code> read(const Place &place) = 0; // changes nothing
        virtual std::optional<wire::Code> prepare(const Place &place) = 0;       // makes it able to be set
        // set is false when it cannot be, any more. The ID is that of the one
        // command whose values they are.
        virtual bool set(const Place &place, const Values &values, const std::string &id) = 0;
    };

    enum class Event { Dropped, Refused, Disconnected, Linked, ServerChanged, Cleanup, Exit };

    // act does a place's command, or starts it. One that is refused has changed
    // nothing but what was moving the same property, and that only when OBS
    // could not do it. One that takes no time is done when this returns, and
    // what was moving the property has ended, so no tick sets it again, and not
    // the rest of one that is running.
    [[nodiscard]] std::optional<wire::Code> act(World &world, const Place &place, MonotonicTime now, const std::string &id);

    // tick sets what moves. It looks again only when the last look may be out of
    // date, and reads the permissions every time. While OBS is closing it sets
    // nothing, and goes on if OBS stays open. What it cannot check, it stops.
    void tick(World &world, MonotonicTime now) noexcept;

    // narrowed is for every change of the permissions, pausing too, and before
    // anything else is done about it. Inside a tick, the tick goes on with what
    // is still allowed.
    void narrowed(World &world) noexcept;

    // event ends everything, but for a dropped connection, which ends nothing.
    void event(Event event) noexcept;

    bool moving() const { return !animator_.empty(); }

private:
    void clear() noexcept;
    void drop(const Place &place, Property property); // what waits in rest_
    bool current(World &world); // look_ is, or could not be

    Animator animator_;
    std::optional<Look> look_; // while something moves
    std::uint64_t generation_ = 0;
    std::vector<Animator::Value> rest_; // of the tick that is running, still to be set
};

} // namespace charmy

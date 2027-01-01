// SPDX-License-Identifier: GPL-2.0-or-later
// Values that move over time, and how a volume maps to OBS's fader. Nothing
// here calls OBS. The time is passed in, and comes from a steady clock.
#pragma once

#include "core/coalesce.h"
#include "core/command.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace charmy {

// A volume is the multiplier OBS takes. Its fader is the cube root, with the
// top, 1, at 0 dB.
double volumeFromPercent(double percent); // of the fader
double volumeFromDb(double db);
double percentFromVolume(double volume); // of the fader, from 0 to 100

// Property is one number an operation moves. Opacity and Volume are a source's,
// and the rest are one item's.
enum class Property { Opacity, Volume, X, Y, ScaleX, ScaleY, Rotation };

// Live is what a command is checked against. The caller makes one for each
// call, from the values as they are then.
struct Live {
    const Permissions &permissions;
    const ResolvedInventory &inventory;
    const std::string &activeCollection;
};

// Animator holds what is moving. Nothing it holds may act by itself: it keeps
// the command of each animation, and clears and places it again, with the live
// values it is given, before a tick gives a value. It does not lock: the UI
// thread owns it.
class Animator {
public:
    static constexpr std::size_t kMost = 64;

    struct Move {
        Property property;
        double from, to;
        bool here = false; // from holds also when it replaces an older one
    };
    struct Value {
        Place place; // cleared and found in this tick
        Property property;
        double value;
        double step; // from the value before, or from where it started
        std::string id; // of the command that started it
    };

    // start moves what the place's command is about. It is linear, and a volume
    // moves along the fader, held to its top until it gets there. A newer
    // animation of the same property, of the same source or item, replaces the
    // older one, from the value that one last gave. With no time to take, or
    // less, the next tick gives the target.
    //
    // It is Failed, and nothing is changed, for one too many, a number that is
    // not finite, no moves, two moves of one property, or a property that is
    // not the operation's, so no row lets through another's change. The place
    // is the one just cleared, and the ID is its command's.
    [[nodiscard]] std::optional<wire::Code> start(const Place &place, const std::vector<Move> &moves, std::chrono::milliseconds over,
                                                  MonotonicTime now, const std::string &id);

    // tick gives the values to set, and drops what live refuses, and what is
    // about a source that has been renamed since it started. The last one of
    // each animation is exactly its target, except a grouped item's position,
    // which moves by steps.
    [[nodiscard]] std::vector<Value> tick(MonotonicTime now, const Live &live);

    // stopRefused drops what live refuses, when the streamer allows less.
    void stopRefused(const Live &live);
    void clear() { held_.clear(); }

    // stop drops what the place's operation moves there, or one property of it.
    void stop(const Place &place);
    void stop(const Place &place, Property property);

    bool empty() const { return held_.empty(); }
    std::size_t size() const { return held_.size(); }

private:
    using Key = std::tuple<Property, std::string, std::int64_t>; // and the source, or the holder and item

    struct Animation {
        Key key;
        Command command; // with the holder and item its place had
        std::string name; // the source's, which a rename ends it by
        double from, to, last;
        std::chrono::milliseconds over;
        MonotonicTime start;
        std::string id;
    };

    static Key keyOf(const Place &place, Property property);
    static std::optional<Place> check(const Animation &a, const Live &live);
    static double valueAt(const Animation &a, MonotonicTime now);

    std::vector<Animation> held_;
};

} // namespace charmy

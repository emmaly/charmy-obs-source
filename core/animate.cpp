// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/animate.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace charmy {

namespace {

double cube(double position) { return position * position * position; }

// fader is where a volume is on the fader, from 0 to 1.
double fader(double volume) { return std::cbrt(std::clamp(volume, 0.0, 1.0)); }

// moves tells whether the operation is about the property.
bool moves(Operation op, Property property) {
    switch (property) {
    case Property::Opacity: return op == Operation::Opacity;
    case Property::Volume: return op == Operation::Volume;
    case Property::X:
    case Property::Y: return op == Operation::Position;
    case Property::ScaleX:
    case Property::ScaleY: return op == Operation::Scale;
    case Property::Rotation: return op == Operation::Rotate;
    }
    return false;
}

bool ended(std::chrono::steady_clock::duration elapsed, std::chrono::milliseconds over) {
    // Not the other way around: a long over is too many nanoseconds.
    return std::chrono::floor<std::chrono::milliseconds>(elapsed) >= over;
}

} // namespace

double volumeFromPercent(double percent) { return cube(percent / 100); }
double volumeFromDb(double db) { return std::pow(10, db / 20); }
double percentFromVolume(double volume) { return fader(volume) * 100; }

std::optional<wire::Code> Animator::start(const Place &place, const std::vector<Move> &wanted, std::chrono::milliseconds over,
                                          MonotonicTime now, const std::string &id) {
    if (wanted.empty()) return wire::Code::Failed;
    std::vector<Animation> next = held_;
    for (auto it = wanted.begin(); it != wanted.end(); ++it) {
        const Move &move = *it;
        if (std::any_of(wanted.begin(), it, [&](const Move &m) { return m.property == move.property; })) return wire::Code::Failed;
        if (!moves(place->op, move.property) || !std::isfinite(move.from) || !std::isfinite(move.to)) return wire::Code::Failed;
        Animation a{keyOf(place, move.property), *place, place.name(), move.from, move.to, move.from, over, now, id};
        const auto older = std::find_if(next.begin(), next.end(), [&](const Animation &b) { return b.key == a.key; });
        if (older == next.end()) {
            next.push_back(std::move(a));
            continue;
        }
        if (!move.here) a.from = a.last = older->last;
        *older = std::move(a);
    }
    if (next.size() > kMost) return wire::Code::Failed;
    held_ = std::move(next);
    return std::nullopt;
}

std::vector<Animator::Value> Animator::tick(MonotonicTime now, const Live &live) {
    std::vector<Value> out;
    std::vector<Animation> keep;
    for (Animation &a : held_) {
        auto place = check(a, live);
        if (!place) continue;
        const double before = std::exchange(a.last, valueAt(a, now));
        out.push_back({std::move(*place), std::get<Property>(a.key), a.last, a.last - before, a.id});
        if (!ended(now - a.start, a.over)) keep.push_back(std::move(a));
    }
    held_ = std::move(keep);
    return out;
}

void Animator::stopRefused(const Live &live) {
    std::erase_if(held_, [&](const Animation &a) { return !check(a, live); });
}

void Animator::stop(const Place &place) {
    std::erase_if(held_, [&](const Animation &a) {
        const Property property = std::get<Property>(a.key);
        return moves(place->op, property) && a.key == keyOf(place, property);
    });
}

void Animator::stop(const Place &place, Property property) {
    if (!moves(place->op, property)) return;
    std::erase_if(held_, [&](const Animation &a) { return a.key == keyOf(place, property); });
}

Animator::Key Animator::keyOf(const Place &place, Property property) {
    return Key(property, place->item ? place->holder : place->source, place->item.value_or(0));
}

// The command names its item, so there is no program scene to look in.
std::optional<Place> Animator::check(const Animation &a, const Live &live) {
    const auto cleared = charmy::clear(a.command, live.permissions, live.inventory, live.activeCollection);
    const Cleared *ok = std::get_if<Cleared>(&cleared);
    if (!ok) return std::nullopt;
    auto found = placeOf(live.inventory, *ok, {});
    Place *place = std::get_if<Place>(&found);
    if (!place || place->name() != a.name) return std::nullopt;
    return std::move(*place);
}

double Animator::valueAt(const Animation &a, MonotonicTime now) {
    const auto elapsed = now - a.start;
    if (ended(elapsed, a.over)) return a.to;
    const double t = std::clamp(std::chrono::duration<double, std::milli>(elapsed).count() / static_cast<double>(a.over.count()), 0.0, 1.0);
    if (std::get<Property>(a.key) == Property::Volume) return cube(std::lerp(fader(a.from), fader(a.to), t));
    return std::lerp(a.from, a.to, t);
}

} // namespace charmy

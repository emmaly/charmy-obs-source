// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/motion.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace charmy {

using wire::Code;

namespace {

double held(double value) {
    constexpr double most = std::numeric_limits<float>::max();
    return std::clamp(value, -most, most);
}

// heldPosition leaves room for OBS, which doubles a position and adds the size
// of the canvas.
double heldPosition(double value) {
    constexpr double most = std::numeric_limits<float>::max() / 4.0;
    return std::clamp(value, -most, most);
}

// same holds when two commands are about one thing, so that their values go to
// OBS in one call.
bool same(const Command &a, const Command &b) {
    return a.op == b.op && a.source == b.source && a.holder == b.holder && a.item == b.item;
}

std::vector<Change> changesOf(const std::vector<Animator::Move> &moves) {
    std::vector<Change> out;
    for (const Animator::Move &move : moves) out.push_back({move.property, move.to, move.to - move.from});
    return out;
}

// tooBig tells whether the group would be, with the item where the moves take it.
bool tooBig(const Readings &now, const std::vector<Animator::Move> &moves) {
    return now.grouped && now.child < now.group.size() && !groupTakes(now.group, now.child, changesOf(moves));
}

struct Extent {
    double width = 0, height = 0;
};

// extentOf is none with a number that is not finite. It measures as OBS does a
// group: by every corner of every child, seen or not.
std::optional<Extent> extentOf(const std::vector<Box> &children) {
    if (children.empty()) return Extent{};
    constexpr double inf = std::numeric_limits<double>::infinity();
    double left = inf, right = -inf, top = inf, bottom = -inf;
    for (const Box &b : children) {
        for (const double n : {b.x, b.y, b.width, b.height, b.scaleX, b.scaleY, b.rotation})
            if (!std::isfinite(n)) return std::nullopt;
        const double width = b.width * b.scaleX, height = b.height * b.scaleY;
        const double angle = b.rotation * std::numbers::pi / 180, c = std::cos(angle), s = std::sin(angle);
        for (const double atX : {0.0, 1.0})
            for (const double atY : {0.0, 1.0}) {
                const double x = width * (atX - (b.alignX + 1) / 2.0), y = height * (atY - (b.alignY + 1) / 2.0);
                left = std::min(left, b.x + x * c - y * s);
                right = std::max(right, b.x + x * c - y * s);
                top = std::min(top, b.y + x * s + y * c);
                bottom = std::max(bottom, b.y + x * s + y * c);
            }
    }
    return Extent{right - left, bottom - top};
}

} // namespace

// In a group, a place goes by steps.
Box changed(Box box, const std::vector<Change> &changes) {
    for (const Change &c : changes) {
        if (c.property == Property::X) box.x = positionAfter(box.x, c, true);
        else if (c.property == Property::Y) box.y = positionAfter(box.y, c, true);
        else if (c.property == Property::ScaleX) box.scaleX = c.value;
        else if (c.property == Property::ScaleY) box.scaleY = c.value;
        else if (c.property == Property::Rotation) box.rotation = c.value;
    }
    return box;
}

bool groupHolds(const std::vector<Box> &children, const std::vector<Box> &before) {
    const auto now = extentOf(children);
    const Extent was = extentOf(before).value_or(Extent{});
    // At the limit there is room for rounding. Above it there is next to none,
    // since many small steps would add up.
    const auto fits = [](double size, double old) { return size <= std::max(old + 1e-6, kMostExtent + 0.01); };
    return now && fits(now->width, was.width) && fits(now->height, was.height);
}

bool groupTakes(const std::vector<Box> &group, std::size_t child, const std::vector<Change> &changes) {
    if (child >= group.size()) return false;
    std::vector<Box> after = group;
    after[child] = changed(after[child], changes);
    return groupHolds(after, group);
}

std::variant<std::vector<Animator::Move>, Code> movesFor(const Command &c, const Readings &now) {
    std::vector<Animator::Move> out;
    bool bad = false;
    const auto add = [&](Property property, double from, double to) {
        bad = bad || !std::isfinite(to);
        out.push_back({property, held(std::isfinite(from) ? from : to), held(to)});
    };
    const auto axis = [&](Property property, double from, const std::optional<double> &to, bool by) {
        if (!to) return;
        add(property, from, by ? from + *to : *to);
        Animator::Move &move = out.back();
        move.from = heldPosition(move.from);
        move.to = heldPosition(move.to);
        move.here = now.grouped; // what an older one gave last is a place in the group as it was
    };
    if (c.op == Operation::Position) {
        axis(Property::X, now.x, c.x, c.xBy);
        axis(Property::Y, now.y, c.y, c.yBy);
        if (bad || out.empty()) return Code::Failed;
        if (tooBig(now, out)) return Code::BadValue;
        return out;
    }
    const double value = c.value.value_or(std::numeric_limits<double>::quiet_NaN());
    if (c.op == Operation::Scale) {
        if (now.bounds) return Code::BadValue;
        add(Property::ScaleX, now.scaleX, now.scaleX < 0 ? -value / 100 : value / 100);
        add(Property::ScaleY, now.scaleY, now.scaleY < 0 ? -value / 100 : value / 100);
    } else if (c.op == Operation::Rotate) {
        add(Property::Rotation, now.rotation, value);
    } else if (c.op == Operation::Opacity) {
        add(Property::Opacity, now.opacity, value);
    } else if (c.op == Operation::Volume) {
        add(Property::Volume, now.volume, c.db ? volumeFromDb(value) : volumeFromPercent(value));
    } else {
        return Code::Unsupported;
    }
    if (bad) return Code::Failed;
    if ((c.op == Operation::Scale || c.op == Operation::Rotate) && tooBig(now, out)) return Code::BadValue;
    if (c.op == Operation::Opacity && std::max(now.width, now.height) > kMostExtent) return Code::BadValue;
    return out;
}

double positionAfter(double now, const Change &change, bool grouped) { return heldPosition(grouped ? now + change.step : change.value); }

std::optional<Code> Motion::act(World &world, const Place &place, MonotonicTime now, const std::string &id) {
    const auto read = world.read(place);
    if (const Code *code = std::get_if<Code>(&read)) return *code;
    const auto wanted = movesFor(*place, std::get<Readings>(read));
    if (const Code *code = std::get_if<Code>(&wanted)) return *code;
    const auto &moves = std::get<std::vector<Animator::Move>>(wanted);

    if (place->over) {
        // Room is made first, so that nothing is done when there is none.
        if (const auto code = animator_.start(place, moves, *place->over, now, id)) return code;
        for (const Animator::Move &move : moves) drop(place, move.property);
        const auto code = world.prepare(place);
        if (code) animator_.stop(place);
        return code;
    }
    if (const auto code = world.prepare(place)) return code;
    for (const Animator::Move &move : moves) {
        animator_.stop(place, move.property);
        drop(place, move.property);
    }
    if (world.set(place, changesOf(moves), id)) return std::nullopt;
    animator_.stop(place);
    std::erase_if(rest_, [&](const auto &v) { return same(*v.place, *place); });
    return Code::NotFound;
}

void Motion::drop(const Place &place, Property property) {
    std::erase_if(rest_, [&](const auto &v) { return v.property == property && same(*v.place, *place); });
}

bool Motion::current(World &world) {
    const std::uint64_t generation = world.generation(); // first, so that no change is missed
    if (look_ && generation == generation_) return true;
    look_.reset();
    look_ = world.look();
    generation_ = generation;
    return look_.has_value();
}

void Motion::tick(World &world, MonotonicTime now) noexcept {
    if (!moving() || !rest_.empty() || world.over()) return;
    try {
        if (!current(world)) return clear();
        rest_ = animator_.tick(now, {world.permissions(), look_->inventory, look_->collection});
        while (!rest_.empty()) {
            // They are taken out first: set may come back here, to clear or narrow the rest.
            // Two commands may each move one axis, and a set is one command's.
            const auto end = std::find_if(rest_.begin(), rest_.end(), [&](const auto &v) {
                return v.id != rest_.front().id || !same(*v.place, *rest_.front().place);
            });
            Values together;
            for (auto it = rest_.begin(); it != end; ++it) together.push_back({it->property, it->value, it->step});
            const Place place = std::move(rest_.front().place);
            const std::string id = std::move(rest_.front().id);
            rest_.erase(rest_.begin(), end);
            if (!world.set(place, together, id)) animator_.stop(place);
        }
        if (!moving()) look_.reset();
    } catch (...) {
        clear();
    }
}

void Motion::narrowed(World &world) noexcept {
    if (!moving() && rest_.empty()) return;
    const Permissions &live = world.permissions();
    if (live.paused() || !live.bound() || world.over()) return clear();
    try {
        // Any look does, since what it is about is checked at the next tick.
        if (!look_ && !current(world)) return clear();
        animator_.stopRefused({live, look_->inventory, look_->collection});
        std::erase_if(rest_, [&](const auto &v) { return refuse(*v.place, live, look_->inventory, look_->collection).has_value(); });
        if (!moving() && rest_.empty()) look_.reset();
    } catch (...) {
        clear();
    }
}

void Motion::event(Event event) noexcept {
    switch (event) {
    case Event::Dropped: return;
    case Event::Refused:
    case Event::Disconnected:
    case Event::Linked:
    case Event::ServerChanged:
    case Event::Cleanup:
    case Event::Exit: return clear();
    }
}

void Motion::clear() noexcept {
    rest_.clear();
    animator_.clear();
    look_.reset();
}

} // namespace charmy

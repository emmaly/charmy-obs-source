// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/watcher.h"

#include "core/animate.h"
#include "core/command.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>

namespace charmy {

using What = Raised::What;

namespace {

constexpr std::array kItemRows{Row::SeeScenes, Row::SeeSources, Row::SeeAudio, Row::SeeText, Row::SeeFilters, Row::SeeMedia};

bool isOutput(EventKind kind) { return !itemised(rowFor(kind)); }

const InventoryItem *sceneIn(const ResolvedInventory &inventory, const std::string &uuid) {
    const InventoryItem *found = inventory.find(uuid);
    return found && (*found)->form == Inventory::Form::Scene ? found : nullptr;
}

std::vector<std::string> sourcesOf(const std::vector<Watcher::ItemNow> &items) {
    std::vector<std::string> out;
    for (const auto &i : items) out.push_back(i.source);
    return out;
}

std::vector<double> listOf(const ItemPlace &place) { return {place.begin(), place.end()}; }

// readsAll tells that a signal says only where to look, so that one look does
// for all that wait.
bool readsAll(What what) {
    return what == What::Settings || what == What::Transform || what == What::Order || what == What::Program;
}

// familyOf is one kind for those that are two values of one thing.
EventKind familyOf(EventKind kind) {
    switch (kind) {
    case EventKind::Unmuted: return EventKind::Muted;
    case EventKind::SourceHidden: return EventKind::SourceShown;
    case EventKind::FilterDisabled: return EventKind::FilterEnabled;
    default: return kind;
    }
}

bool sameThing(const Seen &a, const Seen &b) {
    if (familyOf(a.kind) != familyOf(b.kind)) return false;
    if (a.kind == EventKind::SceneChanged) return true; // there is one program scene
    return a.source == b.source && a.holder == b.holder && a.item == b.item && a.filter == b.filter;
}

enum class Joined { One, None, Last };

// joined makes the newer say what the two did: from where the older began. It is
// none when that is where the newer is.
Joined joined(Seen &older, Seen &newer) {
    bool back = false;
    switch (newer.kind) {
    case EventKind::Muted:
    case EventKind::Unmuted:
    case EventKind::SourceShown:
    case EventKind::SourceHidden:
    case EventKind::FilterEnabled:
    case EventKind::FilterDisabled: back = older.kind != newer.kind; break;
    case EventKind::VolumeChanged:
        newer.previousVolume = older.previousVolume;
        back = newer.previousVolume == newer.volume;
        break;
    case EventKind::TextChanged:
        newer.previous = std::move(older.previous);
        back = newer.previous == eventText(newer.text); // previous is as an event says it
        break;
    case EventKind::OrderChanged:
        newer.before = std::move(older.before);
        back = newer.before == newer.after;
        break;
    case EventKind::SceneChanged:
        newer.from = std::move(older.from);
        back = newer.from == newer.source;
        break;
    case EventKind::Moved: break;
    default: return Joined::Last;
    }
    return back ? Joined::None : Joined::One;
}

template <class T> std::vector<T> missing(const std::set<T> &from, const std::set<T> &in) {
    std::vector<T> out;
    std::set_difference(from.begin(), from.end(), in.begin(), in.end(), std::back_inserter(out));
    return out;
}

} // namespace

Wanted wantedOf(const ResolvedInventory &inventory, const Permissions &live, const std::string &collection) {
    Wanted out;
    if (!isOf(inventory, live, collection)) return out;
    for (const InventoryItem &resolved : inventory.items()) {
        const Inventory::Item &item = *resolved;
        for (const Row row : kItemRows)
            if (fits(row, resolved) && live.allowed(collection, row, item.uuid)) out.allowed.emplace(item.uuid, row);
        const auto may = [&](Row row) { return out.allowed.contains({item.uuid, row}); };
        if (may(Row::SeeAudio)) out.audio.insert(item.uuid);
        if (may(Row::SeeText)) out.text.insert(item.uuid);
        if (may(Row::SeeMedia)) out.media.insert(item.uuid);
        if (may(Row::SeeFilters))
            for (const auto &f : item.filters) out.filters.emplace(item.uuid, f.uuid);
        if (!may(Row::SeeSources)) continue;
        for (const auto &place : item.in) {
            out.items.emplace(place.sceneUuid, place.itemId, item.uuid);
            out.holders.insert(place.sceneUuid);
        }
    }
    return out;
}

Watcher::Watcher(World &world)
    : world_(world), settle_([this](const Settled &settled, MonotonicTime raised) {
              std::string id = causes_.take(seenOf(settled), raised, settled.value.values);
              return id.empty() ? settled.value.hint : id;
          },
          [](const Still &held, const Still &value) { return held.hint != value.hint; },
          // Two hands at once: a doubt, so it is Charmy's when she was one of them.
          [](const Still &held, Still value) {
              if (value.hint.empty()) value.hint = held.hint;
              return value;
          }) {}

void Watcher::reset(bool outputs) {
    state_.baseline();
    told_.clear();
    settle_.clear();
    std::erase_if(waiting_, [&](const Seen &s) { return !outputs || !isOutput(s.kind); });
    wanted_ = {};
    scened_ = false;
}

void Watcher::drop(const EventQueue::Taken &taken, bool outputs, MonotonicTime now) {
    const bool tells = std::exchange(outputs_, outputs_ && outputs);
    // A media's start is then no one's to tell.
    wanted_ = {};
    for (const Raised &r : taken.all)
        if (r.what != What::Program) one(r, now);
    outputs_ = tells;
    reset(outputs);
}

// With no default, the build fails when an event is missing here.
void Watcher::event(Motion::Event event, const EventQueue::Taken &taken, MonotonicTime now) {
    drop(taken, event == Motion::Event::Cleanup, now);
    switch (event) {
    case Motion::Event::Dropped:
    case Motion::Event::Refused: return;
    case Motion::Event::Cleanup: return causes_.collectionGone();
    case Motion::Event::Disconnected:
    case Motion::Event::Linked:
    case Motion::Event::ServerChanged:
    case Motion::Event::Exit: return causes_.clear();
    }
}

void Watcher::sync(MonotonicTime at) {
    const Now now = world_.now();
    const ResolvedInventory *inventory = now.connected ? now.inventory : nullptr;
    if (!inventory) reset(now.connected);
    outputs_ = now.connected && now.permissions.allowed({}, Row::SeeOutputs, {});
    if (!outputs_) std::erase_if(waiting_, [](const Seen &s) { return isOutput(s.kind); });

    const Wanted before = std::exchange(wanted_, inventory ? wantedOf(*inventory, now.permissions, now.collection) : Wanted());
    world_.connect(wanted_);
    if (!inventory) return;

    std::set<std::string> here, media;
    std::set<WatchState::Item> places;
    std::set<std::pair<std::string, std::string>> filters;
    for (const InventoryItem &item : inventory->items()) {
        here.insert(item->uuid);
        if (item->media) media.insert(item->uuid);
        for (const auto &place : item->in) places.emplace(place.sceneUuid, place.itemId);
        for (const auto &filter : item->filters) filters.emplace(item->uuid, filter.uuid);
    }
    for (const std::string &uuid : missing(media_, media)) causes_.mediaGone(uuid);
    std::erase_if(told_, [&](const std::string &uuid) { return !media.contains(uuid); });
    state_.keep(here);
    state_.keepOnly(places, filters);
    std::set<std::pair<std::string, Row>> lost;
    for (auto &pair : missing(before.allowed, wanted_.allowed)) {
        state_.forget(pair.first, pair.second);
        lost.insert(std::move(pair));
    }
    narrow(lost);
    read(before, at);
    here_ = std::move(here);
    media_ = std::move(media);
}

// narrow drops what waits to leave. The gate is live, but a row may be allowed
// again before it gets there.
void Watcher::narrow(const std::set<std::pair<std::string, Row>> &lost) {
    const auto gone = [&](const std::string &source, EventKind kind) { return lost.contains({source, rowFor(kind)}); };
    settle_.forget([&](const Settled &s) { return gone(s.value.thing.source, s.value.thing.kind); });
    std::erase_if(waiting_, [&](const Seen &s) { return s.kind != EventKind::OrderChanged && gone(s.source, s.kind); });
    for (Seen &s : waiting_) {
        if (s.kind == EventKind::SceneChanged && lost.contains({s.from, Row::SeeScenes})) s.from.clear();
        const auto hidden = [&](const std::string &uuid) { return lost.contains({uuid, Row::SeeSources}); };
        std::erase_if(s.before, hidden);
        std::erase_if(s.after, hidden);
    }
}

// read takes the baseline of all that was not watched before.
void Watcher::read(const Wanted &before, MonotonicTime at) {
    const std::string program = world_.program();
    if (!std::exchange(scened_, true)) {
        (void)state_.scene(program);
    } else if (const std::pair on{program, Row::SeeScenes};
               wanted_.allowed.contains(on) && !before.allowed.contains(on) && here_.contains(program)) {
        (void)state_.scene(program); // it is newly allowed, and not new
    }
    for (const std::string &uuid : missing(wanted_.audio, before.audio)) {
        if (const auto muted = world_.muted(uuid)) (void)state_.mute(uuid, *muted);
        if (const auto volume = world_.volume(uuid)) (void)state_.volume(uuid, percentFromVolume(*volume));
    }
    for (const std::string &uuid : missing(wanted_.text, before.text))
        if (const auto text = world_.text(uuid); text && !text->file) (void)state_.text(uuid, text->text);
    for (const std::string &uuid : missing(wanted_.media, before.media)) {
        const bool playing = world_.playing(uuid).value_or(false);
        state_.media(uuid, playing);
        told_.erase(uuid); // it is a baseline again
        causes_.mediaNow(uuid, playing, at);
    }
    for (const auto &[source, filter] : missing(wanted_.filters, before.filters))
        if (const auto on = world_.enabled(source, filter)) (void)state_.filter(source, filter, *on);

    std::map<std::string, std::set<std::pair<std::int64_t, std::string>>> added;
    for (const auto &[holder, item, source] : missing(wanted_.items, before.items)) added[holder].emplace(item, source);
    for (const auto &[holder, items] : added) {
        const auto all = world_.items(holder);
        for (const ItemNow &i : all) {
            if (!items.contains({i.id, i.source})) continue;
            (void)state_.shown(holder, i.id, i.source, i.shown);
            (void)state_.place(holder, i.id, i.source, i.place);
        }
        // What came is no change of order, but the rest may have changed with it.
        std::vector<std::string> after = sourcesOf(all);
        auto was = state_.order(holder, after);
        if (!was) continue;
        Seen seen;
        seen.kind = EventKind::OrderChanged;
        seen.source = holder;
        seen.before = std::move(*was);
        seen.after = std::move(after);
        tell(std::move(seen), at, at);
    }
}

void Watcher::raised(const EventQueue::Taken &taken, MonotonicTime now) {
    using Same = std::tuple<What, std::string, std::string, std::int64_t>;
    const auto same = [](const Raised &r) { return Same(r.what, r.source, r.holder, r.item); };
    // One look sees what all of them brought, so it is of all of them: of the
    // command of any, and raised from the first to the last.
    std::map<Same, Raised> looks;
    for (const Raised &r : taken.all) {
        if (!readsAll(r.what)) continue;
        const auto [it, added] = looks.emplace(same(r), r);
        if (added) continue;
        Raised &all = it->second;
        all.first = std::min(all.first, r.first);
        all.at = std::max(all.at, r.at);
        if (!r.scope.empty()) all.scope = r.scope;
    }
    for (const Raised &r : taken.all) {
        if (!readsAll(r.what)) {
            one(r, now);
        } else if (const auto look = looks.extract(same(r))) {
            one(look.mapped(), now);
        }
    }
    if (!taken.full) return;
    world_.full();
    compare({std::min(taken.since, now), now}, now);
}

void Watcher::recover(MonotonicTime now) { compare({now - Causes::kGrace, now}, now); }

// compare looks at all that is watched, for what was lost. The media's and the
// outputs' signals are not among those, nor what came inside a call, unless
// there were too many of those too. Whose a change is, the expectations and
// what Charmy set say, over all the time that was lost.
void Watcher::compare(When lost, MonotonicTime now) {
    const Wanted wanted = wanted_;
    Raised r;
    r.first = lost.first;
    r.at = lost.last;
    const auto look = [&](What what, const std::string &source) -> Raised & {
        r.what = what;
        r.source = source;
        r.holder.clear();
        r.item = 0;
        return r;
    };
    one(look(What::Program, {}), now);
    for (const std::string &uuid : wanted.audio) {
        if (const auto muted = world_.muted(uuid)) {
            look(What::Muted, uuid).on = *muted;
            one(r, now);
        }
        if (const auto volume = world_.volume(uuid)) {
            look(What::Volume, uuid).value = *volume;
            one(r, now);
        }
    }
    for (const std::string &uuid : wanted.text) one(look(What::Settings, uuid), now);
    for (const std::string &uuid : wanted.media)
        if (world_.playing(uuid).value_or(false)) {
            state_.media(uuid, true); // so that its end is one, when it is Charmy's
            causes_.mediaNow(uuid, true, now);
        }
    for (const auto &[source, filter] : wanted.filters) {
        const auto on = world_.enabled(source, filter);
        if (!on) continue;
        look(What::Enabled, filter).on = *on;
        one(r, now);
    }
    for (const std::string &holder : wanted.holders) {
        for (const ItemNow &i : world_.items(holder)) {
            for (const What what : {What::Visible, What::Transform}) {
                look(what, i.source).holder = holder;
                r.item = i.id;
                r.on = i.shown;
                one(r, now);
            }
        }
        one(look(What::Order, holder), now);
    }
}

void Watcher::one(const Raised &r, MonotonicTime now) {
    Seen seen;
    seen.source = r.source;
    seen.cause = r.scope;
    const When when{std::min(r.first, r.at), r.at};
    switch (r.what) {
    case What::Muted:
        if (!wanted_.audio.contains(r.source) || !state_.mute(r.source, r.on)) return;
        seen.kind = r.on ? EventKind::Muted : EventKind::Unmuted;
        return tell(std::move(seen), when, now);
    case What::Volume: {
        if (!wanted_.audio.contains(r.source)) return;
        const double percent = percentFromVolume(r.value);
        const auto before = state_.volume(r.source, percent);
        return settle({EventKind::VolumeChanged, r.source, {}, 0}, before ? std::optional(std::vector{*before}) : std::nullopt, {percent}, r,
                      now);
    }
    case What::Settings: {
        // The row may have been turned off since it was raised.
        if (!wanted_.text.contains(r.source)) return;
        if (const Now live = world_.now(); !live.permissions.allowed(live.collection, Row::SeeText, r.source)) return;
        const auto text = world_.text(r.source);
        if (!text) return;
        if (text->file) return state_.forget(r.source, Row::SeeText);
        auto before = state_.text(r.source, text->text);
        if (!before) return;
        seen.kind = EventKind::TextChanged;
        seen.text = text->text;
        seen.previous = std::move(*before);
        return tell(std::move(seen), when, now);
    }
    case What::MediaStarted:
    case What::MediaEnded: {
        const bool started = r.what == What::MediaStarted;
        seen.kind = started ? EventKind::MediaStarted : EventKind::MediaEnded;
        seen.cause = causes_.take(seen, r.at); // also when it is not told
        if (!wanted_.media.contains(r.source)) return;
        if (!(started ? state_.mediaStarted(r.source) : state_.mediaEnded(r.source))) return;
        // An end is of a start that was told, or of Charmy's: a clip that played at
        // the baseline is part of it, so a collection's load tells no ends.
        if (started) told_.insert(r.source);
        else if (!told_.erase(r.source) && seen.cause.empty()) return;
        emit(std::move(seen), now);
        return;
    }
    case What::MediaPlayed:
        causes_.mediaPlayed(r.source, r.scope, r.at);
        if (wanted_.media.contains(r.source)) state_.media(r.source, true);
        return;
    case What::MediaStopped: return; // OBS says media_ended too, before it or after
    case What::Enabled: {
        const auto of = std::find_if(wanted_.filters.begin(), wanted_.filters.end(), [&](const auto &f) { return f.second == r.source; });
        if (of == wanted_.filters.end() || !state_.filter(of->first, r.source, r.on)) return;
        seen.kind = r.on ? EventKind::FilterEnabled : EventKind::FilterDisabled;
        seen.source = of->first;
        seen.filter = r.source;
        return tell(std::move(seen), when, now);
    }
    case What::Visible:
    case What::Transform: return item(r, now);
    case What::Order: {
        if (!wanted_.holders.contains(r.source)) return;
        std::vector<std::string> after = sourcesOf(world_.items(r.source));
        auto before = state_.order(r.source, after);
        if (!before) return;
        seen.kind = EventKind::OrderChanged;
        seen.before = std::move(*before);
        seen.after = std::move(after);
        return tell(std::move(seen), when, now);
    }
    case What::Program: {
        const Now live = world_.now();
        if (!live.connected || !live.inventory) return;
        seen.source = world_.program();
        if (!sceneIn(*live.inventory, seen.source)) return;
        auto before = state_.scene(seen.source);
        if (!before) return;
        seen.kind = EventKind::SceneChanged;
        seen.from = std::move(*before);
        return tell(std::move(seen), when, now);
    }
    case What::Output:
        if (!isOutput(r.kind)) return;
        seen.kind = r.kind;
        seen.cause = causes_.take(seen, r.at); // also when it is not told
        if (outputs_) emit(std::move(seen), now);
        return;
    }
}

void Watcher::item(const Raised &r, MonotonicTime now) {
    if (!wanted_.items.contains({r.holder, r.item, r.source})) return;
    if (r.what == What::Visible) {
        if (!state_.shown(r.holder, r.item, r.source, r.on)) return;
        Seen seen;
        seen.kind = r.on ? EventKind::SourceShown : EventKind::SourceHidden;
        seen.source = r.source;
        seen.holder = r.holder;
        seen.item = r.item;
        seen.cause = r.scope;
        return tell(std::move(seen), When{std::min(r.first, r.at), r.at}, now);
    }
    const auto place = world_.place(r.holder, r.item, r.source);
    if (!place) return;
    const auto before = state_.place(r.holder, r.item, r.source, *place);
    settle({EventKind::Moved, r.source, r.holder, r.item}, before ? std::optional(listOf(*before)) : std::nullopt, listOf(*place), r, now);
}

void Watcher::settle(const Thing &thing, std::optional<std::vector<double>> before, std::vector<double> value, const Raised &r,
                     MonotonicTime now) {
    // Also what a script set inside the call, and also when another signal's look
    // saw the change before. The value is the one now, which a later change of the
    // streamer's may have made: the doubt goes to Charmy.
    const std::string key = thing.holder + '\n' + std::to_string(thing.item) + '\n' + thing.source;
    if (!r.scope.empty()) causes_.moving(thing, value, r.scope, r.at);
    if (!before) return;
    std::string hint = r.scope.empty() ? causes_.movedBy(thing, {std::min(r.first, r.at), r.at}, value) : r.scope;
    auto out = settle_.put(key, Still{thing, std::move(*before), {}}, Still{thing, std::move(value), std::move(hint)}, r.at);
    if (!out) return;
    Seen seen = seenOf(*out);
    seen.cause = std::move(out->cause);
    emit(std::move(seen), now);
}

Seen Watcher::seenOf(const Settled &settled) {
    const Thing &thing = settled.value.thing;
    Seen out;
    out.kind = thing.kind;
    out.source = thing.source;
    out.holder = thing.holder;
    out.item = thing.item;
    if (thing.kind == EventKind::VolumeChanged) {
        out.volume = settled.value.values.at(0);
        out.previousVolume = settled.previous.values.at(0);
    } else {
        out.x = settled.value.values.at(0);
        out.y = settled.value.values.at(1);
    }
    return out;
}

void Watcher::tell(Seen seen, When raised, MonotonicTime now) {
    seen.cause = causes_.take(seen, raised);
    emit(std::move(seen), now);
}

// emit keeps the order: nothing goes before what waits. What waits about the
// same thing is told as one, from what it was to what it is now.
void Watcher::emit(Seen seen, MonotonicTime now) {
    if (waiting_.empty() && leave(seen, now)) return;
    // Only the latest of that thing, and only by the same hand: one by another
    // waits behind it, in order.
    const auto last = std::find_if(waiting_.rbegin(), waiting_.rend(), [&](const Seen &s) { return sameThing(s, seen); });
    const auto it = last == waiting_.rend() || last->cause != seen.cause ? waiting_.end() : std::prev(last.base());
    if (it == waiting_.end()) {
        if (waiting_.size() >= kMostWaiting) {
            waiting_.pop_front();
            if (!std::exchange(dropping_, true)) world_.full(); // once until it is empty again
        }
        return waiting_.push_back(std::move(seen));
    }
    switch (joined(*it, seen)) {
    case Joined::One: *it = std::move(seen); return;
    case Joined::None: waiting_.erase(it); return;
    case Joined::Last: // it happened again, and only the last is told
        waiting_.erase(it);
        waiting_.push_back(std::move(seen));
        return;
    }
}

bool Watcher::leave(const Seen &seen, MonotonicTime now) {
    const Now live = world_.now();
    if (!live.connected || (!live.inventory && !isOutput(seen.kind))) return true;
    static const ResolvedInventory none = resolve({});
    auto event = tellable(seen, live.permissions, live.inventory ? *live.inventory : none, live.collection);
    if (!event) return true;
    if (!rate_.take(now)) return false;
    event->seq = ++seq_;
    world_.send(*event);
    return true;
}

void Watcher::tick(MonotonicTime now) {
    // Their causes are decided in ready, also while the rate refuses. When both
    // wait they go in turn.
    for (bool ready = settle_.ready(now); (ready || !waiting_.empty()) && rate_.when(now) <= now; ready = settle_.ready(now)) {
        if (ready && (turn_ || waiting_.empty())) {
            const auto settled = settle_.take(now);
            Seen seen = seenOf(*settled);
            seen.cause = settled->cause;
            // One pushed out of Settle may wait: then this goes after it, or with it.
            if (std::any_of(waiting_.begin(), waiting_.end(), [&](const Seen &s) { return sameThing(s, seen); })) {
                emit(std::move(seen), now);
                continue; // nothing was told
            }
            (void)leave(seen, now); // the rate was asked, and is paid only when it is told
        } else {
            (void)leave(waiting_.front(), now);
            waiting_.pop_front();
        }
        turn_ = !turn_;
    }
    if (waiting_.empty()) dropping_ = false;
}

std::optional<MonotonicTime> Watcher::next(MonotonicTime now) const {
    std::optional<MonotonicTime> at = waiting_.empty() ? settle_.next() : std::optional(now);
    // Whatever is due waits for the rate, and is not asked of in a circle.
    if (at && *at <= now) at = std::max(rate_.when(now), now + std::chrono::milliseconds(1));
    return at;
}

} // namespace charmy

// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/cause.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace charmy {

namespace {

// A pointer needs no destructor when a thread ends after the plugin has gone.
thread_local const CauseScope *innermost = nullptr;

bool settles(EventKind kind) { return kind == EventKind::VolumeChanged || kind == EventKind::Moved; }

// near allows for OBS's floats.
bool near(double a, double b) { return std::abs(a - b) <= 1e-3 + 1e-6 * std::abs(a); }

bool equal(const std::vector<double> &a, const std::vector<double> &b) {
    return !a.empty() && std::equal(a.begin(), a.end(), b.begin(), b.end(), near);
}

std::optional<std::string> valueOf(const Seen &seen) {
    switch (seen.kind) {
    case EventKind::TextChanged: return eventText(seen.text);
    case EventKind::FilterEnabled:
    case EventKind::FilterDisabled: return seen.filter;
    default: return std::nullopt;
    }
}

bool alike(const Expected &a, const Expected &b) {
    return a.kind == b.kind && a.source == b.source && a.holder == b.holder && a.item == b.item && a.value == b.value && a.id == b.id &&
           a.stays == b.stays;
}

// family is what shares room: 0 for outputs and scenes, which nothing else evicts.
int family(EventKind kind) {
    switch (kind) {
    case EventKind::TextChanged: return 1;
    case EventKind::MediaStarted:
    case EventKind::MediaEnded: return 2;
    case EventKind::Moved: return 3;
    default: return 0;
    }
}

bool within(const Expected &e, When raised) { return e.from <= raised.last && raised.first <= e.until; }

// matches tells whether one that stays is about this place.
bool matches(const Expected &e, const std::string &source, const std::string &holder, When raised) {
    return e.stays && within(e, raised) && (e.source.empty() || e.source == source) &&
           (e.holder.empty() || e.holder == holder);
}

template <class T> void hold(std::vector<T> &all, T one) {
    if (all.size() >= Causes::kMost) all.erase(all.begin());
    all.push_back(std::move(one));
}

} // namespace

CauseScope::CauseScope(std::string id) : id_(std::move(id)), outer_(innermost) {
    if (id_.empty() && outer_) id_ = outer_->id_;
    innermost = this;
}

CauseScope::~CauseScope() { innermost = outer_; }

std::string CauseScope::current() { return innermost ? innermost->id_ : std::string(); }

CauseScope::Paused::Paused() : outer_(innermost) { innermost = nullptr; }
CauseScope::Paused::~Paused() { innermost = outer_; }

MonotonicTime expectScene(MonotonicTime now, std::chrono::milliseconds transition) {
    return now + kExpectSoon + std::max(transition, std::chrono::milliseconds(0));
}

std::vector<EventKind> outputKinds(Operation op) {
    switch (op) {
    case Operation::StudioOn: return {EventKind::StudioEnabled};
    case Operation::StudioOff: return {EventKind::StudioDisabled};
    case Operation::RecordStart: return {EventKind::RecordingStarted};
    case Operation::RecordStop: return {EventKind::RecordingStopped};
    case Operation::RecordPause: return {EventKind::RecordingPaused};
    case Operation::RecordResume: return {EventKind::RecordingResumed};
    case Operation::ReplaySave: return {EventKind::ReplaySaved};
    case Operation::VirtualCamOn: return {EventKind::VirtualCamStarted};
    case Operation::VirtualCamOff: return {EventKind::VirtualCamStopped};
    case Operation::StreamStart: return {EventKind::StreamStarted, EventKind::RecordingStarted};
    case Operation::StreamStop: return {EventKind::StreamStopped, EventKind::RecordingStopped};
    default: return {}; // the rest bring no output's event
    }
}

void Causes::expect(Expected expected) {
    if (expected.id.empty()) return;
    if (expected.kind == EventKind::TextChanged && expected.value) expected.value = eventText(*expected.value);
    // An animation expects the same at each tick, and it is then the newest. A
    // text stays where it is, between those it was set between.
    if (expected.kind == EventKind::MediaStarted && !expected.stays) {
        std::erase_if(unheard_, [&](const Unheard &u) { return u.source == expected.source; });
        hold(unheard_, Unheard{expected.source, {expected.id, expected.from}, expected.until + kGrace});
    }
    const auto it = std::find_if(expected_.begin(), expected_.end(), [&](const Waiting &w) { return alike(w, expected); });
    if (it != expected_.end()) {
        it->from = std::min(it->from, expected.from);
        it->until = std::max(it->until, expected.until);
        it->started = it->played = false;
        if (it->kind != EventKind::TextChanged) std::rotate(it, it + 1, expected_.end());
        return;
    }
    Waiting w;
    static_cast<Expected &>(w) = std::move(expected);
    const auto same = [&](const Waiting &other) { return family(other.kind) == family(w.kind); };
    if (static_cast<std::size_t>(std::count_if(expected_.begin(), expected_.end(), same)) >= kMost)
        expected_.erase(std::find_if(expected_.begin(), expected_.end(), same));
    expected_.push_back(std::move(w));
}

void Causes::refused(const std::string &id) {
    std::erase_if(expected_, [&](const Waiting &w) { return w.id == id; });
    std::erase_if(unheard_, [&](const Unheard &u) { return u.since.id == id; });
}

std::string Causes::movedBy(const Thing &thing, When raised, const std::vector<double> &values) const {
    for (const Moved &m : moved_)
        if (m.thing == thing && raised.first <= m.until && equal(values, m.last.values)) return m.last.id;
    for (auto it = expected_.rbegin(); it != expected_.rend(); ++it)
        if (it->kind == thing.kind && matches(*it, thing.source, thing.holder, raised)) return it->id;
    return {};
}

void Causes::moving(const Thing &thing, std::vector<double> values, const std::string &id, MonotonicTime now) {
    Moved next{thing, {std::move(values), id}, std::nullopt, now + kMoved};
    const auto it = std::find_if(moved_.begin(), moved_.end(), [&](const Moved &m) { return m.thing == thing; });
    if (it != moved_.end()) {
        next.before = next.last.values == it->last.values ? std::move(it->before) : std::move(it->last);
        moved_.erase(it);
    }
    if (!id.empty()) hold(moved_, std::move(next));
}

std::string Causes::take(const Seen &seen, When raised, std::vector<double> values) {
    expire(raised.first);
    if (settles(seen.kind)) {
        const std::string id = settledId(seen, raised, std::move(values));
        return id.empty() ? expectedId(seen, raised) : id;
    }
    std::string id = expectedId(seen, raised);
    if (!seen.cause.empty()) id = seen.cause;
    if (seen.kind == EventKind::MediaStarted) {
        mediaStarted(seen.source, id, raised.last);
        startedAgain(seen.source, raised.last);
    }
    if (seen.kind == EventKind::MediaEnded && id.empty()) {
        const auto clip = std::find_if(clips_.begin(), clips_.end(), [&](const Clip &c) { return c.source == seen.source; });
        if (clip != clips_.end()) id = raised.last < clip->last.at ? clip->before.id : clip->last.id;
    }
    return id;
}

std::string Causes::expectedId(const Seen &seen, When raised) {
    const auto value = valueOf(seen);
    const bool text = seen.kind == EventKind::TextChanged, media = seen.kind == EventKind::MediaStarted;
    const auto about = [&](const Waiting &w) {
        return !w.stays && w.kind == seen.kind && w.source == seen.source && w.holder == seen.holder;
    };
    const auto match = [&](const Waiting &w) {
        if (!about(w) || !within(w, raised)) return false;
        if ((w.value && w.value != value) || (w.item != 0 && w.item != seen.item) || (media && w.started)) return false;
        return text || seen.cause.empty() || settles(seen.kind) || w.id == seen.cause; // another command's is still to come
    };
    if (settles(seen.kind)) {
        // What settled is the last that was set, so the newest is it, and the
        // earlier ones have been seen with it.
        const auto newest = std::find_if(expected_.rbegin(), expected_.rend(), match);
        if (newest == expected_.rend()) return movedBy({seen.kind, seen.source, seen.holder, seen.item}, raised, {});
        const std::string id = newest->id;
        std::erase_if(expected_, match);
        return id;
    }
    const auto it = std::find_if(expected_.begin(), expected_.end(), match);
    if (it == expected_.end()) {
        // Another start, so what is left of hers will not come.
        if (media) std::erase_if(expected_, [&](const Waiting &w) { return about(w) && w.started && w.from <= raised.last; });
        return media ? among(seen.source, raised) : std::string();
    }
    const std::string id = it->id;
    if (text) {
        // It stays, since OBS may merge what comes next into it. Of a, b, a that
        // OBS merges into one a, this is the first, not the last.
        std::size_t left = static_cast<std::size_t>(it - expected_.begin());
        std::erase_if(expected_, [&](const Waiting &w) {
            const bool earlier = left > 0;
            if (earlier) --left;
            return earlier && about(w);
        });
    } else {
        it->started = true;
        const EventKind kind = it->kind;
        const bool failed = it->failed;
        if (!media || it->played) expected_.erase(it);
        // The stream started, so it did not fail, or it failed, so it will not start.
        if (kind == EventKind::StreamStarted || failed)
            std::erase_if(expected_, [&](const Waiting &w) {
                return w.id == id && (failed ? w.kind == EventKind::StreamStarted : w.failed);
            });
    }
    return id;
}

std::string Causes::settledId(const Seen &seen, When raised,std::vector<double> values) {
    if (values.empty() && seen.kind == EventKind::VolumeChanged && seen.volume) values.push_back(*seen.volume);
    const Thing thing{seen.kind, seen.source, seen.holder, seen.item};
    const auto it = std::find_if(moved_.begin(), moved_.end(), [&](const Moved &m) { return m.thing == thing && raised.first <= m.until; });
    if (it == moved_.end()) return {};
    if (equal(values, it->last.values)) {
        std::string id = it->last.id;
        moved_.erase(it); // the streamer may come back to it
        return id;
    }
    if (!it->before || !equal(values, it->before->values)) return {};
    std::string id = it->before->id;
    it->before.reset();
    return id;
}

void Causes::mediaStarted(const std::string &source, const std::string &id, MonotonicTime at) {
    std::erase_if(unheard_, [&](const Unheard &u) { return u.source == source && u.since.at <= at; });
    Clip clip{source, {id, at}, {}};
    const auto it = std::find_if(clips_.begin(), clips_.end(), [&](const Clip &c) { return c.source == source; });
    if (it != clips_.end()) {
        if (at < it->last.at) { // from before her act
            it->before = {id, at};
            return;
        }
        clip.before = std::move(it->last);
        clips_.erase(it);
    }
    if (!id.empty()) hold(clips_, std::move(clip));
}

void Causes::mediaNow(const std::string &source, bool plays, MonotonicTime now) {
    expire(now);
    if (!plays) {
        std::erase_if(clips_, [&](const Clip &c) { return c.source == source; });
        const auto coming = [&](const Waiting &w) { return w.kind == EventKind::MediaStarted && w.source == source && now <= w.until; };
        if (std::none_of(expected_.begin(), expected_.end(), coming))
            std::erase_if(unheard_, [&](const Unheard &u) { return u.source == source; });
        return;
    }
    const auto it = std::find_if(unheard_.begin(), unheard_.end(), [&](const Unheard &u) { return u.source == source; });
    if (it == unheard_.end()) return;
    const Since since = it->since; // later than the clip, or it would be gone
    mediaStarted(source, since.id, since.at);
}

void Causes::mediaPlayed(const std::string &source, const std::string &scope, MonotonicTime raised) {
    expire(raised);
    std::string id = scope;
    const auto about = [&](const Waiting &w) { return w.kind == EventKind::MediaStarted && w.source == source; };
    // The newest that has started, since this follows its start, or else the oldest.
    auto found = expected_.end();
    for (auto it = expected_.begin(); it != expected_.end(); ++it) {
        if (!about(*it) || it->played || raised < it->from || raised > it->until || (!scope.empty() && it->id != scope)) continue;
        if (found == expected_.end() || it->started) found = it;
    }
    if (found != expected_.end()) {
        id = found->id;
        found->played = true;
        if (found->started) expected_.erase(found);
    } else {
        // Another play, so what is left of hers will not come.
        std::erase_if(expected_, [&](const Waiting &w) { return about(w) && w.played && w.from <= raised; });
        if (id.empty()) id = among(source, raised);
    }
    mediaStarted(source, id, raised);
    startedAgain(source, raised);
}

// startedAgain drops the end of a stop that came before.
void Causes::startedAgain(const std::string &source, MonotonicTime raised) {
    std::erase_if(expected_, [&](const Waiting &w) {
        return w.kind == EventKind::MediaEnded && w.source == source && w.from <= raised;
    });
}

void Causes::mediaGone(const std::string &source) {
    std::erase_if(clips_, [&](const Clip &c) { return c.source == source; });
    std::erase_if(unheard_, [&](const Unheard &u) { return u.source == source; });
    std::erase_if(expected_, [&](const Waiting &w) {
        return w.source == source && (w.kind == EventKind::MediaStarted || w.kind == EventKind::MediaEnded);
    });
}

void Causes::collectionGone() {
    std::vector<Waiting> outputs;
    for (Waiting &w : expected_)
        if (!itemised(rowFor(w.kind))) outputs.push_back(std::move(w));
    clear();
    expected_ = std::move(outputs);
}

void Causes::clear() {
    expected_.clear();
    moved_.clear();
    clips_.clear();
    unheard_.clear();
}

void Causes::expire(MonotonicTime now) {
    std::erase_if(expected_, [&](const Waiting &w) { return now > w.until + kGrace; });
    std::erase_if(moved_, [&](const Moved &m) { return now > m.until + kGrace; });
    std::erase_if(unheard_, [&](const Unheard &u) { return now > u.until; });
}

std::string Causes::among(const std::string &source, When raised) const {
    for (auto it = expected_.rbegin(); it != expected_.rend(); ++it)
        if (it->kind == EventKind::MediaStarted && it->stays && within(*it, raised) &&
            std::find(it->among.begin(), it->among.end(), source) != it->among.end())
            return it->id;
    return {};
}

} // namespace charmy

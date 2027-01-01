// SPDX-License-Identifier: GPL-2.0-or-later
// Which of Charmy's commands made a change. A change taken for the streamer's
// may start a loop, and one taken for Charmy's starts less, so a doubt goes to
// Charmy. In memory only. Nothing here calls OBS.
#pragma once

#include "core/coalesce.h"
#include "core/event.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace charmy {

// CauseScope is the command or animation in progress on this thread. It nests,
// and one with an empty ID leaves the one around it.
class CauseScope {
public:
    explicit CauseScope(std::string id);
    CauseScope(const CauseScope &) = delete;
    CauseScope &operator=(const CauseScope &) = delete;
    ~CauseScope();

    static std::string current(); // its ID, or empty

    // Paused is while OBS runs an event loop of its own inside a call, as a dialog
    // does: what runs in it is in no scope but its own.
    class Paused {
    public:
        Paused();
        Paused(const Paused &) = delete;
        Paused &operator=(const Paused &) = delete;
        ~Paused();

    private:
        const CauseScope *outer_;
    };

private:
    std::string id_;
    const CauseScope *outer_;
};

// How long an expected change is waited for.
inline constexpr std::chrono::milliseconds kExpectSoon{2000};    // text, media, and a group's children
inline constexpr std::chrono::milliseconds kExpectOutput{30000}; // outputs and studio mode
// expectScene is for the program scene, with the length of the transition that
// is running, or 0.
MonotonicTime expectScene(MonotonicTime now, std::chrono::milliseconds transition);

// outputKinds is what an operation on the outputs brings, also by OBS's own
// settings: a recording may start and stop with the stream. Empty for the rest.
std::vector<EventKind> outputKinds(Operation op);

// Expected is a change that a command brings after its call.
struct Expected {
    EventKind kind = EventKind::Count;
    std::string source, holder;       // as in Seen
    std::optional<std::string> value; // the text, or the filter's UUID; nothing is any
    std::string id;
    MonotonicTime until;
    std::int64_t item = 0; // 0 is any
    // When the command was begun. What was raised before is not its.
    MonotonicTime from = MonotonicTime::min();
    // stays is for a group: it holds until it is over, however often it matches,
    // and an empty source or holder is any.
    bool stays = false;
    // among is for media that stays: any of these sources.
    std::vector<std::string> among = {};
    // failed is for what a start's failure brings: it goes once the stream
    // started, by the same command.
    bool failed = false;
};

// When is when signals were raised: at one time, or at unknown times between
// two. It is an expectation's when any of them may be.
struct When {
    MonotonicTime first, last;
    When(MonotonicTime at) : first(at), last(at) {}
    When(MonotonicTime from, MonotonicTime to) : first(from), last(to) {}
};

// Thing is what a settled value (a volume or a place) is about, as in Seen.
struct Thing {
    EventKind kind = EventKind::Count;
    std::string source, holder;
    std::int64_t item = 0;
    bool operator==(const Thing &) const = default;
};

// Causes does not lock: the UI thread owns it. It is kept through a drop, a
// pause, and sleep, so that a change is never taken for the streamer's because
// the network blinked. clear is for Linked, Disconnected, ServerChanged,
// Cleanup, and Exit.
class Causes {
public:
    // Of what moves, of clips, and of each of these that is expected, so that none
    // takes another's room: texts, media, places, and the rest. The oldest leaves.
    static constexpr std::size_t kMost = 256;
    static constexpr std::chrono::seconds kMoved{30};
    // What has run out is kept this long, for a signal raised in time and drained
    // late.
    static constexpr std::chrono::seconds kGrace{60};

    // expect comes before the OBS call. refused takes a command's back.
    void expect(Expected expected);
    void refused(const std::string &id);

    // moving is for each volume or place that a command or an animation sets, at
    // once or over time, and for one whose signal came inside a CauseScope. The
    // values are read back from OBS after it was set.
    void moving(const Thing &thing, std::vector<double> values, const std::string &id, MonotonicTime now);

    // take gives the command that made a change, or empty for the streamer's. Its
    // cause is the CauseScope of the signal, and is the answer when there is one.
    //
    // A volume or a place is asked about once it has settled. Its cause is not
    // read: it is Charmy's when it equals what she last set. The values are all
    // of those given to moving, a whole place; a volume's may be left out.
    //
    // raised is when the signal was raised, however late it is drained, and for
    // a settled value the last of its signals. Ask once the value is due, and
    // before the rate, as Settle does.
    //
    // It must be asked of each media_started and media_ended, also of one that is
    // not told.
    std::string take(const Seen &seen, When raised, std::vector<double> values = {});

    // A clip is Charmy's from her play or restart until another start, play, or
    // restart, and its end is hers too. mediaStarted is for her own act, where
    // an empty ID clears it. mediaPlayed is for OBS's media_play and
    // media_restart, with the CauseScope of the signal.
    //
    // Her act is at once, and a signal raised before it may be drained after.
    // Such a one changes only what the clip was before her act.
    void mediaStarted(const std::string &source, const std::string &id, MonotonicTime at);
    // mediaNow is for a source that is watched anew, with whether it plays. Its
    // start may not have been heard: then the last command that may have started
    // it has.
    void mediaNow(const std::string &source, bool plays, MonotonicTime now);
    void mediaPlayed(const std::string &source, const std::string &scope, MonotonicTime raised);
    void mediaGone(const std::string &source);

    // movedBy is the command that set this to these values, or whose group may
    // have. It uses nothing up: it is for a signal of what has not settled yet,
    // to be kept with it.
    std::string movedBy(const Thing &thing, When raised, const std::vector<double> &values) const;

    void clear();
    void collectionGone(); // clear, but for the outputs
    std::size_t size() const { return expected_.size() + moved_.size() + clips_.size() + unheard_.size(); }

private:
    struct Waiting : Expected {
        // OBS raises media_restart after the media_started it brings, so one
        // expected start answers for one of each.
        bool started = false, played = false;
    };
    struct Set {
        std::vector<double> values;
        std::string id;
    };
    struct Moved {
        Thing thing;
        Set last;
        std::optional<Set> before; // the last may not have been seen yet
        MonotonicTime until;
    };
    struct Since {
        std::string id; // empty is the streamer's
        MonotonicTime at;
    };
    struct Clip {
        std::string source;
        Since last, before;
    };
    struct Unheard {
        std::string source;
        Since since;
        MonotonicTime until; // a start long after the command is not its
    };
    std::string among(const std::string &source, When raised) const; // a stays start's

    std::string expectedId(const Seen &seen, When raised);
    std::string settledId(const Seen &seen, When raised, std::vector<double> values);
    void startedAgain(const std::string &source, MonotonicTime raised);
    void expire(MonotonicTime now);

    std::vector<Waiting> expected_; // oldest first, as are the others
    std::vector<Moved> moved_;
    std::vector<Clip> clips_;
    std::vector<Unheard> unheard_; // the last command that may have started it, and no start since
};

} // namespace charmy

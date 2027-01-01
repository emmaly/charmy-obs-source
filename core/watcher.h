// SPDX-License-Identifier: GPL-2.0-or-later
// What is watched in OBS, and which of what is seen leaves, when, and as whose.
// Nothing here calls OBS. Times come from a steady clock.
#pragma once

#include "core/cause.h"
#include "core/event.h"
#include "core/eventqueue.h"
#include "core/motion.h"
#include "core/settle.h"
#include "core/watchstate.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace charmy {

// Wanted is all that a See row allows, and so all that is watched.
struct Wanted {
    std::set<std::pair<std::string, Row>> allowed; // a UUID
    std::set<std::string> audio, text, media;      // sources
    std::set<std::pair<std::string, std::string>> filters; // the source and the filter
    std::set<std::tuple<std::string, std::int64_t, std::string>> items; // the holder, the item, and the source
    std::set<std::string> holders; // of those
};

// wantedOf is nothing while paused or unbound, and for another collection.
Wanted wantedOf(const ResolvedInventory &inventory, const Permissions &live, const std::string &collection);

class Watcher {
public:
    // Now is what may be told of now.
    struct Now {
        const Permissions &permissions; // live
        bool connected = false;
        const ResolvedInventory *inventory = nullptr; // null when nothing about items may go
        std::string collection;                       // its ID
    };
    struct ItemNow {
        std::int64_t id = 0;
        std::string source;
        bool shown = false;
        ItemPlace place{};
    };
    struct TextNow {
        bool file = false; // it is from one, and was not read
        std::string text;
    };

    // World is what it needs of OBS and the plugin. What is gone gives nothing.
    class World {
    public:
        virtual ~World() = default;
        virtual Now now() = 0;
        virtual void connect(const Wanted &wanted) = 0; // these, and no others; before anything is read
        virtual std::string program() = 0;              // a scene's UUID, or empty
        virtual std::optional<bool> muted(const std::string &source) = 0;
        virtual std::optional<double> volume(const std::string &source) = 0; // the multiplier
        virtual std::optional<TextNow> text(const std::string &source) = 0;
        virtual std::optional<bool> playing(const std::string &source) = 0; // or paused
        virtual std::optional<bool> enabled(const std::string &source, const std::string &filter) = 0;
        virtual std::vector<ItemNow> items(const std::string &holder) = 0; // in order
        virtual std::optional<ItemPlace> place(const std::string &holder, std::int64_t item, const std::string &source) = 0;
        virtual void send(const wire::Event &event) = 0;
        virtual void full() = 0; // for the log: too much came, or waits
    };

    explicit Watcher(World &world);
    Watcher(const Watcher &) = delete;
    Watcher &operator=(const Watcher &) = delete;

    // raised takes what was queued. When the queue dropped some, all that is
    // watched is read, and what is not as it was is told.
    void raised(const EventQueue::Taken &taken, MonotonicTime now);
    // recover is the same for what was lost on the way.
    void recover(MonotonicTime now);
    // sync is for a new inventory and each change of the permissions, the
    // connection, or the collection, with the queue taken first. What is newly
    // watched is read, and tells nothing.
    void sync(MonotonicTime now);
    // tick sends what is due, after the queue has been taken.
    void tick(MonotonicTime now);
    // next is when tick has something to do, and never when it could not.
    std::optional<MonotonicTime> next(MonotonicTime now) const;

    // drop takes what was queued and tells none of it, nor what waits, so that the
    // next sync reads everything anew. The causes still hear of it. The outputs
    // are told with outputs, since they are of no collection.
    void drop(const EventQueue::Taken &taken, bool outputs, MonotonicTime now);
    // event drops, and clears the causes where Causes says so.
    void event(Motion::Event event, const EventQueue::Taken &taken, MonotonicTime now);

    Causes &causes() { return causes_; }

private:
    // Still is a volume or a whole place, and the command that its last signal
    // was of, as far as that could be told then.
    struct Still {
        Thing thing;
        std::vector<double> values;
        std::string hint;
        bool operator==(const Still &other) const { return thing == other.thing && values == other.values; }
    };
    using Settled = Settle<Still>::Settled;
    static constexpr std::size_t kMostWaiting = 300; // ten seconds of the rate

    static Seen seenOf(const Settled &settled);
    void reset(bool outputs);
    void one(const Raised &r, MonotonicTime now);
    void item(const Raised &r, MonotonicTime now);
    void compare(When lost, MonotonicTime now);
    void tell(Seen seen, When raised, MonotonicTime now); // decides its cause
    void emit(Seen seen, MonotonicTime now);
    // settle holds a change; before is nothing when there was none.
    void settle(const Thing &thing, std::optional<std::vector<double>> before, std::vector<double> value, const Raised &r,
                MonotonicTime now);
    // leave sends it, if it may be told. It is false when the rate refuses.
    bool leave(const Seen &seen, MonotonicTime now);
    void narrow(const std::set<std::pair<std::string, Row>> &lost);
    void read(const Wanted &before, MonotonicTime now);

    World &world_;
    WatchState state_;
    Causes causes_;
    Settle<Still> settle_;
    RateLimit rate_{kEventsPerSecond, kEventBurst};
    std::deque<Seen> waiting_; // for the rate, with their causes; one for each thing and cause in a row
    bool turn_ = false;        // of what settled, when both wait
    bool dropping_ = false;    // what waits, since it was last empty
    Wanted wanted_;
    bool outputs_ = false;             // See outputs is on
    bool scened_ = false;              // the program scene was read
    std::set<std::string> here_;       // the UUIDs of the last inventory
    std::set<std::string> media_;      // of them
    std::set<std::string> told_;       // media whose start was told since its baseline
    std::uint64_t seq_ = 0;
};

} // namespace charmy

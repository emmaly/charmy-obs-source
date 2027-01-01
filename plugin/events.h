// SPDX-License-Identifier: GPL-2.0-or-later
// OBS's signals, and what Watcher asks of OBS. It lives on the UI thread. The
// handlers run on any, some inside OBS's locks: each copies plain values into
// a queue, and calls nothing of OBS's that takes a lock. No strong reference to
// a source outlives a call.
#pragma once

#include "core/watcher.h"

#include <obs-frontend-api.h>
#include <obs.hpp>

#include <QTimer>

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace charmy {

class Events final : private Watcher::World {
public:
    struct Host {
        std::function<void()> post;  // one drain to the UI thread, from any
        std::function<void()> drain; // the same, now
        std::function<Watcher::Now()> now;
        std::function<void(const wire::Event &)> send;
    };

    explicit Events(Host host);
    ~Events() override { stop(); }

    void frontend(obs_frontend_event event) noexcept;
    // drain takes what was raised, with an inventory that is not stale, and tells
    // what is due.
    void drain() noexcept;
    void later(std::chrono::milliseconds by) noexcept; // drains then, with nothing taken yet
    void sync() noexcept; // after each change of what Now gives, or of the permissions
    // anew drops all that waits, but for the outputs when those go on, for a new
    // baseline, and syncs.
    void anew(bool outputs = false) noexcept;
    void happened(Motion::Event event) noexcept; // the same, and clears the causes where Causes says so
    void stop() noexcept; // after it, no handler runs, and nothing is posted

    Causes &causes() { return watcher_.causes(); }

private:
    struct Connection {
        OBSWeakSourceAutoRelease source;
        unsigned what = 0; // its signals
    };

    Watcher::Now now() override { return host_.now(); }
    void connect(const Wanted &wanted) override;
    std::string program() override;
    std::optional<bool> muted(const std::string &source) override;
    std::optional<double> volume(const std::string &source) override;
    std::optional<Watcher::TextNow> text(const std::string &source) override;
    std::optional<bool> playing(const std::string &source) override;
    std::optional<bool> enabled(const std::string &source, const std::string &filter) override;
    std::vector<Watcher::ItemNow> items(const std::string &holder) override;
    std::optional<ItemPlace> place(const std::string &holder, std::int64_t item, const std::string &source) override;
    void send(const wire::Event &event) override { host_.send(event); }
    void full() override;

    void take(MonotonicTime now);
    void arm() noexcept;
    template <class F> void guardedTake(const char *where, F f) noexcept;
    static void disconnect(const Connection &connection) noexcept;

    const Host host_;
    Watcher watcher_{*this};
    std::map<std::string, Connection> connections_; // by UUID
    QTimer timer_; // while something waits to be told
    bool stopped_ = false;
};

} // namespace charmy

// SPDX-License-Identifier: GPL-2.0-or-later
// Runs the server's commands in OBS.
#pragma once

#include "core/activity.h"
#include "core/cause.h"
#include "core/commandrate.h"
#include "core/motion.h"
#include "core/run.h"
#include "core/suspend.h"
#include "core/wire.h"
#include "plugin/outputs.h"
#include "plugin/scenes.h"

#include <obs-frontend-api.h>

#include <QTimer>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>

namespace charmy {

// Runner reads a command on the network thread, and does everything else on the
// UI thread. Nothing is kept from one command to the next but a transition to
// put back, where each output is, and what moves.
class Runner final : private Stage, private Motion::World {
public:
    // Host is the plugin. post and send may be called on both threads, and the
    // rest only on the UI's.
    struct Host {
        std::function<void(std::function<void()>)> post; // to the UI thread, without waiting
        std::function<void(std::uint64_t session, std::string frame)> send;
        std::function<bool()> over;
        std::function<bool(std::uint64_t session)> holds;
        std::function<const Permissions &()> permissions;
        std::function<std::optional<Look>()> look;
        std::function<std::uint64_t()> generation; // another one, once a look may be out of date
        std::function<const ResolvedInventory *()> known; // for a name only
        std::function<void(Activity::Entry)> record;
        std::function<Causes &()> causes;
    };

    explicit Runner(Host host);

    void onCommand(std::uint64_t session, const wire::Incoming &in, const Came &came) noexcept; // on the network thread

    // event takes every one. whole is whether OBS has a whole scene collection.
    void event(obs_frontend_event event, bool whole) {
        outputs_.event(event);
        scenes_.event(event, whole);
    }
    void narrowed() noexcept; // after every change of the permissions, before anything else
    void happened(Motion::Event event) noexcept; // and stop tells of the exit
    void stop() noexcept {
        happened(Motion::Event::Exit);
        scenes_.stop();
    }

private:
    bool over() const override { return host_.over() || scenes_.closing(); }
    bool holds(std::uint64_t session) const override { return host_.holds(session); }
    std::chrono::nanoseconds asleep() const override { return asleepFor(readClocks); }
    const Permissions &permissions() const override { return host_.permissions(); }
    std::optional<Look> look() override { return host_.look(); }
    std::optional<wire::Code> act(const Place &place, const std::string &id) override;
    std::uint64_t generation() const override { return host_.generation(); }
    std::variant<Readings, wire::Code> read(const Place &place) override;
    std::optional<wire::Code> prepare(const Place &place) override;
    bool set(const Place &place, const Motion::Values &values, const std::string &id) override;

    std::optional<wire::Code> perform(const Place &place, const std::string &id);
    void expect(const Place &place, const std::string &id); // what it brings after the call
    void watch() noexcept;
    void answer(std::uint64_t session, const std::string &id, std::optional<wire::Code> code);
    void refused(const wire::Command &in, wire::Code code);
    void onUi(const Queued &queued, Activity::Entry entry);

    const Host host_;
    CommandRate rate_; // the network thread's
    Scenes scenes_;    // the UI thread's, as is what follows
    Outputs outputs_;
    Motion motion_;
    QTimer timer_; // while something moves
};

} // namespace charmy

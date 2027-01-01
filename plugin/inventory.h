// SPDX-License-Identifier: GPL-2.0-or-later
// What OBS has in its scene collection now. Everything here is called on the
// UI thread, and no source is held after a call returns.
#pragma once

#include "core/report.h"

#include <obs-frontend-api.h>
#include <obs.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace charmy {

// TransitionList is OBS's transitions, and holds them until it goes.
struct TransitionList {
    obs_frontend_source_list list{};
    TransitionList() { obs_frontend_get_transitions(&list); }
    TransitionList(const TransitionList &) = delete;
    TransitionList &operator=(const TransitionList &) = delete;
    ~TransitionList() { obs_frontend_source_list_free(&list); }
};

// Watch learns that the inventory may have changed. OBS calls it on any
// thread, and all it does then is set a flag and count.
class Watch {
public:
    Watch() = default;
    Watch(const Watch &) = delete;
    Watch &operator=(const Watch &) = delete;
    ~Watch() { stop(); }

    void start();
    // forgetScenes disconnects from every scene and group.
    void forgetScenes() noexcept;
    void stop() noexcept; // after it, no handler runs

    static void mark();
    static bool take(); // whether anything was marked since
    static bool marked(); // the same, and it stays
    // generation is another one after each mark, for whoever may not take it.
    static std::uint64_t generation();

    // scenes makes these the scenes and groups watched.
    void scenes(const std::vector<OBSSourceAutoRelease> &now);

private:
    static void disconnect(obs_weak_source_t *scene) noexcept;

    bool started_ = false;
    std::map<std::string, OBSWeakSourceAutoRelease> scenes_; // by UUID
};

// collect reads the main canvas. Every scene, every group, and every input is
// in it once. An input that only another canvas's scenes and groups hold is
// left out, as those scenes and groups are. It gives nothing when something
// went wrong on the way, and then it is to be tried again.
std::optional<Inventory> collect(const std::string &collection, Watch &watch);

} // namespace charmy

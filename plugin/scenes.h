// SPDX-License-Identifier: GPL-2.0-or-later
// Switching scenes, and putting the streamer's transition back. It lives on the
// UI thread, and no OBS reference outlives a call.
#pragma once

#include "core/command.h"
#include "core/output.h"
#include "core/transition.h"

#include <obs-frontend-api.h>

#include <QObject>
#include <QTimer>

#include <optional>
#include <string>

namespace charmy {

// takeUuid gives a scene's UUID, or empty, and releases the scene.
std::string takeUuid(obs_source_t *scene);

class Scenes final : public QObject {
public:
    Scenes();

    // Each gives why nothing was done, or nothing for ok.
    std::optional<wire::Code> switchTo(const Place &place);
    std::optional<wire::Code> preview(const Place &place);
    std::optional<wire::Code> transition(const Place &place);

    void event(obs_frontend_event event, bool whole); // whole: OBS has a whole collection
    void stop() noexcept;                             // nothing is put back after
    bool closing() const { return exit_.closing(); }  // OBS was asked to close, and may

    bool eventFilter(QObject *watched, QEvent *event) override; // of OBS's main window

private:
    void tick();
    void settle();    // puts back what is due
    void finishNow(); // before OBS saves the collection
    void apply(const TransitionSet &set, bool still); // still: no transition runs
    void restore(const TransitionSet &set, bool still);
    void watch();

    TransitionRestore restore_;
    ExitGuard exit_;
    QTimer timer_; // while there is something to put back, or OBS may be closing
};

} // namespace charmy

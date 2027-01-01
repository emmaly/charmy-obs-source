// SPDX-License-Identifier: GPL-2.0-or-later
// Studio mode, recording, the replay buffer, the virtual camera, and streaming.
// It lives on the UI thread.
#pragma once

#include "core/command.h"
#include "core/output.h"

#include <obs-frontend-api.h>

#include <optional>

namespace charmy {

class Outputs {
public:
    void event(obs_frontend_event event); // every one, whatever else OBS is doing

    // act gives why nothing was done, or nothing for ok. An output already as
    // asked, or on its way there, is ok. OBS may say in a dialog that it cannot
    // start one, and then this returns when the dialog is closed. A start soon
    // after one that failed, or after a stop, is Failed, and OBS is not called.
    std::optional<wire::Code> act(const Place &place);
    // called tells whether the last act called OBS, whatever came of it.
    bool called() const;

private:
    OutputState stream_, record_, replay_, camera_;
};

} // namespace charmy

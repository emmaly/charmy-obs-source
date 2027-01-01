// SPDX-License-Identifier: GPL-2.0-or-later
// Charmy for OBS
// Copyright (C) 2026 Emmaly
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
// FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
// details.
//
// You should have received a copy of the GNU General Public License along with
// this program. If not, see <https://www.gnu.org/licenses/>.

#include "plugin/controller.h"
#include "plugin/guard.h"

#include <obs-module.h>
#include <util/platform.h>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("charmy-obs", "en-US")
OBS_MODULE_AUTHOR("Emmaly")

const char *obs_module_name(void) { return "Charmy"; }
const char *obs_module_description(void) { return obs_module_text("Description"); }

namespace {
std::unique_ptr<charmy::Controller> controller;

void load() {
    const std::unique_ptr<char, void (*)(char *)> path(obs_module_config_path(""), [](char *p) { bfree(p); });
    if (!path || os_mkdirs(path.get()) == MKDIR_ERROR) {
        blog(LOG_ERROR, "[charmy-obs] the config folder could not be made");
        return;
    }
    // OBS's paths are UTF-8, which a plain char path is not on Windows.
    const std::string_view utf8(path.get());
    controller = std::make_unique<charmy::Controller>(std::filesystem::path(std::u8string(utf8.begin(), utf8.end())));
    blog(LOG_INFO, "[charmy-obs] version %s loaded", CHARMY_VERSION);
}
} // namespace

bool obs_module_load(void) { return charmy::guarded("loading", load) && controller; }

void obs_module_unload(void) {
    charmy::guarded("unloading", [] { controller.reset(); });
}

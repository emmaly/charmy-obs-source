// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/opacity.h"

#include <algorithm>
#include <cmath>

namespace charmy {

namespace {

double held(double opacity) { return std::isnan(opacity) ? 100 : std::clamp(opacity, 0.0, 100.0); }

} // namespace

OpacityChoice opacityChoice(const std::vector<SeenFilter> &filters) {
    OpacityChoice out{OpacityChoice::Do::Create};
    for (std::size_t i = 0; i < filters.size(); ++i) {
        const SeenFilter &f = filters[i];
        if (f.name != kOpacityFilter) continue;
        const bool old = f.id == kOldOpacityKind;
        if (out.what != OpacityChoice::Do::Create || (!old && f.id != kOpacityKind)) return {};
        out = {OpacityChoice::Do::Reuse, i, old};
    }
    return out;
}

double opacityFromSetting(double setting, bool percent) { return held(percent ? setting : setting * 100); }
double opacityToSetting(double opacity, bool percent) { return percent ? std::round(held(opacity)) : held(opacity) / 100; }

} // namespace charmy

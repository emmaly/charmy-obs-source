// SPDX-License-Identifier: GPL-2.0-or-later
// Which filter holds a source's opacity, and what its setting means. OBS has no
// plain opacity of a source, so a Color Correction filter with one name does
// it. Nothing here calls OBS.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace charmy {

inline constexpr char kOpacityFilter[] = "Charmy opacity"; // its exact name
inline constexpr char kOpacityKind[] = "color_filter_v2";  // what is made
inline constexpr char kOldOpacityKind[] = "color_filter";  // version 1

struct SeenFilter {
    std::string name;
    std::string id; // with its version
};

// OpacityChoice is what to do with a source's filters. Nothing else on the
// source is ever changed.
struct OpacityChoice {
    enum class Do { Create, Reuse, Refuse };
    Do what = Do::Refuse;
    std::size_t index = 0; // of the one to reuse
    bool percent = false;  // its setting is a whole number from 0 to 100, and else it is from 0 to 1
};

// opacityChoice looks at every filter of the source. Two with the name, one of
// another kind, and one of a version that is not known are refused.
OpacityChoice opacityChoice(const std::vector<SeenFilter> &filters);

// An opacity is from 0 to 100, and what is outside is held to it.
double opacityFromSetting(double setting, bool percent);
double opacityToSetting(double opacity, bool percent);

} // namespace charmy

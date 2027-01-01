// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/opacity.h"
#include "tests/check.h"

#include <cmath>
#include <limits>

using namespace charmy;
using Do = OpacityChoice::Do;

TEST(none_is_made) {
    CHECK(opacityChoice({}).what == Do::Create);
    // Other filters, of the same kind too, are never taken, however near the name.
    for (const char *name : {"Color Correction", "charmy opacity", "Charmy Opacity", "Charmy opacity ", " Charmy opacity", "Charmy opacity 2", ""})
        for (const char *id : {"color_filter_v2", "color_filter", "blur"}) CHECK(opacityChoice({{name, id}}).what == Do::Create);
}

TEST(the_one_named_is_reused) {
    const OpacityChoice two = opacityChoice({{"Blur", "blur"}, {"Color", "color_filter_v2"}, {"Charmy opacity", "color_filter_v2"}});
    CHECK(two.what == Do::Reuse && two.index == 2 && !two.percent);
    const OpacityChoice one = opacityChoice({{"Charmy opacity", "color_filter"}, {"Color", "color_filter_v2"}});
    CHECK(one.what == Do::Reuse && one.index == 0 && one.percent);
}

TEST(another_kind_is_refused) {
    for (const char *id : {"blur", "color_filter_v3", "color_filter_v", "color_filter_v22", "Color_filter", "chroma_key_filter_v2", ""})
        CHECK(opacityChoice({{"Charmy opacity", id}}).what == Do::Refuse);
}

// A script may make two, and neither is the one.
TEST(two_are_refused) {
    for (const char *id : {"color_filter_v2", "color_filter", "blur"}) {
        CHECK(opacityChoice({{"Charmy opacity", "color_filter_v2"}, {"Charmy opacity", id}}).what == Do::Refuse);
        CHECK(opacityChoice({{"Charmy opacity", id}, {"x", "y"}, {"Charmy opacity", "color_filter_v2"}}).what == Do::Refuse);
    }
}

TEST(a_setting_means_what_its_version_says) {
    CHECK(opacityFromSetting(0.4, false) == 40 && opacityFromSetting(40, true) == 40);
    CHECK(opacityFromSetting(1, false) == 100 && opacityFromSetting(1, true) == 1 && opacityFromSetting(0, true) == 0);
    CHECK(opacityToSetting(40, false) == 0.4 && opacityToSetting(40, true) == 40);
    CHECK(opacityToSetting(0, false) == 0 && opacityToSetting(100, false) == 1 && opacityToSetting(100, true) == 100);
    // Version 1 holds a whole number, and the nearest one is set.
    CHECK(opacityToSetting(40.4, true) == 40 && opacityToSetting(40.5, true) == 41 && opacityToSetting(99.9, true) == 100);
}

TEST(what_is_outside_is_held) {
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    for (const bool percent : {false, true}) {
        CHECK(opacityFromSetting(-5, percent) == 0 && opacityFromSetting(500, percent) == 100);
        CHECK(opacityFromSetting(-inf, percent) == 0 && opacityFromSetting(inf, percent) == 100);
        CHECK(opacityFromSetting(nan, percent) == 100); // as if there were none
        CHECK(opacityToSetting(-5, percent) == 0 && opacityToSetting(-inf, percent) == 0);
        CHECK(opacityToSetting(500, percent) == (percent ? 100 : 1) && opacityToSetting(inf, percent) == (percent ? 100 : 1));
        CHECK(opacityToSetting(nan, percent) == (percent ? 100 : 1));
    }
}

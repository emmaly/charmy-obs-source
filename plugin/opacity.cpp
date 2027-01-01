// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/opacity.h"

#include "core/opacity.h"
#include "plugin/guard.h"

#include <obs.hpp>

#include <string>
#include <utility>
#include <vector>

namespace charmy {

namespace {

using wire::Code;
using Do = OpacityChoice::Do;

constexpr const char *kSetting = "opacity"; // in both versions

std::string text(const char *s) { return s ? std::string(s) : std::string(); }

// Found is the source's filters, held for the call, and what to do with them.
struct Found {
    std::vector<OBSSourceAutoRelease> filters;
    OpacityChoice choice; // to refuse, when they could not all be read

    explicit Found(obs_source_t *source) {
        // OBS's list is locked while it calls this, and OBS is C, so it only
        // takes references and throws nothing.
        struct Walk {
            std::vector<OBSSourceAutoRelease> &found;
            bool ok = true;
        } walk{filters};
        obs_source_enum_filters(
            source,
            [](obs_source_t *, obs_source_t *filter, void *to) {
                Walk &w = *static_cast<Walk *>(to);
                w.ok = w.ok && guarded("reading filters", [&] {
                    OBSSourceAutoRelease ref = obs_source_get_ref(filter);
                    if (ref) w.found.push_back(std::move(ref));
                });
            },
            &walk);
        if (!walk.ok) return;
        std::vector<SeenFilter> seen;
        for (obs_source_t *filter : filters) seen.push_back({text(obs_source_get_name(filter)), text(obs_source_get_id(filter))});
        choice = opacityChoice(seen);
    }

    // filter is the one to reuse, or null.
    obs_source_t *filter() const { return choice.what == Do::Reuse ? filters[choice.index].Get() : nullptr; }
};

double read(obs_source_t *filter, bool percent) {
    const OBSDataAutoRelease now = obs_source_get_settings(filter);
    return opacityFromSetting(percent ? static_cast<double>(obs_data_get_int(now, kSetting)) : obs_data_get_double(now, kSetting), percent);
}

void write(obs_data_t *to, double opacity, bool percent) {
    const double setting = opacityToSetting(opacity, percent);
    if (percent) obs_data_set_int(to, kSetting, static_cast<long long>(setting));
    else obs_data_set_double(to, kSetting, setting);
}

void set(obs_source_t *filter, double opacity, bool percent) {
    const OBSDataAutoRelease only = obs_data_create();
    write(only, opacity, percent);
    obs_source_update(filter, only);
}

std::optional<Code> make(obs_source_t *source) {
    const OBSDataAutoRelease settings = obs_data_create();
    write(settings, 100, false);
    const OBSSourceAutoRelease filter = obs_source_create(kOpacityKind, kOpacityFilter, settings, nullptr);
    // OBS makes an empty input of a kind it does not have.
    if (!filter || obs_source_get_type(filter) != OBS_SOURCE_TYPE_FILTER) return Code::Failed;
    obs_source_filter_add(source, filter);
    const Found after(source); // OBS does not say whether it took it
    if (after.filter() == filter.Get()) return std::nullopt;
    for (obs_source_t *other : after.filters)
        if (other == filter.Get()) obs_source_filter_remove(source, filter);
    return Code::Failed;
}

} // namespace

std::variant<double, Code> readOpacity(obs_source_t *source) {
    if (!(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO)) return Code::Failed; // nothing to see
    const Found found(source);
    if (found.choice.what == Do::Refuse) return Code::Failed;
    obs_source_t *filter = found.filter();
    return filter && obs_source_enabled(filter) ? read(filter, found.choice.percent) : 100.0;
}

std::optional<Code> prepareOpacity(obs_source_t *source) {
    const Found found(source);
    if (found.choice.what == Do::Refuse) return Code::Failed;
    obs_source_t *filter = found.filter();
    if (!filter) return make(source);
    if (obs_source_enabled(filter)) return std::nullopt;
    set(filter, 100, found.choice.percent); // as it looks with the filter off
    obs_source_set_enabled(filter, true);
    return std::nullopt;
}

bool setOpacity(obs_source_t *source, double opacity) {
    const Found found(source);
    obs_source_t *filter = found.filter();
    if (!filter) return false;
    set(filter, opacity, found.choice.percent);
    return true;
}

} // namespace charmy

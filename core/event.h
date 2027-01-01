// SPDX-License-Identifier: GPL-2.0-or-later
// Which changes in OBS may be told, and what each may say. Nothing here calls
// OBS. The authority is obsbridge/events.go in CharmCrafterLite.
#pragma once

#include "core/permissions.h"
#include "core/report.h"
#include "core/wire.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace charmy {

// EventKind is one change that can be told, in the order of events.json.
enum class EventKind {
    SceneChanged,
    SourceShown,
    SourceHidden,
    Muted,
    Unmuted,
    VolumeChanged,
    TextChanged,
    Moved,
    OrderChanged,
    FilterEnabled,
    FilterDisabled,
    MediaStarted,
    MediaEnded,
    StreamStarted,
    StreamStopped,
    RecordingStarted,
    RecordingStopped,
    RecordingPaused,
    RecordingResumed,
    ReplaySaved,
    VirtualCamStarted,
    VirtualCamStopped,
    StudioEnabled,
    StudioDisabled,
    Count
};

inline constexpr std::size_t kEventKindCount = static_cast<std::size_t>(EventKind::Count);

// kEventRows is the one place that says which row an event needs. The build
// fails when an event is missing here.
inline constexpr std::array<std::pair<EventKind, Row>, kEventKindCount> kEventRows{{
    {EventKind::SceneChanged, Row::SeeScenes},
    {EventKind::SourceShown, Row::SeeSources},
    {EventKind::SourceHidden, Row::SeeSources},
    {EventKind::Muted, Row::SeeAudio},
    {EventKind::Unmuted, Row::SeeAudio},
    {EventKind::VolumeChanged, Row::SeeAudio},
    {EventKind::TextChanged, Row::SeeText},
    {EventKind::Moved, Row::SeeSources},
    {EventKind::OrderChanged, Row::SeeSources},
    {EventKind::FilterEnabled, Row::SeeFilters},
    {EventKind::FilterDisabled, Row::SeeFilters},
    {EventKind::MediaStarted, Row::SeeMedia},
    {EventKind::MediaEnded, Row::SeeMedia},
    {EventKind::StreamStarted, Row::SeeOutputs},
    {EventKind::StreamStopped, Row::SeeOutputs},
    {EventKind::RecordingStarted, Row::SeeOutputs},
    {EventKind::RecordingStopped, Row::SeeOutputs},
    {EventKind::RecordingPaused, Row::SeeOutputs},
    {EventKind::RecordingResumed, Row::SeeOutputs},
    {EventKind::ReplaySaved, Row::SeeOutputs},
    {EventKind::VirtualCamStarted, Row::SeeOutputs},
    {EventKind::VirtualCamStopped, Row::SeeOutputs},
    {EventKind::StudioEnabled, Row::SeeOutputs},
    {EventKind::StudioDisabled, Row::SeeOutputs},
}};

namespace detail {
constexpr bool everyEventHasARow() {
    for (std::size_t i = 0; i < kEventKindCount; ++i)
        if (kEventRows[i].first != static_cast<EventKind>(i) || !validRow(kEventRows[i].second) || isChange(kEventRows[i].second))
            return false;
    return true;
}
} // namespace detail

static_assert(detail::everyEventHasARow(), "every EventKind needs its own line in kEventRows, in order, with a See row");

// rowFor is Row::Count, which allows nothing, for a kind that does not exist.
constexpr Row rowFor(EventKind kind) {
    const auto i = static_cast<std::size_t>(kind);
    return i < kEventKindCount ? kEventRows[i].second : Row::Count;
}

// The keys are those of EventKinds in obsbridge/events.go.
std::string_view key(EventKind kind); // "" for a kind that does not exist

// supportedEvents is the key of every kind, in order.
std::vector<std::string> supportedEvents();

// Seen is a change as it was seen in OBS, before anything says that it may be
// told. What its kind does not use is ignored.
struct Seen {
    EventKind kind = EventKind::Count;
    std::string source; // a UUID: the source, the scene that is now on, or the scene or group whose order changed
    std::string holder; // a UUID, with item: where it was shown, hidden, or moved
    std::string from;   // a UUID: the scene that was on
    std::string filter; // a UUID
    std::int64_t item = 0;
    std::string text, previous;
    std::optional<double> volume, previousVolume; // percents
    std::optional<double> x, y;                   // pixels
    std::string cause;                            // a command's ID, or empty
    // The sources in the scene or group whose order changed, by UUID, in order,
    // with those that are not allowed: tellable leaves them out.
    std::vector<std::string> before, after;
};

// eventText is eventText in obsbridge/events.go with its cut: cleanText, with
// U+2028 and U+2029 as line breaks, no bidirectional controls, and at most
// kMaxText characters.
std::string eventText(std::string_view s);

// tellable is the one gate: nothing else builds an event frame. live is the
// live value, on the UI thread, when the event leaves. The inventory is the
// active collection's, whose ID is collection; an output's event needs neither.
// An event says only what its row allows of its item, and nothing at all when
// its item is not allowed, is not here, or is not one the row is about.
//
// - Where an item is (a scene's or group's name) comes with the allowed item.
// - The scene that was on is blank unless See scenes allows it too.
// - A change of order is of the sources in it that See sources allows.
// - A text or a volume that would say the same as the one before is nothing.
//
// The caller sets seq.
[[nodiscard]] std::optional<wire::Event> tellable(const Seen &seen, const Permissions &live, const ResolvedInventory &inventory,
                                                  const std::string &collection);

// orderTold says whether the order of allowed sources changed. A source that
// came, went, or is there another number of times is left out, since that
// is no change of order.
[[nodiscard]] bool orderTold(const std::vector<std::string> &before, const std::vector<std::string> &after);

} // namespace charmy

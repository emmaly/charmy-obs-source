// SPDX-License-Identifier: GPL-2.0-or-later
// What the streamer lets Charmy see and change. Everything starts Off, and
// only the plugin's own window changes it.
#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace charmy {

// Row is one permission row. The order and keys are those of SeeRows then
// ChangeRows in CharmCrafterLite's obsbridge/wire.go.
enum class Row {
    // See
    SeeScenes,
    SeeSources,
    SeeAudio,
    SeeText,
    SeeFilters,
    SeeMedia,
    SeeOutputs,
    // Change
    SwitchScenes,
    Show,
    Text,
    Transform,
    Order,
    Lock,
    Audio,
    Filters,
    Media,
    Refresh,
    Studio,
    Record,
    Replay,
    VirtualCam,
    StreamStart,
    StreamStop,
    Count
};

inline constexpr std::size_t kRowCount = static_cast<std::size_t>(Row::Count);

constexpr bool validRow(Row r) { return static_cast<std::size_t>(r) < kRowCount; }
constexpr bool isChange(Row r) { return r >= Row::SwitchScenes && validRow(r); }

// itemised tells rows about scenes and sources (Off, Chosen, or All, for each
// scene collection) from on/off rows (Off or All, for every collection).
constexpr bool itemised(Row r) { return validRow(r) && r != Row::SeeOutputs && r < Row::Studio; }

std::string_view key(Row r); // "" for a row that does not exist
std::optional<Row> fromKey(std::string_view key);

// Operation is one thing a flow's OBS step can do.
enum class Operation {
    SwitchScene,
    PreviewScene,
    Transition,
    Show,
    Hide,
    ToggleShow,
    Text,
    Opacity,
    Position,
    Scale,
    Rotate,
    OrderTop,
    OrderBottom,
    OrderUp,
    OrderDown,
    OrderAbove,
    OrderBelow,
    Lock,
    Unlock,
    Mute,
    Unmute,
    ToggleMute,
    Volume,
    FilterOn,
    FilterOff,
    FilterToggle,
    MediaPlay,
    MediaPause,
    MediaStop,
    MediaRestart,
    Refresh,
    StudioOn,
    StudioOff,
    RecordStart,
    RecordStop,
    RecordPause,
    RecordResume,
    RecordChapter,
    ReplayStart,
    ReplayStop,
    ReplaySave,
    VirtualCamOn,
    VirtualCamOff,
    StreamStart,
    StreamStop,
    Count
};

inline constexpr std::size_t kOperationCount = static_cast<std::size_t>(Operation::Count);

// kOperationRows is the one place that says which row an operation needs. The
// build fails when an operation is missing here.
inline constexpr std::array<std::pair<Operation, Row>, kOperationCount> kOperationRows{{
    {Operation::SwitchScene, Row::SwitchScenes},
    {Operation::PreviewScene, Row::SwitchScenes},
    {Operation::Transition, Row::SwitchScenes},
    {Operation::Show, Row::Show},
    {Operation::Hide, Row::Show},
    {Operation::ToggleShow, Row::Show},
    {Operation::Text, Row::Text},
    {Operation::Opacity, Row::Transform},
    {Operation::Position, Row::Transform},
    {Operation::Scale, Row::Transform},
    {Operation::Rotate, Row::Transform},
    {Operation::OrderTop, Row::Order},
    {Operation::OrderBottom, Row::Order},
    {Operation::OrderUp, Row::Order},
    {Operation::OrderDown, Row::Order},
    {Operation::OrderAbove, Row::Order},
    {Operation::OrderBelow, Row::Order},
    {Operation::Lock, Row::Lock},
    {Operation::Unlock, Row::Lock},
    {Operation::Mute, Row::Audio},
    {Operation::Unmute, Row::Audio},
    {Operation::ToggleMute, Row::Audio},
    {Operation::Volume, Row::Audio},
    {Operation::FilterOn, Row::Filters},
    {Operation::FilterOff, Row::Filters},
    {Operation::FilterToggle, Row::Filters},
    {Operation::MediaPlay, Row::Media},
    {Operation::MediaPause, Row::Media},
    {Operation::MediaStop, Row::Media},
    {Operation::MediaRestart, Row::Media},
    {Operation::Refresh, Row::Refresh},
    {Operation::StudioOn, Row::Studio},
    {Operation::StudioOff, Row::Studio},
    {Operation::RecordStart, Row::Record},
    {Operation::RecordStop, Row::Record},
    {Operation::RecordPause, Row::Record},
    {Operation::RecordResume, Row::Record},
    {Operation::RecordChapter, Row::Record},
    {Operation::ReplayStart, Row::Replay},
    {Operation::ReplayStop, Row::Replay},
    {Operation::ReplaySave, Row::Replay},
    {Operation::VirtualCamOn, Row::VirtualCam},
    {Operation::VirtualCamOff, Row::VirtualCam},
    {Operation::StreamStart, Row::StreamStart},
    {Operation::StreamStop, Row::StreamStop},
}};

namespace detail {
// A forgotten line leaves a zeroed entry at the end, which names the wrong
// operation and a See row.
constexpr bool everyOperationHasARow() {
    for (std::size_t i = 0; i < kOperationCount; ++i)
        if (kOperationRows[i].first != static_cast<Operation>(i) || !isChange(kOperationRows[i].second)) return false;
    return true;
}
constexpr bool everyChangeRowHasAnOperation() {
    for (std::size_t i = 0; i < kRowCount; ++i) {
        bool found = !isChange(static_cast<Row>(i));
        for (const auto &entry : kOperationRows) found = found || entry.second == static_cast<Row>(i);
        if (!found) return false;
    }
    return true;
}
} // namespace detail

static_assert(detail::everyOperationHasARow(), "every Operation needs its own line in kOperationRows, in order");
static_assert(detail::everyChangeRowHasAnOperation(), "every change Row needs an Operation");

constexpr std::optional<Row> rowFor(Operation op) {
    const auto i = static_cast<std::size_t>(op);
    if (i >= kOperationCount) return std::nullopt;
    return kOperationRows[i].second;
}

// The keys are those of Ops in CharmCrafterLite's obsbridge/ops.go.
std::string_view key(Operation op); // "" for an operation that does not exist
std::optional<Operation> operationFromKey(std::string_view key);

enum class Choice { Off, Chosen, All };

// Limits that keep a saved file under kMaxPermissionsBytes.
inline constexpr std::size_t kMaxPermissionsBytes = std::size_t{4} << 20;
inline constexpr std::size_t kMaxCollections = 256;
inline constexpr std::size_t kMaxNameBytes = 1024;
inline constexpr std::size_t kMaxIdBytes = 64;
inline constexpr std::size_t kMaxServerBytes = 512;
inline constexpr std::size_t kMaxRowItems = 500;  // chosen in one row, as on the wire
inline constexpr std::size_t kMaxChosen = 20'000; // chosen in all

struct LoadResult;

// Permissions is a plain value with no locking. The UI thread owns the one
// that changes, the live value. Every command is checked against the live
// value, on the UI thread, when it runs, so narrowing takes effect before the
// window's click returns. Other threads read only a Snapshot they were
// handed, every report takes a fresh one, and no command is ever checked
// against one.
class Permissions {
public:
    using Snapshot = std::shared_ptr<const Permissions>;

    struct Collection {
        std::string id;
        std::string name;
    };

    // load reads what save wrote. The result is not bound, so it allows
    // nothing until bindChannel. On any error every choice is Off, it is
    // paused, since the file may have said so, and error says why: move the bad file aside (keepBadFileAside) before saving over
    // it. A row key it does not know is ignored, and is not written back.
    [[nodiscard]] static LoadResult load(const std::string &bytes);
    std::string save() const;
    Snapshot snapshot() const { return std::make_shared<const Permissions>(*this); }

    // bindChannel links to a channel's user ID on one server. The server is its
    // origin: http or https, a lowercase host, and the port when there is one.
    // Both count, since a server can claim any channel ID. For any pair but
    // the stored one it sets every choice to Off, forgets the chosen items
    // and the collection IDs (so ask for those again), and returns true (a
    // first bind returns true only when there was something to clear). A
    // server or ID that is not usable unbinds. Pause is kept.
    bool bindChannel(const std::string &serverOrigin, const std::string &channelId);
    // unbind allows nothing until the stored server and channel are bound again.
    void unbind() { bound_ = false; }
    bool bound() const { return bound_; } // never saved: false after every load
    const std::string &server() const { return server_; } // both stay after unbind
    const std::string &channel() const { return channel_; }

    // collectionId gives the plugin's own ID for a scene collection, making
    // one, with nothing allowed, for a new name. It is "" when the name is
    // not usable (empty, not UTF-8, holding a NUL, or too long), when there
    // are too many collections, or when the system has no randomness.
    std::string collectionId(const std::string &name);
    // collectionRenamed keeps the renamed collection's ID and grants. OBS
    // refuses a rename onto a live collection, so anything kept under the new
    // name is stale and is forgotten, even when the old name is not known. A
    // rename told twice forgets the grants. So does an unusable new name.
    void collectionRenamed(const std::string &from, const std::string &to);
    // collectionRemoved forgets the grants, so a later collection with the
    // same name starts with nothing allowed.
    void collectionRemoved(const std::string &name);
    std::vector<Collection> collections() const;
    // These look and make nothing. They give null for one that is not known,
    // and what they point at is used before anything changes.
    const std::string *collectionName(const std::string &id) const;
    const std::string *knownCollection(const std::string &name) const; // its ID

    // set and choose return false and change nothing when refused: an unknown
    // row or collection, Chosen on an on/off row, an unusable UUID, or a
    // limit. On/off rows ignore the collection. Chosen items outlive a choice
    // of Off or All, and count only under Chosen.
    [[nodiscard]] bool set(const std::string &coll, Row row, Choice choice);
    [[nodiscard]] bool choose(const std::string &coll, Row row, const std::string &uuid, bool on);
    Choice choice(const std::string &coll, Row row) const;
    std::set<std::string> chosen(const std::string &coll, Row row) const;

    // allowed is the one check. It is false while paused or unbound, and for
    // an item row with an unknown collection or an empty UUID.
    bool allowed(const std::string &coll, Row row, const std::string &uuid) const;

    bool paused() const { return paused_; }
    void setPaused(bool on) { paused_ = on; }

private:
    struct RowState {
        Choice choice = Choice::Off;
        std::set<std::string> items;
    };
    using Rows = std::array<RowState, kRowCount>; // on/off rows unused in a collection, item rows in global_
    struct Entry {
        std::string id;
        std::string name;
        Rows rows;
    };

    const Entry *byId(const std::string &id) const;
    Entry *byName(const std::string &name);
    const RowState *state(const std::string &coll, Row row) const;
    RowState *state(const std::string &coll, Row row);
    std::size_t chosenCount() const;
    bool clearChoices();
    static std::string read(const std::string &bytes, Permissions &into);

    std::string server_; // set exactly when channel_ is
    std::string channel_;
    bool bound_ = false;
    bool paused_ = false;
    Rows global_;
    std::vector<Entry> entries_;
};

struct LoadResult {
    Permissions permissions;
    std::string error; // "" when loaded; otherwise keep the file aside
};

// sealPermissions adds the checksum line to a one-line JSON body. The checksum
// finds damage, such as a file cut short; it does not stop a person who can
// write the file. It is here for tests.
std::string sealPermissions(const std::string &body);

} // namespace charmy

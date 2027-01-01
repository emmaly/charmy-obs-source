// SPDX-License-Identifier: GPL-2.0-or-later
// Reading one command, and deciding whether it may run. Nothing here calls OBS.
#pragma once

#include "core/permissions.h"
#include "core/report.h"
#include "core/wire.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace charmy {

inline constexpr std::size_t kMaxText = 2000;   // characters of text
inline constexpr std::size_t kMaxChapter = 200; // characters of a chapter's name

// supportedOperations is the key of every operation, in order.
std::vector<std::string> supportedOperations();

// cleanText is CleanText in obsbridge/ops.go, byte for byte: bytes that are not
// UTF-8 are removed, then CRLF and a lone CR become LF, and every other control
// character, tab included, is removed.
std::string cleanText(std::string_view s);

// Command is a command whose arguments have been checked. What its operation
// does not take is empty.
struct Command {
    Operation op = Operation::Count;
    std::string collection; // an ID from Permissions
    std::string source;     // a UUID; empty for a transition until the caller fills it
    std::string holder;     // a UUID, set exactly when item is
    std::string filter;     // a UUID
    std::string text;       // cleaned
    std::string transition; // a name, or empty for the streamer's own choice
    std::optional<std::int64_t> item, otherItem;
    std::optional<double> value, x, y;
    bool xBy = false, yBy = false, db = false;
    std::optional<std::chrono::milliseconds> over;
};

// readCommand gives Unsupported for an operation it does not know, and BadValue
// for an argument that is missing, of the wrong type, or past a limit. An
// argument the operation does not take is ignored, as unknown fields are.
[[nodiscard]] std::variant<Command, wire::Code> readCommand(const wire::Command &in);

// isOf holds when the inventory is the collection's. One with no such ID, or
// none, has no name for it to match.
[[nodiscard]] bool isOf(const ResolvedInventory &inventory, const Permissions &live, const std::string &collection);

// refuse is the one gate: nothing in plugin/ acts on a command it did not pass.
// It says why a command may not run, or nothing. Permission comes before
// existence, so a command cannot find out which UUIDs are real. live is the
// live value, on the UI thread, when the command runs, and the inventory is the
// active collection's, whose ID is activeCollection. An inventory of any other
// collection is WrongCollection.
//
// A transition acts on the preview scene, so the caller puts that scene's UUID
// in source first. Without it, it is NotAllowed.
[[nodiscard]] std::optional<wire::Code> refuse(const Command &command, const Permissions &live, const ResolvedInventory &inventory,
                                               const std::string &activeCollection);

// refuseUnseen is the part of refuse that needs no inventory. It permits
// nothing.
[[nodiscard]] std::optional<wire::Code> refuseUnseen(const Command &command, const Permissions &live);

class Place;

// Cleared is a command that has passed refuse. Only clear makes one, and
// nothing changes it. It holds for the values it was cleared with, so it is
// used at once and never kept, so it is not copied: what runs later is cleared
// again then.
class Cleared {
public:
    Cleared(const Cleared &) = delete;
    Cleared &operator=(const Cleared &) = delete;
    Cleared(Cleared &&) noexcept = default;
    Cleared &operator=(Cleared &&) noexcept = default;
    const Command &operator*() const { return command_; }
    const Command *operator->() const { return &command_; }

private:
    friend std::variant<Cleared, wire::Code> clear(Command command, const Permissions &live, const ResolvedInventory &inventory,
                                                   const std::string &activeCollection);
    friend std::variant<Place, wire::Code> placeOf(const ResolvedInventory &inventory, const Cleared &cleared,
                                                   std::string_view programScene);
    Cleared(Command command, std::uint64_t inventory) : command_(std::move(command)), inventory_(inventory) {}
    Command command_;
    std::uint64_t inventory_; // the ID of the one it was cleared with
};

// clear gives the command cleared, or why refuse refuses it.
[[nodiscard]] std::variant<Cleared, wire::Code> clear(Command command, const Permissions &live, const ResolvedInventory &inventory,
                                                      const std::string &activeCollection);

// Place is a cleared command whose place, other item, filter, and transition
// were all found. Only placeOf makes one. A command that names an item by its
// source alone has the found holder and item put in. It is used at once, as a
// Cleared is.
class Place {
public:
    Place(const Place &) = delete;
    Place &operator=(const Place &) = delete;
    Place(Place &&) noexcept = default;
    Place &operator=(Place &&) noexcept = default;
    const Command &operator*() const { return command_; }
    const Command *operator->() const { return &command_; }
    const std::string &name() const { return name_; } // the source's, as OBS has it; empty for an on/off row

private:
    friend std::variant<Place, wire::Code> placeOf(const ResolvedInventory &inventory, const Cleared &cleared,
                                                   std::string_view programScene);
    Place(Command command, std::string name) : command_(std::move(command)), name_(std::move(name)) {}
    Command command_;
    std::string name_;
};

// placeOf finds what a cleared command acts on, or gives NotFound, and never
// something else than it names. It is NotFound in any inventory but the one it
// was cleared with.
//
// - The item is a place of the cleared source's own, exactly one, that no other
//   source has. With no holder and item, it is the one direct item of the
//   program scene (a UUID, or empty when there is none).
// - The other item is in the same holder, and is another one.
// - The filter is in the source's own list, once.
// - The transition is in the inventory's list, by its exact name.
[[nodiscard]] std::variant<Place, wire::Code> placeOf(const ResolvedInventory &inventory, const Cleared &cleared,
                                                      std::string_view programScene);

} // namespace charmy

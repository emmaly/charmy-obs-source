// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/command.h"

#include "core/json.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace charmy {

namespace {

using wire::Code;

// What an operation takes, as Ops in obsbridge/ops.go. An operation of an item
// row takes the collection as well.
enum : unsigned {
    kSource = 1,
    kPlace = 2,     // holder and item: both or neither
    kOtherItem = 4, // and then the place is required
    kFilter = 8,
    kText = 16,
    kValue = 32, // with a unit for a volume
    kAxes = 64,  // x, y, x_by, and y_by
    kOver = 128,
    kTransition = 256,
};

// With no default, the build fails when an operation is missing here.
unsigned takes(Operation op) {
    switch (op) {
    case Operation::SwitchScene: return kSource | kTransition | kOver;
    case Operation::PreviewScene: return kSource;
    case Operation::Transition: return 0;
    case Operation::Show:
    case Operation::Hide:
    case Operation::ToggleShow: return kSource | kPlace;
    case Operation::Text: return kSource | kText;
    case Operation::Opacity: return kSource | kValue | kOver;
    case Operation::Position: return kSource | kPlace | kAxes | kOver;
    case Operation::Scale:
    case Operation::Rotate: return kSource | kPlace | kValue | kOver;
    case Operation::OrderTop:
    case Operation::OrderBottom:
    case Operation::OrderUp:
    case Operation::OrderDown: return kSource | kPlace;
    case Operation::OrderAbove:
    case Operation::OrderBelow: return kSource | kPlace | kOtherItem;
    case Operation::Lock:
    case Operation::Unlock: return kSource | kPlace;
    case Operation::Mute:
    case Operation::Unmute:
    case Operation::ToggleMute: return kSource;
    case Operation::Volume: return kSource | kValue | kOver;
    case Operation::FilterOn:
    case Operation::FilterOff:
    case Operation::FilterToggle: return kSource | kFilter;
    case Operation::MediaPlay:
    case Operation::MediaPause:
    case Operation::MediaStop:
    case Operation::MediaRestart:
    case Operation::Refresh: return kSource;
    case Operation::RecordChapter: return kText;
    case Operation::StudioOn:
    case Operation::StudioOff:
    case Operation::RecordStart:
    case Operation::RecordStop:
    case Operation::RecordPause:
    case Operation::RecordResume:
    case Operation::ReplayStart:
    case Operation::ReplayStop:
    case Operation::ReplaySave:
    case Operation::VirtualCamOn:
    case Operation::VirtualCamOff:
    case Operation::StreamStart:
    case Operation::StreamStop:
    case Operation::Count: return 0;
    }
    return 0;
}

struct Range {
    double low, high;
};

constexpr Range kPosition{-90001, 90001};

Range valueRange(Operation op, bool db) {
    if (op == Operation::Scale) return {1, 1000};
    if (op == Operation::Rotate) return {-360, 360};
    if (op == Operation::Volume && db) return {-100, 26};
    return {0, 100};
}

// atMost counts characters, and a byte that is not UTF-8 as one. It looks no
// further than the limit.
bool atMost(std::string_view s, std::size_t most) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); ++n) {
        if (n == most) return false;
        const std::size_t length = json::utf8Length(s, i);
        i += length == 0 ? 1 : length;
    }
    return true;
}

// isControl holds for one well-formed sequence that is U+0000 to U+001F, or
// U+007F to U+009F.
bool isControl(std::string_view s) {
    const auto c = static_cast<unsigned char>(s[0]);
    if (s.size() == 1) return c < 0x20 || c == 0x7F;
    return s.size() == 2 && c == 0xC2 && static_cast<unsigned char>(s[1]) < 0xA0;
}

// plain holds for UTF-8 with no control character.
bool plain(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t n = json::utf8Length(s, i);
        if (n == 0 || isControl(s.substr(i, n))) return false;
        i += n;
    }
    return true;
}

// Reader reads one command's arguments. Each call is false for a bad value.
class Reader {
public:
    explicit Reader(const json::Object &args) : args_(args) {}

    const json::Value *find(std::string_view name) const {
        for (const json::Member &m : args_)
            if (m.key == name) return &m.value;
        return nullptr;
    }

    const std::string *string(std::string_view name) const {
        const json::Value *v = find(name);
        return v ? v->string() : nullptr;
    }

    bool id(std::string_view name, std::string &out) const {
        const std::string *s = string(name);
        if (!s || !wire::usableId(*s) || !plain(*s)) return false;
        out = *s;
        return true;
    }

    bool item(std::string_view name, std::optional<std::int64_t> &out) const {
        const json::Value *v = find(name);
        if (v) out = v->integer();
        return out && *out > 0;
    }

    bool number(std::string_view name, Range range, std::optional<double> &out) const {
        const json::Value *v = find(name);
        if (v) out = v->number();
        return out && std::isfinite(*out) && *out >= range.low && *out <= range.high;
    }

    bool flag(std::string_view name, bool &out) const {
        const json::Value *v = find(name);
        if (!v) return true;
        const auto b = v->boolean();
        out = b.value_or(false);
        return b.has_value();
    }

    bool place(bool required, Command &out) const {
        if (!required && !find("holder") && !find("item")) return true;
        return id("holder", out.holder) && item("item", out.item);
    }

    bool text(Command &out) const {
        const bool chapter = out.op == Operation::RecordChapter;
        const std::string *s = string("text");
        if (!s || !atMost(*s, chapter ? kMaxChapter : kMaxText)) return false;
        out.text = cleanText(*s);
        if (!chapter) return true;
        constexpr auto npos = std::string::npos;
        return !out.text.empty() && out.text.find('\n') == npos && out.text.find("\xE2\x80\xA8") == npos && // U+2028
               out.text.find("\xE2\x80\xA9") == npos;                                                       // U+2029
    }

    bool value(Command &out) const {
        if (out.op == Operation::Volume && find("unit")) {
            const std::string *unit = string("unit");
            if (!unit || *unit != "db") return false;
            out.db = true;
        }
        return number("value", valueRange(out.op, out.db), out.value);
    }

    bool axes(Command &out) const {
        if (!find("x") && !find("y")) return false;
        if (find("x") && !number("x", kPosition, out.x)) return false;
        if (find("y") && !number("y", kPosition, out.y)) return false;
        return flag("x_by", out.xBy) && flag("y_by", out.yBy);
    }

    bool over(Command &out) const {
        const json::Value *v = find("over_ms");
        if (!v) return true;
        const auto ms = v->integer();
        // OBS holds a scene's transition to 20 seconds.
        if (!ms || *ms < 50 || *ms > (out.op == Operation::SwitchScene ? 20'000 : 30'000)) return false;
        out.over = std::chrono::milliseconds(*ms);
        return true;
    }

    bool transition(Command &out) const {
        if (!find("transition")) return true;
        const std::string *s = string("transition");
        if (!s || s->empty() || !atMost(*s, wire::kMaxName) || !plain(*s)) return false;
        out.transition = *s;
        return true;
    }

    bool all(Command &out) const {
        const unsigned t = takes(out.op);
        const auto row = rowFor(out.op);
        if (row && itemised(*row) && !id("collection", out.collection)) return false;
        if ((t & kSource) && !id("source", out.source)) return false;
        if ((t & kPlace) && !place((t & kOtherItem) != 0, out)) return false;
        if ((t & kOtherItem) && (!item("other_item", out.otherItem) || out.otherItem == out.item)) return false;
        if ((t & kFilter) && !id("filter", out.filter)) return false;
        if ((t & kText) && !text(out)) return false;
        if ((t & kValue) && !value(out)) return false;
        if ((t & kAxes) && !axes(out)) return false;
        if ((t & kOver) && !over(out)) return false;
        return !(t & kTransition) || transition(out);
    }

private:
    const json::Object &args_;
};

// placesIn counts the source's places in a holder, with any item or that one.
std::ptrdiff_t placesIn(const InventoryItem &source, std::string_view holder, std::optional<std::int64_t> item) {
    return std::count_if(source->in.begin(), source->in.end(), [&](const Inventory::Place &p) {
        return p.sceneUuid == holder && (!item || p.itemId == *item);
    });
}

// The same over every source. More than one means the two do not name an item.
std::ptrdiff_t placesIn(const ResolvedInventory &inventory, std::string_view holder, std::int64_t item) {
    std::ptrdiff_t n = 0;
    for (const InventoryItem &source : inventory.items()) n += placesIn(source, holder, item);
    return n;
}

// fillIn puts in the holder and item of the source's one direct item in the
// program scene.
bool fillIn(const ResolvedInventory &inventory, const InventoryItem &source, std::string_view programScene, Command &out) {
    const InventoryItem *scene = inventory.find(programScene);
    if (!scene || (*scene)->form != Inventory::Form::Scene || placesIn(source, programScene, std::nullopt) != 1) return false;
    for (const Inventory::Place &p : source->in)
        if (p.sceneUuid == programScene) out.item = p.itemId;
    out.holder = programScene;
    return true;
}

} // namespace

bool isOf(const ResolvedInventory &inventory, const Permissions &live, const std::string &collection) {
    const std::string *name = live.collectionName(collection);
    return name && *name == inventory.collection();
}

std::vector<std::string> supportedOperations() {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < kOperationCount; ++i) out.emplace_back(key(static_cast<Operation>(i)));
    return out;
}

std::string cleanText(std::string_view s) {
    std::string out;
    bool afterCr = false;
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t n = json::utf8Length(s, i);
        if (n == 0) { // gone before CRLF is looked for, so afterCr stays
            ++i;
            continue;
        }
        const char c = s[i];
        if (c == '\r' || (c == '\n' && !afterCr)) out += '\n';
        else if (!isControl(s.substr(i, n))) out.append(s, i, n);
        afterCr = c == '\r';
        i += n;
    }
    return out;
}

std::variant<Command, Code> readCommand(const wire::Command &in) {
    const auto op = operationFromKey(in.op);
    if (!op) return Code::Unsupported;
    Command out;
    out.op = *op;
    if (!Reader(in.args).all(out)) return Code::BadValue;
    return out;
}

std::optional<Code> refuseUnseen(const Command &command, const Permissions &live) {
    if (live.paused()) return Code::Paused;
    const auto row = rowFor(command.op);
    if (!live.bound() || !row) return Code::NotAllowed;
    if (!itemised(*row) && !live.allowed(command.collection, *row, command.source)) return Code::NotAllowed;
    return std::nullopt;
}

std::optional<Code> refuse(const Command &command, const Permissions &live, const ResolvedInventory &inventory,
                           const std::string &activeCollection) {
    if (const auto code = refuseUnseen(command, live)) return code;
    const auto row = rowFor(command.op);
    if (!row) return Code::NotAllowed;
    if (!itemised(*row)) return std::nullopt;
    if (command.collection != activeCollection || !isOf(inventory, live, activeCollection)) return Code::WrongCollection;
    if (!live.allowed(command.collection, *row, command.source)) return Code::NotAllowed;
    const InventoryItem *item = inventory.find(command.source);
    if (!item) return Code::NotFound;
    if (!fits(*row, *item)) return Code::NotAllowed;
    return std::nullopt;
}

std::variant<Cleared, Code> clear(Command command, const Permissions &live, const ResolvedInventory &inventory,
                                  const std::string &activeCollection) {
    if (const auto code = refuse(command, live, inventory, activeCollection)) return *code;
    return Cleared(std::move(command), inventory.id());
}

std::variant<Place, Code> placeOf(const ResolvedInventory &inventory, const Cleared &cleared, std::string_view programScene) {
    if (cleared.inventory_ != inventory.id()) return Code::NotFound;
    Command command = *cleared;
    const auto row = rowFor(command.op);
    if (!row) return Code::NotFound;
    if (!itemised(*row)) return Place(std::move(command), {});
    const InventoryItem *source = inventory.find(command.source);
    if (!source) return Code::NotFound;

    const unsigned t = takes(command.op);
    if (t & kPlace) {
        if (command.holder.empty() != !command.item) return Code::NotFound;
        if (!command.item) {
            if (!fillIn(inventory, *source, programScene, command)) return Code::NotFound;
        } else if (placesIn(*source, command.holder, command.item) != 1) {
            return Code::NotFound;
        }
        if (placesIn(inventory, command.holder, *command.item) != 1) return Code::NotFound;
    }
    if (t & kOtherItem) {
        if (!command.otherItem || command.otherItem == command.item) return Code::NotFound;
        if (placesIn(inventory, command.holder, *command.otherItem) != 1) return Code::NotFound;
    }
    if (t & kFilter) {
        const auto &filters = (*source)->filters;
        if (std::count_if(filters.begin(), filters.end(), [&](const Inventory::Filter &f) { return f.uuid == command.filter; }) != 1)
            return Code::NotFound;
    }
    if ((t & kTransition) && !command.transition.empty()) {
        const auto &names = inventory.transitions();
        if (std::count(names.begin(), names.end(), command.transition) != 1) return Code::NotFound;
    }
    return Place(std::move(command), (*source)->name);
}

} // namespace charmy

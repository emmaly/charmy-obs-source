// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/run.h"

#include "core/suspend.h"

#include <algorithm>
#include <utility>

namespace charmy {

using wire::Code;

// With no default, the build fails when an operation is missing here.
bool built(Operation op) {
    switch (op) {
    case Operation::Opacity:
    case Operation::Position:
    case Operation::Scale:
    case Operation::Rotate:
    case Operation::Volume:
    case Operation::SwitchScene:
    case Operation::PreviewScene:
    case Operation::Transition:
    case Operation::Show:
    case Operation::Hide:
    case Operation::ToggleShow:
    case Operation::Text:
    case Operation::OrderTop:
    case Operation::OrderBottom:
    case Operation::OrderUp:
    case Operation::OrderDown:
    case Operation::OrderAbove:
    case Operation::OrderBelow:
    case Operation::Lock:
    case Operation::Unlock:
    case Operation::Mute:
    case Operation::Unmute:
    case Operation::ToggleMute:
    case Operation::FilterOn:
    case Operation::FilterOff:
    case Operation::FilterToggle:
    case Operation::MediaPlay:
    case Operation::MediaPause:
    case Operation::MediaStop:
    case Operation::MediaRestart:
    case Operation::Refresh:
    case Operation::StudioOn:
    case Operation::StudioOff:
    case Operation::RecordStart:
    case Operation::RecordStop:
    case Operation::RecordPause:
    case Operation::RecordResume:
    case Operation::RecordChapter:
    case Operation::ReplayStart:
    case Operation::ReplayStop:
    case Operation::ReplaySave:
    case Operation::VirtualCamOn:
    case Operation::VirtualCamOff:
    case Operation::StreamStart:
    case Operation::StreamStop: return true;
    case Operation::Count: return false;
    }
    return false;
}

std::vector<std::string> builtOperations() {
    std::vector<std::string> out = supportedOperations();
    std::erase_if(out, [](const std::string &name) {
        const auto op = operationFromKey(name);
        return !op || !built(*op);
    });
    return out;
}

std::variant<Command, Code> receive(const wire::Command &in) {
    const auto op = operationFromKey(in.op);
    if (!op || !built(*op)) return Code::Unsupported;
    return readCommand(in);
}

namespace {

// place is everything before act.
std::variant<Place, Code> place(const Queued &queued, Stage &stage, MonotonicTime now) {
    const auto gone = [&] { return stage.over() || !stage.holds(queued.session); };
    if (stage.over()) return Code::Failed;
    const auto sleptSince = [&] { return slept(queued.came.asleep, stage.asleep()); };
    if (now - queued.came.at > queued.ttl || sleptSince()) return Code::Expired;
    if (gone()) return Code::Failed;
    if (!built(queued.command.op)) return Code::Unsupported;
    if (const auto code = refuseUnseen(queued.command, stage.permissions())) return *code;
    if (const auto row = rowFor(queued.command.op); row && !itemised(*row)) {
        const ResolvedInventory none = resolve({});
        const auto cleared = clear(queued.command, stage.permissions(), none, {});
        if (const Code *code = std::get_if<Code>(&cleared)) return *code;
        return placeOf(none, std::get<Cleared>(cleared), {});
    }
    const std::optional<Look> look = stage.look();
    if (!look || gone()) return Code::Failed;
    if (sleptSince()) return Code::Expired;
    Command command = queued.command;
    // Outside studio mode no scene becomes program. The gate is then on the one
    // that is, so that only who may switch to it learns so.
    if (command.op == Operation::Transition) command.source = look->studio ? look->preview : look->program;
    const auto cleared = clear(std::move(command), stage.permissions(), look->inventory, look->collection);
    if (const Code *code = std::get_if<Code>(&cleared)) return *code;
    return placeOf(look->inventory, std::get<Cleared>(cleared), look->program);
}

} // namespace

// Acting is while a stage's act runs.
struct Acting {
    explicit Acting(Stage &stage) : stage_(stage) { stage_.acting_ = true; }
    Acting(const Acting &) = delete;
    Acting &operator=(const Acting &) = delete;
    ~Acting() { stage_.acting_ = false; }
    static bool in(const Stage &stage) { return stage.acting_; }

private:
    Stage &stage_;
};

Outcome run(const Queued &queued, Stage &stage, MonotonicTime now) noexcept {
    if (Acting::in(stage)) return {true, Code::Failed};
    bool acting = false;
    try {
        const auto found = place(queued, stage, now);
        if (const Code *code = std::get_if<Code>(&found)) return {true, *code};
        acting = true;
        const Acting scope(stage);
        return {true, stage.act(std::get<Place>(found), queued.id)};
    } catch (...) {
        return {!acting, Code::Failed};
    }
}

std::string nameFor(const Command &command, const ResolvedInventory *inventory) {
    const InventoryItem *item = inventory && !command.source.empty() ? inventory->find(command.source) : nullptr;
    return item ? (*item)->name : std::string();
}

std::optional<int> orderPosition(const std::vector<std::int64_t> &items, std::int64_t item, std::int64_t other, bool above) {
    const auto it = std::find(items.begin(), items.end(), item), to = std::find(items.begin(), items.end(), other);
    if (item == other || it == items.end() || to == items.end()) return std::nullopt;
    const auto without = (to - items.begin()) - (it < to ? 1 : 0);
    return static_cast<int>(without + (above ? 1 : 0));
}

} // namespace charmy

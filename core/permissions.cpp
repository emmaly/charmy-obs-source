// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/permissions.h"

#include "core/json.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <random>

namespace charmy {

namespace {

constexpr std::int64_t kVersion = 1;

constexpr std::array<std::string_view, kRowCount> kKeys{
    "see_scenes", "see_sources", "see_audio", "see_text", "see_filters", "see_media", "see_outputs",
    "switch_scenes", "show", "text", "transform", "order", "lock", "audio", "filters", "media", "refresh",
    "studio", "record", "replay", "virtualcam", "stream_start", "stream_stop",
};
static_assert(!kKeys.back().empty(), "every Row needs a key");

constexpr std::array<std::string_view, kOperationCount> kOperationKeys{
    "scene", "preview", "transition", "show", "hide", "show_toggle", "text", "opacity", "position", "scale", "rotate",
    "order_top", "order_bottom", "order_up", "order_down", "order_above", "order_below", "lock", "unlock",
    "mute", "unmute", "mute_toggle", "volume", "filter_on", "filter_off", "filter_toggle",
    "media_play", "media_pause", "media_stop", "media_restart", "refresh", "studio_on", "studio_off",
    "record_start", "record_stop", "record_pause", "record_resume", "record_chapter",
    "replay_start", "replay_stop", "replay_save", "virtualcam_on", "virtualcam_off", "stream_start", "stream_stop",
};
static_assert(!kOperationKeys.back().empty(), "every Operation needs a key");

constexpr std::array<std::string_view, 3> kChoices{"off", "chosen", "all"};

std::size_t index(Row r) { return static_cast<std::size_t>(r); }

std::string_view choiceKey(Choice c) { return kChoices[static_cast<std::size_t>(c)]; }

std::optional<Choice> choiceFrom(const json::Value *v) {
    const std::string *s = v ? v->string() : nullptr;
    if (!s) return std::nullopt;
    for (std::size_t i = 0; i < kChoices.size(); ++i)
        if (*s == kChoices[i]) return static_cast<Choice>(i);
    return std::nullopt;
}

// usableId holds for channel IDs, collection IDs, and UUIDs.
bool usableId(std::string_view s) {
    return !s.empty() && s.size() <= kMaxIdBytes && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
    });
}

// usableServer takes one spelling of an origin, so that equal text means equal
// servers. Another spelling only costs a reset.
bool usableServer(std::string_view s) {
    if (s.size() > kMaxServerBytes) return false;
    if (s.starts_with("https://")) s.remove_prefix(8);
    else if (s.starts_with("http://")) s.remove_prefix(7);
    else return false;
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '.' || c == '-' || c == ':' || c == '[' || c == ']';
    });
}

bool usableName(std::string_view s) {
    return !s.empty() && s.size() <= kMaxNameBytes && s.find('\0') == std::string_view::npos && json::validUtf8(s);
}

constexpr char kHex[] = "0123456789abcdef";

// newId is 128 random bits, or "" when the system gives none.
std::string newId() {
    try {
        std::random_device random;
        std::string id;
        for (int word = 0; word < 4; ++word) {
            unsigned v = random();
            for (int k = 0; k < 8; ++k, v >>= 4) id += kHex[v & 0xF];
        }
        return id;
    } catch (const std::exception &) {
        return {};
    }
}

constexpr std::string_view kSealPrefix = "\nfnv1a64 ";
constexpr std::size_t kSealSize = kSealPrefix.size() + 16 + 1;

std::string seal(std::string_view body) {
    std::uint64_t h = 0xcbf29ce484222325u;
    for (const char c : body) {
        h ^= static_cast<unsigned char>(c);
        h *= 0x100000001b3u;
    }
    std::string out(kSealPrefix);
    for (int shift = 60; shift >= 0; shift -= 4) out += kHex[h >> shift & 0xF];
    return out + '\n';
}

// only reports an object with exactly these keys. The reader has already
// refused a key given twice.
bool only(const json::Value &v, std::initializer_list<std::string_view> keys) {
    const json::Object *o = v.object();
    return o && o->size() == keys.size() &&
           std::all_of(keys.begin(), keys.end(), [&](std::string_view k) { return v.find(k) != nullptr; });
}

} // namespace

std::string_view key(Row r) { return validRow(r) ? kKeys[index(r)] : std::string_view(); }

std::optional<Row> fromKey(std::string_view key) {
    for (std::size_t i = 0; i < kRowCount; ++i)
        if (kKeys[i] == key) return static_cast<Row>(i);
    return std::nullopt;
}

std::string_view key(Operation op) {
    const auto i = static_cast<std::size_t>(op);
    return i < kOperationCount ? kOperationKeys[i] : std::string_view();
}

std::optional<Operation> operationFromKey(std::string_view key) {
    for (std::size_t i = 0; i < kOperationCount; ++i)
        if (kOperationKeys[i] == key) return static_cast<Operation>(i);
    return std::nullopt;
}

std::string sealPermissions(const std::string &body) { return body + seal(body); }

// read fills into, and returns why it could not. The caller throws away a
// half-filled into.
std::string Permissions::read(const std::string &bytes, Permissions &into) {
    if (bytes.size() > kMaxPermissionsBytes) return "file too large";
    if (bytes.size() < kSealSize) return "file cut short";
    const std::string_view all(bytes), body = all.substr(0, all.size() - kSealSize);
    if (all.substr(body.size()) != seal(body)) return "checksum does not match";

    const json::ParseResult parsed = json::parse(body, {.bytes = kMaxPermissionsBytes, .depth = 16});
    if (!parsed.error.empty()) return parsed.error;
    const json::Value &root = parsed.value;
    const json::Value *versionValue = root.find("version");
    if (!versionValue || versionValue->integer() != kVersion) return "unknown version";
    if (!only(root, {"version", "server", "channel", "paused", "outputs", "collections"})) return "wrong fields";

    const std::string *server = root.find("server")->string(), *channel = root.find("channel")->string();
    const auto paused = root.find("paused")->boolean();
    if (!server || (!server->empty() && !usableServer(*server))) return "bad server";
    if (!channel || (!channel->empty() && !usableId(*channel))) return "bad channel";
    if (server->empty() != channel->empty()) return "half a binding";
    if (!paused) return "bad paused";
    into.server_ = *server;
    into.channel_ = *channel;
    into.paused_ = *paused;

    const json::Object *outputs = root.find("outputs")->object();
    if (!outputs) return "bad outputs";
    for (const json::Member &m : *outputs) {
        const auto row = fromKey(m.key);
        if (!row) continue;
        const auto choice = choiceFrom(&m.value);
        if (itemised(*row) || !choice || *choice == Choice::Chosen) return "bad output row";
        into.global_[index(*row)].choice = *choice;
    }

    const json::Array *collections = root.find("collections")->array();
    if (!collections || collections->size() > kMaxCollections) return "bad collections";
    std::size_t chosen = 0;
    for (const json::Value &c : *collections) {
        if (!only(c, {"id", "name", "rows"})) return "bad collection";
        const std::string *id = c.find("id")->string(), *name = c.find("name")->string();
        const json::Object *rows = c.find("rows")->object();
        if (!id || !usableId(*id) || into.byId(*id)) return "bad collection id";
        if (!name || !usableName(*name) || into.byName(*name)) return "bad collection name";
        if (!rows) return "bad collection rows";
        Entry entry{*id, *name, {}};
        for (const json::Member &m : *rows) {
            const auto row = fromKey(m.key);
            if (!row) continue;
            if (!itemised(*row) || !only(m.value, {"choice", "items"})) return "bad row";
            const auto choice = choiceFrom(m.value.find("choice"));
            const json::Array *items = m.value.find("items")->array();
            if (!choice || !items || items->size() > kMaxRowItems) return "bad row";
            RowState &state = entry.rows[index(*row)];
            state.choice = *choice;
            for (const json::Value &item : *items) {
                const std::string *uuid = item.string();
                if (!uuid || !usableId(*uuid) || !state.items.insert(*uuid).second) return "bad item";
            }
            chosen += state.items.size();
        }
        if (chosen > kMaxChosen) return "too many items";
        into.entries_.push_back(std::move(entry));
    }
    return {};
}

LoadResult Permissions::load(const std::string &bytes) {
    LoadResult r;
    r.error = read(bytes, r.permissions);
    if (!r.error.empty()) {
        r.permissions = Permissions();
        r.permissions.setPaused(true);
    }
    return r;
}

std::string Permissions::save() const {
    json::Object outputs;
    for (std::size_t i = 0; i < kRowCount; ++i)
        if (!itemised(static_cast<Row>(i)) && global_[i].choice != Choice::Off)
            outputs.push_back({std::string(kKeys[i]), std::string(choiceKey(global_[i].choice))});
    json::Array collections;
    for (const Entry &e : entries_) {
        json::Object rows;
        for (std::size_t i = 0; i < kRowCount; ++i) {
            const RowState &state = e.rows[i];
            if (!itemised(static_cast<Row>(i)) || (state.choice == Choice::Off && state.items.empty())) continue;
            json::Object row;
            row.push_back({"choice", std::string(choiceKey(state.choice))});
            row.push_back({"items", json::Array(state.items.begin(), state.items.end())});
            rows.push_back({std::string(kKeys[i]), std::move(row)});
        }
        json::Object collection;
        collection.push_back({"id", e.id});
        collection.push_back({"name", e.name});
        collection.push_back({"rows", std::move(rows)});
        collections.emplace_back(std::move(collection));
    }
    json::Object root;
    root.push_back({"version", kVersion});
    root.push_back({"server", server_});
    root.push_back({"channel", channel_});
    root.push_back({"paused", paused_});
    root.push_back({"outputs", std::move(outputs)});
    root.push_back({"collections", std::move(collections)});
    return sealPermissions(json::write(root));
}

bool Permissions::bindChannel(const std::string &serverOrigin, const std::string &channelId) {
    if (!usableServer(serverOrigin) || !usableId(channelId)) {
        unbind();
        return false;
    }
    bool reset = false;
    if (serverOrigin != server_ || channelId != channel_) {
        const bool cleared = clearChoices();
        reset = cleared || !channel_.empty();
        server_ = serverOrigin;
        channel_ = channelId;
    }
    bound_ = true;
    return reset;
}

// clearChoices sets every choice to Off and forgets every chosen item and
// collection ID. It returns whether there was a choice or item to clear.
bool Permissions::clearChoices() {
    bool any = false;
    const auto look = [&](const Rows &rows) {
        for (const RowState &state : rows) any = any || state.choice != Choice::Off || !state.items.empty();
    };
    look(global_);
    for (const Entry &e : entries_) look(e.rows);
    global_ = Rows();
    entries_.clear();
    return any;
}

const Permissions::Entry *Permissions::byId(const std::string &id) const {
    for (const Entry &e : entries_)
        if (e.id == id) return &e;
    return nullptr;
}

Permissions::Entry *Permissions::byName(const std::string &name) {
    for (Entry &e : entries_)
        if (e.name == name) return &e;
    return nullptr;
}

std::string Permissions::collectionId(const std::string &name) {
    if (const Entry *e = byName(name)) return e->id;
    if (!usableName(name) || entries_.size() >= kMaxCollections) return {};
    std::string id = newId();
    if (id.empty() || byId(id)) return {};
    entries_.push_back({id, name, {}});
    return id;
}

void Permissions::collectionRenamed(const std::string &from, const std::string &to) {
    if (from == to) return;
    collectionRemoved(to);
    if (!usableName(to)) collectionRemoved(from);
    else if (Entry *e = byName(from)) e->name = to;
}

void Permissions::collectionRemoved(const std::string &name) {
    std::erase_if(entries_, [&](const Entry &e) { return e.name == name; });
}

std::vector<Permissions::Collection> Permissions::collections() const {
    std::vector<Collection> out;
    for (const Entry &e : entries_) out.push_back({e.id, e.name});
    return out;
}

const std::string *Permissions::collectionName(const std::string &id) const {
    const Entry *e = byId(id);
    return e ? &e->name : nullptr;
}

const std::string *Permissions::knownCollection(const std::string &name) const {
    for (const Entry &e : entries_)
        if (e.name == name) return &e.id;
    return nullptr;
}

// state is where a row's choice is kept, or null.
const Permissions::RowState *Permissions::state(const std::string &coll, Row row) const {
    if (!validRow(row)) return nullptr;
    if (!itemised(row)) return &global_[index(row)];
    const Entry *e = byId(coll);
    return e ? &e->rows[index(row)] : nullptr;
}

Permissions::RowState *Permissions::state(const std::string &coll, Row row) {
    return const_cast<RowState *>(std::as_const(*this).state(coll, row));
}

std::size_t Permissions::chosenCount() const {
    std::size_t n = 0;
    for (const Entry &e : entries_)
        for (const RowState &s : e.rows) n += s.items.size();
    return n;
}

bool Permissions::set(const std::string &coll, Row row, Choice choice) {
    if (choice != Choice::Off && choice != Choice::All && !(choice == Choice::Chosen && itemised(row))) return false;
    RowState *s = state(coll, row);
    if (!s) return false;
    s->choice = choice;
    return true;
}

bool Permissions::choose(const std::string &coll, Row row, const std::string &uuid, bool on) {
    RowState *s = itemised(row) ? state(coll, row) : nullptr;
    if (!s || !usableId(uuid)) return false;
    if (!on) {
        s->items.erase(uuid);
        return true;
    }
    if (s->items.contains(uuid)) return true;
    if (s->items.size() >= kMaxRowItems || chosenCount() >= kMaxChosen) return false;
    s->items.insert(uuid);
    return true;
}

Choice Permissions::choice(const std::string &coll, Row row) const {
    const RowState *s = state(coll, row);
    return s ? s->choice : Choice::Off;
}

std::set<std::string> Permissions::chosen(const std::string &coll, Row row) const {
    const RowState *s = state(coll, row);
    return s ? s->items : std::set<std::string>();
}

bool Permissions::allowed(const std::string &coll, Row row, const std::string &uuid) const {
    if (paused_ || !bound_) return false;
    const RowState *s = state(coll, row);
    if (!s) return false;
    if (!itemised(row)) return s->choice == Choice::All;
    if (uuid.empty()) return false;
    switch (s->choice) {
    case Choice::Off: return false;
    case Choice::Chosen: return s->items.contains(uuid);
    case Choice::All: return true;
    }
    return false;
}

} // namespace charmy

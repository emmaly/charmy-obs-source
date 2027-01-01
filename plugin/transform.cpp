// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/transform.h"

#include "plugin/opacity.h"
#include "plugin/sources.h"

#include <graphics/vec2.h>
#include <obs.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace charmy {

namespace {

using wire::Code;

// onItem tells an operation on an item from one on its source.
bool onItem(Operation op) { return op == Operation::Position || op == Operation::Scale || op == Operation::Rotate; }

bool bounded(const obs_sceneitem_t *item) { return obs_sceneitem_get_bounds_type(item) != OBS_BOUNDS_NONE; }

// Graphics keeps OBS from drawing, and so from moving a group's children,
// between a read and a write. It is OBS's order to take it before a scene.
struct Graphics {
    explicit Graphics(bool needed) : held(needed) {
        if (held) obs_enter_graphics();
    }
    Graphics(const Graphics &) = delete;
    Graphics &operator=(const Graphics &) = delete;
    ~Graphics() {
        if (held) obs_leave_graphics();
    }
    const bool held;
};

double cropped(std::uint32_t size, int first, int second) {
    const double crop = static_cast<double>(first) + second;
    return crop > size ? 2 : size - crop; // as OBS does
}

// boxOf is made from what is set, since OBS's own box is of its last frame.
Box boxOf(const obs_sceneitem_t *item) {
    Box out;
    vec2 position{}, scale{};
    obs_sceneitem_get_pos(item, &position);
    obs_sceneitem_get_scale(item, &scale);
    out.x = position.x;
    out.y = position.y;
    out.rotation = obs_sceneitem_get_rot(item);
    const std::uint32_t align = obs_sceneitem_get_alignment(item);
    out.alignX = align & OBS_ALIGN_LEFT ? -1 : align & OBS_ALIGN_RIGHT ? 1 : 0;
    out.alignY = align & OBS_ALIGN_TOP ? -1 : align & OBS_ALIGN_BOTTOM ? 1 : 0;
    if (bounded(item)) {
        vec2 bounds{};
        obs_sceneitem_get_bounds(item, &bounds);
        out.width = bounds.x;
        out.height = bounds.y;
        return out;
    }
    obs_sceneitem_crop crop{};
    obs_sceneitem_get_crop(item, &crop);
    obs_source_t *source = obs_sceneitem_get_source(item);
    out.width = cropped(obs_source_get_width(source), crop.left, crop.right);
    out.height = cropped(obs_source_get_height(source), crop.top, crop.bottom);
    out.scaleX = scale.x;
    out.scaleY = scale.y;
    return out;
}

// Children is a group's items, held so that none is let go while OBS is kept
// from drawing.
struct Children {
    std::vector<OBSSceneItem> items;
    std::vector<Box> boxes; // while OBS does not draw
    std::size_t child = 0;  // the place's

    explicit Children(const Item &at) {
        if (obs_source_is_group(at.holder)) items = itemsOf(obs_group_or_scene_from_source(at.holder));
    }
    // read is false when the item is not among them.
    bool read(const obs_sceneitem_t *item) {
        for (child = 0; child < items.size() && items[child].Get() != item;) ++child;
        for (const OBSSceneItem &i : items) boxes.push_back(boxOf(i));
        return child < items.size();
    }
};

bool setItem(const Place &place, const Motion::Values &values) {
    const Item at(place);
    if (!at.item) return false;
    if (place->op == Operation::Scale && bounded(at.item)) return false; // since it started
    const bool grouped = obs_source_is_group(at.holder);
    Children children(at);
    const Graphics still(grouped);
    // It may have grown since it started.
    if (grouped && (!children.read(at.item) || !groupTakes(children.boxes, children.child, values))) return false;
    if (place->op == Operation::Rotate) {
        for (const Change &c : values)
            if (c.property == Property::Rotation) obs_sceneitem_set_rot(at.item, static_cast<float>(c.value));
        return true;
    }
    vec2 position{}, scale{}; // an axis that no value names stays
    obs_sceneitem_get_pos(at.item, &position);
    obs_sceneitem_get_scale(at.item, &scale);
    for (const Change &c : values) {
        if (c.property == Property::X) position.x = static_cast<float>(positionAfter(position.x, c, grouped));
        else if (c.property == Property::Y) position.y = static_cast<float>(positionAfter(position.y, c, grouped));
        else if (c.property == Property::ScaleX) scale.x = static_cast<float>(c.value);
        else if (c.property == Property::ScaleY) scale.y = static_cast<float>(c.value);
    }
    if (place->op == Operation::Position) obs_sceneitem_set_pos(at.item, &position);
    else if (place->op == Operation::Scale) obs_sceneitem_set_scale(at.item, &scale);
    return true;
}

// The bigger of a source with its filters and without.
double widthOf(obs_source_t *source) { return std::max(obs_source_get_width(source), obs_source_get_base_width(source)); }
double heightOf(obs_source_t *source) { return std::max(obs_source_get_height(source), obs_source_get_base_height(source)); }

} // namespace

std::variant<Readings, Code> readPlace(const Place &place) {
    Readings out;
    if (onItem(place->op)) {
        const Item at(place);
        if (!at.item) return Code::NotFound;
        out.grouped = obs_source_is_group(at.holder);
        Children children(at);
        const Graphics still(out.grouped);
        if (out.grouped) {
            if (!children.read(at.item)) return Code::Failed;
            out.group = std::move(children.boxes);
            out.child = children.child;
        }
        vec2 position{}, scale{};
        obs_sceneitem_get_pos(at.item, &position);
        obs_sceneitem_get_scale(at.item, &scale);
        out.x = position.x;
        out.y = position.y;
        out.scaleX = scale.x;
        out.scaleY = scale.y;
        out.bounds = bounded(at.item);
        out.rotation = obs_sceneitem_get_rot(at.item);
        return out;
    }
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return Code::NotFound;
    if (place->op == Operation::Volume) {
        out.volume = obs_source_get_volume(source);
    } else if (place->op == Operation::Opacity) {
        const auto opacity = readOpacity(source);
        if (const Code *code = std::get_if<Code>(&opacity)) return *code;
        out.opacity = std::get<double>(opacity);
        out.width = widthOf(source);
        out.height = heightOf(source);
    }
    return out;
}

std::optional<Code> preparePlace(const Place &place) {
    if (place->op != Operation::Opacity) return std::nullopt;
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return Code::NotFound;
    return prepareOpacity(source);
}

ItemPlace whereIs(const obs_sceneitem_t *item) {
    vec2 position{}, scale{}, bounds{};
    obs_sceneitem_get_pos(item, &position);
    obs_sceneitem_get_scale(item, &scale);
    obs_sceneitem_get_bounds(item, &bounds);
    return {position.x, position.y, scale.x, scale.y, obs_sceneitem_get_rot(item),
            static_cast<double>(obs_sceneitem_get_bounds_type(item)), bounds.x, bounds.y};
}

std::optional<NowSet> nowSet(const Place &place) {
    if (onItem(place->op)) {
        const Item at(place);
        if (!at.item) return std::nullopt;
        const ItemPlace now = whereIs(at.item);
        return NowSet{{EventKind::Moved, place->source, place->holder, place->item.value_or(0)}, {now.begin(), now.end()}};
    }
    if (place->op != Operation::Volume) return std::nullopt;
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return std::nullopt;
    return NowSet{{EventKind::VolumeChanged, place->source, {}, 0}, {percentFromVolume(obs_source_get_volume(source))}};
}

bool setPlace(const Place &place, const Motion::Values &values) {
    if (onItem(place->op)) return setItem(place, values);
    const OBSSourceAutoRelease source = sourceOf(place->source);
    if (!source) return false;
    for (const Change &c : values) {
        if (c.property == Property::Volume) obs_source_set_volume(source, static_cast<float>(c.value));
        if (c.property != Property::Opacity) continue;
        if (std::max(widthOf(source), heightOf(source)) > kMostExtent) return false; // it may have grown since it started
        if (!setOpacity(source, c.value)) return false;
    }
    return true;
}

} // namespace charmy

#pragma once

#include "core/types.hpp"
#include "scene/entity_kind.hpp"

#include <span>
#include <unordered_set>
#include <vector>

namespace frame::editor {

struct ProfileNode {
    enum Kind : u32 { Other, Curve, Instance, Group } kind = Other;
    u32 source = kInvalidU32;
    std::span<const u32> children{};
};

// Slots include the final curve. Steps describe the nodes leading to it.
// Their source and child cursors have already advanced during traversal.
struct ProfilePath {
    std::span<const u32> slots;
    std::span<const ProfileNode> steps;

    bool instance(size_t step) const noexcept { return steps[step].kind == ProfileNode::Instance; }

    template<class Emit>
    void eachInstance(Emit emit) const {
        for (size_t i = 0; i < steps.size(); ++i)
            if (instance(i)) emit(slots[i]);
    }
};

// A path starts at a direct child of the generator. Instances cancel
// the referenced frame and use its pivot. A Patch can also consume the
// descendants of an instanced group, in their authored order.
template<class Read, class Emit>
bool visitProfiles(u32 child, bool patch, Read read, Emit emit) {
    const auto first = read(child);
    if (first.kind == ProfileNode::Curve) {
        emit(ProfilePath{{&child, 1}, {}});
        return true;
    }
    if (first.kind != ProfileNode::Instance) return true;
    std::vector<u32> path;
    std::unordered_set<u32> active;
    std::vector<ProfileNode> pending{{ProfileNode::Other, child}};
    while (!pending.empty()) {
        auto& next = pending.back();
        if (next.source == kInvalidU32 && next.children.empty()) {
            pending.pop_back();
            if (!path.empty()) {
                active.erase(path.back());
                path.pop_back();
            }
            continue;
        }
        const u32 slot = next.source != kInvalidU32 ? next.source : next.children.front();
        if (next.source != kInvalidU32) next.source = kInvalidU32;
        else next.children = next.children.subspan(1);
        if (!active.insert(slot).second) return false;
        path.push_back(slot);
        const auto node = path.size() == 1 ? first : read(slot);
        if (node.kind == ProfileNode::Instance || (patch && node.kind == ProfileNode::Group)) {
            pending.push_back(node);
        } else {
            if (node.kind == ProfileNode::Curve)
                emit(ProfilePath{path, std::span<const ProfileNode>{pending}.subspan(1)});
            active.erase(slot);
            path.pop_back();
        }
    }
    return true;
}

inline ProfileNode profileInput(EntityKind kind, u32 source, std::span<const u32> children) {
    using N = ProfileNode;
    switch (kind) {
    case EntityKind::Spline: case EntityKind::ParamSpline: return {N::Curve};
    case EntityKind::Group: return {N::Group, kInvalidU32, children};
    case EntityKind::Instance:
        if (source != kInvalidU32) return {N::Instance, source};
        break;
    default: break;
    }
    return {};
}

enum class ProfileChange : u8 { Geometry, Local, Pivot };

inline bool profileGenerator(EntityKind kind) noexcept {
    return kind == EntityKind::SplinePatch || kind == EntityKind::Extrude ||
           kind == EntityKind::Lathe || kind == EntityKind::Sweep;
}

// Index canonical curve edits and the local or pivot transforms that each
// occurrence actually reads. Direct groups are inert. Only patches traverse
// the children of a group reached via an Instance.
template<class Read, class Emit>
bool visitProfileDependencies(EntityKind kind, std::span<const u32> children, Read read, Emit emit) {
    for (u32 child : children) {
        if (!visitProfiles(child, kind == EntityKind::SplinePatch, read, [&](ProfilePath path) {
            emit(path.slots.back(), ProfileChange::Geometry);
            for (size_t i = 0; i < path.slots.size(); ++i)
                emit(path.slots[i], i && path.instance(i - 1) ? ProfileChange::Pivot : ProfileChange::Local);
        })) return false;
    }
    return true;
}

} // namespace frame::editor

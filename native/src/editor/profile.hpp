#pragma once

#include "core/types.hpp"

#include <span>
#include <unordered_set>
#include <vector>

namespace frame::editor {

struct ProfileNode {
    enum Kind : u32 { Other, Curve, Instance, Group } kind = Other;
    u32 source = kInvalidU32;
    std::span<const u32> children{};
};

// A path starts at a direct child of the generator. Instances cancel
// the referenced frame and use its pivot. A Patch can also consume the
// descendants of an instanced group, in their authored order.
template<class Read, class Emit>
bool visitProfiles(u32 child, bool patch, Read read, Emit emit) {
    const auto first = read(child);
    if (first.kind == ProfileNode::Curve) {
        emit(std::span<const u32>{&child, 1});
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
        const auto node = read(slot);
        if (node.kind == ProfileNode::Instance || (patch && node.kind == ProfileNode::Group)) {
            pending.push_back(node);
        } else {
            if (node.kind == ProfileNode::Curve) emit(std::span<const u32>{path});
            active.erase(slot);
            path.pop_back();
        }
    }
    return true;
}

} // namespace frame::editor

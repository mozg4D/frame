#include "editor/delete_edit.hpp"

#include "editor/selection.hpp"

#include <algorithm>
#include <utility>

namespace frame::editor::del {

namespace {

bool validateAcyclicAndParents(std::span<const DeleteNode> nodes) {
    const size_t n = nodes.size();
    for (size_t i = 0; i < n; ++i) {
        if (nodes[i].parent != kInvalidU32 && nodes[i].parent >= n) return false;
    }
    // Iterative 3-color cycle detection (0 = unvisited, 1 = visiting, 2 = done).
    std::vector<u8> color(n, 0u);
    std::vector<u32> path;
    for (u32 i = 0; i < n; ++i) {
        if (color[i] != 0u) continue;
        path.clear();
        u32 cur = i;
        while (cur != kInvalidU32) {
            if (color[cur] == 2u) break;
            if (color[cur] == 1u) return false;
            color[cur] = 1u;
            path.push_back(cur);
            cur = nodes[cur].parent;
        }
        for (u32 p : path) color[p] = 2u;
    }
    return true;
}

} // namespace

Status planDelete(std::span<const DeleteNode> nodes,
                  std::span<const u32> requestedSlots,
                  std::span<const u32> selectionSlots,
                  u32 primarySlot,
                  std::span<const u32> soloLiveSlots,
                  const DeleteOptions& options,
                  DeletePlan& out) {
    out = DeletePlan{};
    if (nodes.size() >= kInvalidU32) return Status::InvalidInput;
    const u32 n = static_cast<u32>(nodes.size());

    if (primarySlot != kInvalidU32 && primarySlot >= n) return Status::InvalidInput;
    for (u32 s : requestedSlots) {
        if (s >= n) return Status::InvalidInput;
    }
    for (u32 s : selectionSlots) {
        if (s >= n) return Status::InvalidInput;
    }
    for (u32 s : soloLiveSlots) {
        if (s >= n) return Status::InvalidInput;
    }

    // Deduplicate pre-delete selection preserving first-seen order.
    std::vector<u8> seenSel(n, 0u);
    out.beforeSelection.reserve(selectionSlots.size());
    bool primaryInSelection = false;
    for (u32 s : selectionSlots) {
        if (!seenSel[s]) {
            seenSel[s] = 1u;
            out.beforeSelection.push_back(s);
            if (s == primarySlot) primaryInSelection = true;
        }
    }
    if (primaryInSelection) {
        out.beforePrimary = primarySlot;
    } else if (!out.beforeSelection.empty()) {
        out.beforePrimary = out.beforeSelection.front();
    } else {
        out.beforePrimary = kInvalidU32;
    }

    // Empty delete request is a true no-op: validate parent links on non-empty graphs
    // only when mutating or check bounds fast without disturbing selection/Solo.
    if (requestedSlots.empty()) {
        out.removedMask.assign(n, 0u);
        out.afterSelection = out.beforeSelection;
        out.afterPrimary = out.beforePrimary;
        out.selectionChanged = false;
        out.soloExited = false;
        return Status::NoOp;
    }

    if (!validateAcyclicAndParents(nodes)) {
        out = DeletePlan{};
        return Status::InvalidInput;
    }

    // Deduplicate requested slots preserving first-seen order for {deleted: [...]}.
    out.removedMask.assign(n, 0u);
    std::vector<u8> seenReq(n, 0u);
    out.requestedUnique.reserve(requestedSlots.size());
    for (u32 s : requestedSlots) {
        if (!seenReq[s]) {
            seenReq[s] = 1u;
            out.requestedUnique.push_back(s);
        }
    }

    if (options.deleteSubtrees) {
        // Compact requested slots into an antichain of top-level deleted roots
        // in request order so every subtree is disjoint and post-order is strict.
        out.deletedRoots = out.requestedUnique;
        std::vector<u8> marks(n, 0u);
        const size_t kept = editor::compactRoots(
            std::span<u32>(out.deletedRoots),
            marks,
            [](u32 s) noexcept { return s; },
            [&](u32 s) noexcept { return nodes[s].parent; });
        out.deletedRoots.resize(kept);

        // Build O(N) CSR child adjacency sorted deterministically by (order, slot).
        std::vector<u32> childOffsets(static_cast<size_t>(n) + 1u, 0u);
        for (u32 i = 0; i < n; ++i) {
            if (nodes[i].parent != kInvalidU32) ++childOffsets[static_cast<size_t>(nodes[i].parent) + 1u];
        }
        for (u32 i = 0; i < n; ++i) childOffsets[static_cast<size_t>(i) + 1u] += childOffsets[i];
        std::vector<u32> childSlots(childOffsets[n], 0u);
        std::vector<u32> writePos = childOffsets;
        for (u32 i = 0; i < n; ++i) {
            const u32 p = nodes[i].parent;
            if (p != kInvalidU32) childSlots[writePos[p]++] = i;
        }
        for (u32 p = 0; p < n; ++p) {
            const u32 beg = childOffsets[p], end = childOffsets[static_cast<size_t>(p) + 1u];
            if (end - beg > 1u) {
                std::sort(childSlots.begin() + beg, childSlots.begin() + end, [&](u32 a, u32 b) {
                    if (nodes[a].order != nodes[b].order) return nodes[a].order < nodes[b].order;
                    return a < b;
                });
            }
        }

        // Iterative post-order traversal (children strictly before parents, safe at 100k+ depth).
        struct Frame { u32 slot; bool expanded; };
        std::vector<Frame> stack;
        stack.reserve(out.deletedRoots.size());
        for (size_t i = out.deletedRoots.size(); i-- > 0;) {
            stack.push_back({out.deletedRoots[i], false});
        }
        while (!stack.empty()) {
            const Frame f = stack.back();
            stack.pop_back();
            if (f.expanded) {
                out.deleteOrder.push_back(f.slot);
                continue;
            }
            if (out.removedMask[f.slot]) continue;
            out.removedMask[f.slot] = 1u;
            stack.push_back({f.slot, true});
            const u32 beg = childOffsets[f.slot], end = childOffsets[static_cast<size_t>(f.slot) + 1u];
            for (u32 ci = end; ci-- > beg;) {
                const u32 ch = childSlots[ci];
                if (!out.removedMask[ch]) stack.push_back({ch, false});
            }
        }
    } else {
        // Flat detach mode: delete only requestedUnique, sorted deepest-first,
        // and collect surviving direct children to detach.
        out.deletedRoots = out.requestedUnique;
        out.deleteOrder = out.requestedUnique;
        for (u32 s : out.requestedUnique) out.removedMask[s] = 1u;

        // Iterative O(N) depth computation.
        std::vector<u32> depth(n, kInvalidU32);
        std::vector<u32> chain;
        for (u32 i = 0; i < n; ++i) {
            if (depth[i] != kInvalidU32) continue;
            chain.clear();
            u32 cur = i;
            while (cur != kInvalidU32 && depth[cur] == kInvalidU32) {
                chain.push_back(cur);
                cur = nodes[cur].parent;
            }
            u32 d = (cur == kInvalidU32) ? 0u : (depth[cur] + 1u);
            for (size_t ci = chain.size(); ci-- > 0;) {
                depth[chain[ci]] = d++;
            }
        }

        if (out.deleteOrder.size() > 1u) {
            std::stable_sort(out.deleteOrder.begin(), out.deleteOrder.end(), [&](u32 a, u32 b) {
                return depth[a] > depth[b];
            });
        }

        for (u32 i = 0; i < n; ++i) {
            if (!out.removedMask[i] && nodes[i].parent != kInvalidU32 && out.removedMask[nodes[i].parent]) {
                out.detachedChildren.push_back(i);
            }
        }
    }

    // Selection & primary focus recovery (no arbitrary cap).
    out.afterSelection.reserve(out.beforeSelection.size());
    for (u32 s : out.beforeSelection) {
        if (!out.removedMask[s]) out.afterSelection.push_back(s);
    }
    if (out.beforePrimary != kInvalidU32 && !out.removedMask[out.beforePrimary]) {
        out.afterPrimary = out.beforePrimary;
    } else if (!out.afterSelection.empty()) {
        out.afterPrimary = out.afterSelection.front();
    } else {
        out.afterPrimary = kInvalidU32;
    }
    out.selectionChanged =
        (out.afterSelection.size() != out.beforeSelection.size()) ||
        (out.afterPrimary != out.beforePrimary);

    // C-26 Solo exit detection: exit only when active and zero live solo roots survive.
    if (options.soloActive) {
        bool anySurvivingSolo = false;
        for (u32 s : soloLiveSlots) {
            if (!out.removedMask[s]) {
                anySurvivingSolo = true;
                break;
            }
        }
        out.soloExited = !anySurvivingSolo;
    } else {
        out.soloExited = false;
    }

    return Status::Ok;
}

} // namespace frame::editor::del

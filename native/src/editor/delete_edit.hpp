#pragma once

#include "core/types.hpp"

#include <span>
#include <vector>

namespace frame::editor::del {

enum class Status : u32 {
    Ok           = 0u,
    NoOp         = 1u,
    InvalidInput = 2u,
};

struct DeleteNode {
    u32 parent = kInvalidU32; // dense slot 0..N-1 or kInvalidU32 for root
    i32 order  = 0;           // sibling/authored order for deterministic child ordering
};

struct DeleteOptions {
    bool deleteSubtrees = true; // true for scene.delete & UI Delete; false for flat detach
    bool soloActive     = false;
};

struct DeletePlan {
    std::vector<u32> requestedUnique;  // deduplicated requested slots in first-seen order
    std::vector<u32> deletedRoots;     // top-level deleted roots (antichain when deleteSubtrees)
    std::vector<u32> deleteOrder;      // strict post-order (children before parents), or deepest-first when flat
    std::vector<u32> detachedChildren; // surviving direct children of deleted nodes (when !deleteSubtrees)
    std::vector<u8>  removedMask;      // size N, 1 = deleted, 0 = surviving
    std::vector<u32> beforeSelection;  // deduplicated valid pre-delete selection in input order
    u32              beforePrimary    = kInvalidU32;
    std::vector<u32> afterSelection;   // surviving slots from beforeSelection in exact preserved order
    u32              afterPrimary     = kInvalidU32;
    bool             selectionChanged = false;
    bool             soloExited       = false;
};

// Iterative O(N) delete planner (zero recursion, zero arbitrary caps).
// Computes strict post-order deletion sequence, surviving detached children,
// selection & primary focus recovery, and C-26 Solo exit detection.
Status planDelete(std::span<const DeleteNode> nodes,
                  std::span<const u32> requestedSlots,
                  std::span<const u32> selectionSlots,
                  u32 primarySlot,
                  std::span<const u32> soloLiveSlots,
                  const DeleteOptions& options,
                  DeletePlan& out);

} // namespace frame::editor::del

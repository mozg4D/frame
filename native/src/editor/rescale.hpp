#pragma once

#include "core/math.hpp"
#include "editor/parent_edit.hpp"

#include <span>

namespace frame::editor {

inline constexpr u32 kRescaleSelected = 1u << 0; // Input: entity is selected
inline constexpr u32 kRescaleRoot     = 1u << 8; // Output: entity is a rescaled transform root

struct RescaleRow {
    u32         txParent = kInvalidU32; // Transform parent row index (kInvalidU32 if root or direct Cloner child)
    u32         flags    = 0u;
    PackedFrame local{};                // Input: local mm frame (12 f64); Output (if kRescaleRoot): rescaled local mm frame
    Vec3d       pivot{};                // Input: local pivot position (3 f64, mm)
};
static_assert(sizeof(RescaleRow) == 128 && alignof(RescaleRow) == 8);

enum class RescaleStatus : u32 {
    Invalid   = 0u,
    Unchanged = 1u,
    Changed   = 2u,
};

// Shared transform-graph Rescale planner for both Desktop SceneStore and PWA/WASM.
// - Empty selection scales every transform root (txParent == kInvalidU32) about world origin 0.
// - Explicit selection scales each selected transform root (no proper selected transform ancestor)
//   about its fixed local pivot once.
// - Stages all root locals and verifies every affected root + transform-descendant world frame
//   before mutating any row. Returns Invalid with zero mutations on any error, cycle, or overflow.
RescaleStatus planRescale(std::span<RescaleRow> rows, f64 factor);

} // namespace frame::editor

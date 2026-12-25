#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace frame::editor {

// One transient row per object. Siblings stay in authoring order even when
// only the returned branches are projected. All distances in mm.
// Shape denotes a FrameSpline input (including solids and generators).
enum class InspectionKind : uint32_t { Other, Group, Shape, Instance, Target };
constexpr bool inspectionBranch(InspectionKind kind) {
    return kind == InspectionKind::Group || kind == InspectionKind::Target;
}
struct InspectionRow {
    uint32_t parent = UINT32_MAX;
    InspectionKind kind = InspectionKind::Other;
    uint32_t firstSource = UINT32_MAX, nextSource = UINT32_MAX, pending = 0;
    uint32_t geometry = 0;
    // A group or Target without geometry supplies its world origin in min
    // and the local pixel scale in max[0]. Only geometry propagates upward.
    std::array<double, 3> min{}, max{};
};

// Returns ordered direct source links and the world box of every group and Target.
// Work and storage are linear even for a deep unsorted tree.
// Discard all scratch on invalid input. No scene, GPU or history writes.
bool inspectGroups(std::span<InspectionRow> rows);

} // namespace frame::editor

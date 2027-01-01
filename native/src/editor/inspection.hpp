#pragma once

#include "core/math.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace frame::clearance { struct ProjectionCopy; }

namespace frame::editor {

// Accumulate in the caller's space. Occurrence frames already include
// their source mesh origin. Direct mesh owners must place it once.
struct PointBounds {
    static constexpr f64 inf = std::numeric_limits<f64>::infinity();
    Vec3d min{inf, inf, inf}, max{-inf, -inf, -inf};
    bool empty() const { return min.x > max.x; }
    void add(Vec3d p) {
        min.x = std::min(min.x, p.x); min.y = std::min(min.y, p.y); min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x); max.y = std::max(max.y, p.y); max.z = std::max(max.z, p.z);
    }
    void addPoints(const Mat4d& frame, std::span<const Vec3f> points) {
        for (const auto& p : points) add(frame.transformPoint({p.x, p.y, p.z}));
    }
    // A local box is exact under axis permutations, translations and scales.
    // Under rotation or shear it can only prove containment. Refine an
    // extending box with the actual vertices to preserve exact dimensions.
    static bool valid(const auto& box) {
        return box.min.x <= box.max.x && box.min.y <= box.max.y && box.min.z <= box.max.z;
    }
    bool addExactBox(const Mat4d& frame, const auto& box) {
        for (int i = 0; i < 3; ++i)
            if ((frame.m[i] != 0.) + (frame.m[i + 4] != 0.) + (frame.m[i + 8] != 0.) > 1) return false;
        add(frame.transformPoint({box.min.x, box.min.y, box.min.z}));
        add(frame.transformPoint({box.max.x, box.max.y, box.max.z}));
        return true;
    }
    void addGeometry(const Mat4d& frame, const Aabb3f& box, std::span<const Vec3f> points) {
        if (points.empty()) return addBox(frame, box);
        if (valid(box)) {
            if (addExactBox(frame, box)) return;
            if (!empty()) {
                PointBounds hull;
                hull.addBox(frame, box);
                if (min.x <= hull.min.x && min.y <= hull.min.y && min.z <= hull.min.z &&
                    max.x >= hull.max.x && max.y >= hull.max.y && max.z >= hull.max.z) return;
            }
        }
        addPoints(frame, points);
    }
    void addBox(const Mat4d& frame, const auto& b) {
        if (!valid(b)) return;
        for (u32 i = 0; i < 8; ++i)
            add(frame.transformPoint({i & 1 ? b.max.x : b.min.x,
                                      i & 2 ? b.max.y : b.min.y,
                                      i & 4 ? b.max.z : b.min.z}));
    }
};

// Occurrences are already placed. A conservative or stale local box may
// supply a preview, but only attained extrema may retire a vertex reduction.
enum class ExtentMode : u32 { Objects, Components, Direction };
struct GeometryExtent {
    Mat4d frame;
    PointBounds box;
    u32 previous = kInvalidU32, trusted = 0;
};
struct ExtentPlan {
    PointBounds exact, preview;
    u32 count = 0;
};
struct ExtentDispatch {
    std::array<f32, 16> matrix;
    f64 shift;
    u32 index, reserved;
};
// The packed dispatch list overwrites the consumed prefix of rows. The caller
// provides one projection record per directional row, no extra allocation.
bool planExtents(const Mat4d& basis, std::span<GeometryExtent> rows, ExtentMode mode,
                 std::span<clearance::ProjectionCopy> copies, ExtentPlan& plan);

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

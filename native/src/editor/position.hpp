#pragma once

#include "core/math.hpp"

namespace frame { enum class ViewKind : u8; }

namespace frame::editor {

struct SplinePlacement { Mat4d local, pivot; };
bool placeSpline(ViewKind view, SplinePlacement& result, const Mat4d* drawingPlane = nullptr);

// Host units are consistent within one operation. The journal binds the pair
// to a stable owner. No world frame, selection or geometry is retained here.
struct PositionChange {
    Vec3d before, after;
};
enum class PositionResult : u32 { Invalid, Unchanged, Changed };

// A journal can validate either side without applying it to a dummy frame.
bool validPosition(Vec3d position);

// Set one coordinate of the pivot, preserving the linear frame and all
// unedited axes. Object coordinates use the rigid axes of the parent.
PositionResult placePosition(const Mat4d& local, const Mat4d& parent, Vec3d pivot,
                             u32 axis, f64 value, bool objectSpace, PositionChange& change);
bool writePosition(Mat4d& local, const PositionChange& change, bool inverse);

} // namespace frame::editor

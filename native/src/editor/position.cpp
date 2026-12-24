#include "editor/position.hpp"

namespace frame::editor {
bool validPosition(Vec3d v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
namespace {
f64 component(Vec3d v, u32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}
}

PositionResult placePosition(const Mat4d& local, const Mat4d& parent, Vec3d pivot,
                             u32 axis, f64 value, bool objectSpace, PositionChange& change) {
    if (axis > 2 || !std::isfinite(value) || !validPosition(pivot)) return PositionResult::Invalid;
    for (const auto v : local.m) if (!std::isfinite(v)) return PositionResult::Invalid;
    for (const auto v : parent.m) if (!std::isfinite(v)) return PositionResult::Invalid;

    // Remove the reference origin before multiplying. A distant parent must
    // not swallow the fractional part of an object-space position.
    Mat4d basis = parent;
    basis.m[12] = basis.m[13] = basis.m[14] = 0.;
    if (objectSpace) {
        Mat4d inverse{};
        if (!Mat4d::tryInverseAffine(Mat4d::polarDecomposeBasis(basis), inverse))
            return PositionResult::Invalid;
        basis = Mat4d::mulAffine(inverse, basis);
    }
    Mat4d inverse{};
    if (!Mat4d::tryInverseAffine(basis, inverse)) return PositionResult::Invalid;
    const auto before = local.translationVec();
    const auto offset = local.transformVector(pivot);
    const auto origin = objectSpace ? 0. : parent.m[12 + axis];
    const auto requested = value - origin;
    const auto current = component(basis.transformVector(before + offset), axis);
    if (!std::isfinite(current) || !std::isfinite(requested)) return PositionResult::Invalid;
    if (current == requested || origin + current == value) return PositionResult::Unchanged;

    // Resolve the coordinate directly for an axis-aligned row. Adding a
    // rounded delta to the old translation loses 0.25 in 2^54 -> 42.25.
    const auto solve = [&](u32 k) {
        const auto direction = inverse.m[4 * axis + k];
        const auto start = component(before, k);
        if (direction == 0.) return start;
        const auto weight = basis.m[4 * k + axis];
        if (weight != 0. && basis.m[4 * ((k + 1) % 3) + axis] == 0. &&
            basis.m[4 * ((k + 2) % 3) + axis] == 0.)
            return requested / weight - component(offset, k);
        return start + direction * (requested - current);
    };
    const Vec3d after{solve(0), solve(1), solve(2)};
    if (!validPosition(after)) return PositionResult::Invalid;
    if (after.x == before.x && after.y == before.y && after.z == before.z) return PositionResult::Unchanged;
    change = {before, after};
    return PositionResult::Changed;
}

bool writePosition(Mat4d& local, const PositionChange& change, bool inverse) {
    const auto position = inverse ? change.before : change.after;
    if (!validPosition(position)) return false;
    local.m[12] = position.x;
    local.m[13] = position.y;
    local.m[14] = position.z;
    return true;
}

} // namespace frame::editor

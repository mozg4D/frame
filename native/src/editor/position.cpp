#include "editor/position.hpp"
#include "scene/viewport_camera.hpp"

namespace frame::editor {
// The authored curve stays in its view plane. Perspective presents neutral PSR.
bool placeSpline(ViewKind view, SplinePlacement& result, const Mat4d* drawingPlane) {
    result = {};
    auto& m = result.local.m;
    if (view == ViewKind::Perspective && drawingPlane) {
        result.local = *drawingPlane;
    } else if (view == ViewKind::Front) {
        m[0] = m[10] = 0;
        m[2] = -1;
        m[8] = 1;
    } else if (view != ViewKind::Right) {
        m[5] = m[10] = 0;
        m[6] = 1;
        m[9] = -1;
    }
    return view != ViewKind::Perspective || Mat4d::tryInverseAffine(result.local, result.pivot);
}

bool validPosition(Vec3d v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
namespace {
f64 component(Vec3d v, u32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

// Double-double (106-bit) arithmetic using IEEE-754 FMA to eliminate catastrophic
// cancellation on rotated distant parents and sub-ULP pivot offsets (B-13).
struct DD {
    f64 hi = 0.0;
    f64 lo = 0.0;
};

DD twoSum(f64 a, f64 b) {
    const f64 s = a + b;
    const f64 v = s - a;
    return {s, (a - (s - v)) + (b - v)};
}

DD twoProd(f64 a, f64 b) {
    const f64 p = a * b;
    return {p, std::fma(a, b, -p)};
}

DD ddAdd(DD a, DD b) {
    const DD s = twoSum(a.hi, b.hi);
    const DD t = twoSum(a.lo, b.lo);
    const DD c = twoSum(s.hi, s.lo + t.hi);
    return twoSum(c.hi, c.lo + t.lo);
}

DD ddSub(DD a, DD b) {
    return ddAdd(a, {-b.hi, -b.lo});
}

DD ddMul(DD a, DD b) {
    const DD p = twoProd(a.hi, b.hi);
    return twoSum(p.hi, p.lo + (a.hi * b.lo + a.lo * b.hi));
}

DD ddDot(Vec3d a, Vec3d b) {
    return ddAdd(ddAdd(twoProd(a.x, b.x), twoProd(a.y, b.y)), twoProd(a.z, b.z));
}
}

PositionResult placePosition(const Mat4d& local, const Mat4d& parent, Vec3d pivot,
                             u32 axis, f64 value, bool objectSpace, PositionChange& change) {
    if (axis > 2 || !std::isfinite(value) || !validPosition(pivot)) return PositionResult::Invalid;
    for (const auto v : local.m) if (!std::isfinite(v)) return PositionResult::Invalid;
    for (const auto v : parent.m) if (!std::isfinite(v)) return PositionResult::Invalid;

    // Remove the reference origin before multiplying. A distant parent must
    // not swallow the fractional part of an object-space position.
    // Note: objectSpace uses inv(polarDecomposeBasis(parent))*parent to stay exact
    // with the read-side right-handed referenceFrame() (FM.rigid / polarDecomposeBasis).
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
    const Vec3d rowAxis{basis.m[axis], basis.m[4 + axis], basis.m[8 + axis]};
    // Project before and offset separately in double-double so sub-ULP pivot offsets
    // at 2^54 mm are never lost before subtraction (B-13).
    const DD curBefore = ddDot(rowAxis, before);
    const DD curOffset = ddDot(rowAxis, offset);
    const DD currentDD = ddAdd(curBefore, curOffset);
    if (!std::isfinite(currentDD.hi) || !std::isfinite(requested)) return PositionResult::Invalid;
    const DD deltaDD = ddSub(ddSub(DD{requested, 0.0}, curBefore), curOffset);
    if ((deltaDD.hi == 0.0 && deltaDD.lo == 0.0) ||
        (origin != 0.0 && origin + currentDD.hi == value)) {
        return PositionResult::Unchanged;
    }

    // Refine column `axis` of `inverse` by one double-double Newton step so
    // basis * (dirHi + dirLo) == e_axis to ~106 bits even when basis * inverse
    // differs from identity by 1 ULP (e.g. glibc cos(pi/4) != sin(pi/4)).
    const Vec3d dirHi{inverse.m[4 * axis], inverse.m[4 * axis + 1], inverse.m[4 * axis + 2]};
    Vec3d invRes{};
    for (u32 r = 0; r < 3; ++r) {
        const Vec3d rowR{basis.m[r], basis.m[4 + r], basis.m[8 + r]};
        const DD errR = ddSub(DD{r == axis ? 1.0 : 0.0, 0.0}, ddDot(rowR, dirHi));
        const f64 rv = errR.hi + errR.lo;
        if (r == 0) invRes.x = rv;
        else if (r == 1) invRes.y = rv;
        else invRes.z = rv;
    }
    Vec3d dirLo = inverse.transformVector(invRes);
    if (!validPosition(dirLo)) dirLo = {0.0, 0.0, 0.0};

    // Resolve the coordinate directly for an axis-aligned row, or with double-double
    // residual propagation for rotated/sheared rows so 2^54 cancellation never truncates fractions.
    const auto solve = [&](u32 k) {
        const auto direction = component(dirHi, k);
        const auto start = component(before, k);
        if (direction == 0. && component(dirLo, k) == 0.) return start;
        const auto weight = basis.m[4 * k + axis];
        if (weight != 0. && basis.m[4 * ((k + 1) % 3) + axis] == 0. &&
            basis.m[4 * ((k + 2) % 3) + axis] == 0.)
            return requested / weight - component(offset, k);
        const DD dirDD = twoSum(direction, component(dirLo, k));
        const DD sum = ddAdd(DD{start, 0.0}, ddMul(deltaDD, dirDD));
        return sum.hi + sum.lo;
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

#pragma once

#include "geometry/spline_authoring.hpp"

namespace frame::io {

// SVG and DXF expose absolute Bezier control points. A Frame path owns a
// sequence, shared endpoints and two relative handles for each segment.
struct DrawingPath {
    SplineCageData cage;
    u32 firstVert = kInvalidU32;
    u32 lastVert = kInvalidU32;

    explicit DrawingPath(f64 angle) {
        cage.version = 2;
        cage.approxAngle = angle;
    }
    bool beginPath(Vec3d point) {
        if (cage.nextId > kInvalidU32 - 2) return false;
        auto& q = cage.sequences.emplace_back();
        q.id = spline_authoring::nextBase36Id(cage.nextId, 'q');
        firstVert = lastVert = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({spline_authoring::nextBase36Id(cage.nextId, 'v'), point});
        return true;
    }
    bool append(Vec3d ca, Vec3d cb, Vec3d point, bool join) {
        if (cage.nextId > kInvalidU32 - (join ? 1u : 2u)) return false;
        const auto end = join ? firstVert : static_cast<u32>(cage.vertices.size());
        if (lastVert == end) return false;
        if (!join) cage.vertices.push_back({spline_authoring::nextBase36Id(cage.nextId, 'v'), point});
        auto& q = cage.sequences.back();
        if (q.segments.empty()) q.first = lastVert;
        q.segments.push_back(static_cast<u32>(cage.segments.size()));
        auto& segment = cage.segments.emplace_back();
        segment.id = spline_authoring::nextBase36Id(cage.nextId, 's');
        segment.a = lastVert;
        segment.b = end;
        segment.ha = ca - cage.vertices[lastVert].pos;
        segment.hb = cb - cage.vertices[end].pos;
        segment.sequence = q.id;
        lastVert = end;
        return true;
    }
    template<typename Emit>
    static bool splitLoop(Vec3d point, Vec3d ca, Vec3d cb, Emit emit) {
        // A nonconstant cubic returning to its start needs a distinct knot.
        // Its midpoint can coincide with the endpoints, for example when
        // the two handles are opposites. Split the two lobes in that case.
        const auto split = spline_authoring::cubicSplitAt({point, ca, cb, point}, .5);
        const auto& mid = split.first[3];
        const bool coincident = mid.x == point.x && mid.y == point.y && mid.z == point.z;
        auto half = [&](const auto& span, bool close) {
            if (!coincident) return emit(span, close);
            const auto [left, right] = spline_authoring::cubicSplitAt(span, .5);
            return emit(left, false) && emit(right, close);
        };
        return half(split.first, false) && half(split.second, true);
    }
};

} // namespace frame::io

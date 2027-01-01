#pragma once

#include "geometry/spline_patch.hpp"

namespace frame {

inline SplineCageData makeTestCurvedCubeCage(f32 halfExtent = 1.0f, f32 bulge = 0.35f) {
    SplineCageData d{};
    d.version = 4;
    d.approxAngle = 10.0;

    // 8 cube corners
    const f64 h = static_cast<f64>(halfExtent);
    const Vec3d corners[8] = {
        {-h, -h, -h}, {+h, -h, -h}, {+h, +h, -h}, {-h, +h, -h},
        {-h, -h, +h}, {+h, -h, +h}, {+h, +h, +h}, {-h, +h, +h}
    };
    for (int i = 0; i < 8; ++i) {
        d.vertices.push_back({"v" + std::to_string(i), corners[i]});
    }

    // 12 edges with outward tangent handles creating a smooth rounded pillow-cube
    const u32 edges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0}, // back (-Z)
        {4, 5}, {5, 6}, {6, 7}, {7, 4}, // front (+Z)
        {0, 4}, {1, 5}, {2, 6}, {3, 7}  // connecting Z
    };
    const f64 b = static_cast<f64>(bulge) * h;
    for (int i = 0; i < 12; ++i) {
        const u32 a = edges[i][0], c = edges[i][1];
        const Vec3d pa = corners[a], pb = corners[c];
        const Vec3d dir = pb - pa;
        const Vec3d midDir = normalize((pa + pb) * 0.5);
        SplineSegment seg{};
        seg.id = "e" + std::to_string(i);
        seg.a  = a;
        seg.b  = c;
        seg.ha = dir * (1.0 / 3.0) + midDir * b;
        seg.hb = (-dir) * (1.0 / 3.0) + midDir * b;
        seg.sequence = "q" + std::to_string(i);
        seg.hasSoft = true;
        seg.soft = true;
        d.segments.push_back(seg);
        d.sequences.push_back({seg.sequence, false, a, {static_cast<u32>(i)}});
    }

    // 6 quad faces with consistent outward winding
    auto addQuad = [&](std::array<SplineCellEdgeRef, 4> refs) {
        SplineCell cell{};
        cell.loops.push_back({refs[0], refs[1], refs[2], refs[3]});
        d.sourceCells.push_back(std::move(cell));
    };
    addQuad({{{4, false}, {5, false}, {6, false}, {7, false}}});   // +Z
    addQuad({{{3, true},  {2, true},  {1, true},  {0, true}}});    // -Z
    addQuad({{{1, false}, {10, false},{5, true},  {9, true}}});    // +X
    addQuad({{{8, false}, {7, true},  {11, true}, {3, false}}});   // -X
    addQuad({{{2, false}, {11, false},{6, true},  {10, true}}});   // +Y
    addQuad({{{0, false}, {9, false}, {4, true},  {8, true}}});    // -Y
    d.nextId = 32;
    return d;
}

} // namespace frame

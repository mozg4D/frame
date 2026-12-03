#include "geometry/frame_parametric.hpp"

#include "geometry/cad_generators.hpp"
#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace frame::parametric {

namespace {

u32 segmentsForApproxAngle(f64 approxAngleDeg, u32 minSegs = 12, u32 maxSegs = 96) {
    const f64 a = std::clamp(approxAngleDeg, 3.0, 60.0);
    return std::clamp<u32>(static_cast<u32>(std::ceil(360.0 / a)), minSegs, maxSegs);
}

struct DinNutDim { f64 d, s, h, flange, c; };
constexpr DinNutDim kDinNuts[] = {
    { 3.0,  5.5,  2.4,  8.0, 0.8},
    { 4.0,  7.0,  3.2, 10.0, 1.0},
    { 5.0,  8.0,  4.0, 11.8, 1.1},
    { 6.0, 10.0,  5.0, 14.2, 1.2},
    { 8.0, 13.0,  6.5, 17.9, 1.4},
    {10.0, 17.0,  8.0, 21.8, 1.5},
    {12.0, 19.0, 10.0, 26.0, 1.8},
    {16.0, 24.0, 13.0, 34.5, 2.4},
    {20.0, 30.0, 16.0, 42.8, 3.0},
};

struct DinWasherDim { f64 d, id, od, t; };
constexpr DinWasherDim kDinWashers125[] = {
    { 3.0,  3.2,  7.0, 0.5},
    { 4.0,  4.3,  9.0, 0.8},
    { 5.0,  5.3, 10.0, 1.0},
    { 6.0,  6.4, 12.0, 1.6},
    { 8.0,  8.4, 16.0, 1.6},
    {10.0, 10.5, 20.0, 2.0},
    {12.0, 13.0, 24.0, 2.5},
    {16.0, 17.0, 30.0, 3.0},
    {20.0, 21.0, 37.0, 3.0},
};

struct DinBoltDim { f64 d, headCyl, headHex, hCyl, hHex, driveHex; };
constexpr DinBoltDim kDinBolts[] = {
    { 3.0,  5.5,  5.5,  3.0,  2.0,  2.5},
    { 4.0,  7.0,  7.0,  4.0,  2.8,  3.0},
    { 5.0,  8.5,  8.0,  5.0,  3.5,  4.0},
    { 6.0, 10.0, 10.0,  6.0,  4.0,  5.0},
    { 8.0, 13.0, 13.0,  8.0,  5.3,  6.0},
    {10.0, 16.0, 17.0, 10.0,  6.4,  8.0},
    {12.0, 18.0, 19.0, 12.0,  7.5, 10.0},
    {16.0, 24.0, 24.0, 16.0, 10.0, 14.0},
    {20.0, 30.0, 30.0, 20.0, 12.5, 17.0},
};

template <typename T, size_t N>
const T& findNearestDin(const T (&table)[N], f64 dMm) {
    size_t best = 0;
    f64 bestDiff = 1e30;
    for (size_t i = 0; i < N; ++i) {
        const f64 diff = std::abs(table[i].d - dMm);
        if (diff < bestDiff) { bestDiff = diff; best = i; }
    }
    return table[best];
}

// Helper: append closed annular prism/ring stack (for Tube, Nut, Washer, Bolt)
struct MeshBuilder {
    std::vector<Vec3f> pos;
    std::vector<u32>   idx;
    std::vector<Vec2f> cornerUvs;
    std::vector<u8>    triEdgeFlags; // bit0=bc, bit1=ca, bit2=ab

    u32 addV(Vec3f p) {
        const u32 id = static_cast<u32>(pos.size());
        pos.push_back(p);
        return id;
    }

    void addTri(u32 a, u32 b, u32 c, Vec2f uva, Vec2f uvb, Vec2f uvc, u8 ef = 0u) {
        idx.push_back(a); idx.push_back(b); idx.push_back(c);
        cornerUvs.push_back(uva); cornerUvs.push_back(uvb); cornerUvs.push_back(uvc);
        triEdgeFlags.push_back(ef);
    }

    void addQuad(u32 a, u32 b, u32 c, u32 d,
                 Vec2f uva, Vec2f uvb, Vec2f uvc, Vec2f uvd,
                 bool eAB = false, bool eBC = false, bool eCD = false, bool eDA = false) {
        const u8 m1 = static_cast<u8>((eBC ? 1u : 0u) | (eAB ? 4u : 0u));
        const u8 m2 = static_cast<u8>((eCD ? 1u : 0u) | (eDA ? 2u : 0u));
        addTri(a, b, c, uva, uvb, uvc, m1);
        addTri(a, c, d, uva, uvc, uvd, m2);
    }

    // Adds a vertical cylinder / frustum / polygonal prism between y0 (r0) and y1 (r1)
    void addRevolvedWall(u32 segs, f32 r0, f32 y0, f32 r1, f32 y1, bool inward = false,
                         bool sharpVertical = false, f32 phaseRad = 0.0f) {
        std::vector<u32> bRing(segs), tRing(segs);
        for (u32 i = 0; i < segs; ++i) {
            const f32 ang = phaseRad + (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(segs);
            const f32 ca = std::cos(ang), sa = std::sin(ang);
            bRing[i] = addV({r0 * ca, y0, r0 * sa});
            tRing[i] = addV({r1 * ca, y1, r1 * sa});
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 ni = (i + 1u) % segs;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs);
            if (!inward) {
                addQuad(bRing[i], bRing[ni], tRing[ni], tRing[i],
                        {u0, 0.0f}, {u1, 0.0f}, {u1, 1.0f}, {u0, 1.0f},
                        true, sharpVertical, true, sharpVertical);
            } else {
                addQuad(bRing[ni], bRing[i], tRing[i], tRing[ni],
                        {u1, 0.0f}, {u0, 0.0f}, {u0, 1.0f}, {u1, 1.0f},
                        true, sharpVertical, true, sharpVertical);
            }
        }
    }

    // Adds a flat annular disc at height y between rInner and rOuter (outward normal +Y if top, -Y if !top)
    void addAnnulus(u32 segs, f32 rInner, f32 rOuter, f32 y, bool top, f32 phaseRad = 0.0f) {
        std::vector<u32> inR(segs), outR(segs);
        for (u32 i = 0; i < segs; ++i) {
            const f32 ang = phaseRad + (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(segs);
            const f32 ca = std::cos(ang), sa = std::sin(ang);
            inR[i]  = addV({rInner * ca, y, rInner * sa});
            outR[i] = addV({rOuter * ca, y, rOuter * sa});
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 ni = (i + 1u) % segs;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs);
            if (top) {
                addQuad(outR[ni], outR[i], inR[i], inR[ni],
                        {u1, 1.0f}, {u0, 1.0f}, {u0, 0.0f}, {u1, 0.0f},
                        true, false, true, false);
            } else {
                addQuad(outR[i], outR[ni], inR[ni], inR[i],
                        {u0, 1.0f}, {u1, 1.0f}, {u1, 0.0f}, {u0, 0.0f},
                        true, false, true, false);
            }
        }
    }

    // Adds a solid flat disc at height y with radius r (top = +Y normal)
    void addDisk(u32 segs, f32 r, f32 y, bool top, f32 phaseRad = 0.0f) {
        const u32 center = addV({0.0f, y, 0.0f});
        std::vector<u32> ring(segs);
        for (u32 i = 0; i < segs; ++i) {
            const f32 ang = phaseRad + (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(segs);
            ring[i] = addV({r * std::cos(ang), y, r * std::sin(ang)});
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 ni = (i + 1u) % segs;
            const f32 a0 = phaseRad + (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(segs);
            const f32 a1 = phaseRad + (2.0f * kPiF * static_cast<f32>(i + 1u)) / static_cast<f32>(segs);
            const Vec2f uv0{0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0)};
            const Vec2f uv1{0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1)};
            if (top) addTri(center, ring[ni], ring[i], {0.5f, 0.5f}, uv1, uv0, 1u);
            else     addTri(center, ring[i], ring[ni], {0.5f, 0.5f}, uv0, uv1, 1u);
        }
    }

    // Connects an outer polygon of `nOut` sides with an inner circle of `nIn` sides at height y (exact ring bridge)
    void addHexToCircleCap(f32 hexAcrossFlats, f32 innerR, u32 circleSegs, f32 y, bool top) {
        const u32 segs = std::max<u32>(6u, (circleSegs / 6u) * 6u);
        const u32 perSide = segs / 6u;
        const f32 rCorner = hexAcrossFlats / std::sqrt(3.0f);
        std::vector<u32> outR(segs), inR(segs);
        for (u32 side = 0; side < 6u; ++side) {
            const f32 a0 = static_cast<f32>(side) * (kPiF / 3.0f);
            const f32 a1 = static_cast<f32>(side + 1u) * (kPiF / 3.0f);
            const Vec2f p0{rCorner * std::cos(a0), rCorner * std::sin(a0)};
            const Vec2f p1{rCorner * std::cos(a1), rCorner * std::sin(a1)};
            for (u32 k = 0; k < perSide; ++k) {
                const u32 idxS = side * perSide + k;
                const f32 t = static_cast<f32>(k) / static_cast<f32>(perSide);
                const Vec2f op{p0.x + (p1.x - p0.x) * t, p0.y + (p1.y - p0.y) * t};
                const f32 ang = std::atan2(op.y, op.x);
                outR[idxS] = addV({op.x, y, op.y});
                inR[idxS]  = addV({innerR * std::cos(ang), y, innerR * std::sin(ang)});
            }
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 ni = (i + 1u) % segs;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs);
            if (top) {
                addQuad(outR[ni], outR[i], inR[i], inR[ni],
                        {u1, 1.0f}, {u0, 1.0f}, {u0, 0.0f}, {u1, 0.0f},
                        true, false, true, false);
            } else {
                addQuad(outR[i], outR[ni], inR[ni], inR[i],
                        {u0, 1.0f}, {u1, 1.0f}, {u1, 0.0f}, {u0, 0.0f},
                        true, false, true, false);
            }
        }
    }

    void finalize(CanonicalMesh& outMesh, const std::string& name, f32 creaseDeg = 44.0f) {
        outMesh = CanonicalMesh{};
        outMesh.name           = name;
        outMesh.positions      = std::move(pos);
        outMesh.indices        = std::move(idx);
        outMesh.creaseAngleDeg = creaseDeg;
        outMesh.triEdgeFlags   = std::move(triEdgeFlags);
        outMesh.hasAuthoredUv  = true;
        outMesh.computeCreaseNormals(cornerUvs);
        outMesh.recomputeBounds();
    }
};

// =============================================================================
// Compact Built-in Closed-Outline Vector Font for Parametric 3D Text Splines
// Each glyph is defined as 1+ strokes in normalized [0..0.65] x [0..1.0] box,
// thickened into clean closed clockwise/CCW outline loops ready for Extrude!
// =============================================================================

struct StrokeSeg { f32 x0, y0, x1, y1; };

void getGlyphStrokes(char ch, std::vector<StrokeSeg>& out) {
    out.clear();
    const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    auto S = [&](f64 x0, f64 y0, f64 x1, f64 y1) {
        out.push_back({static_cast<f32>(x0), static_cast<f32>(y0), static_cast<f32>(x1), static_cast<f32>(y1)});
    };
    switch (c) {
    case 'A': S(0,0,0.3,1); S(0.3,1,0.6,0); S(0.12,0.38,0.48,0.38); break;
    case 'B': S(0,0,0,1); S(0,1,0.45,1); S(0.45,1,0.58,0.86); S(0.58,0.86,0.58,0.62); S(0.58,0.62,0.45,0.52); S(0,0.52,0.45,0.52); S(0.45,0.52,0.6,0.38); S(0.6,0.38,0.6,0.14); S(0.6,0.14,0.45,0); S(0.45,0,0,0); break;
    case 'C': S(0.6,0.85,0.45,1); S(0.45,1,0.15,1); S(0.15,1,0,0.82); S(0,0.82,0,0.18); S(0,0.18,0.15,0); S(0.15,0,0.45,0); S(0.45,0,0.6,0.15); break;
    case 'D': S(0,0,0,1); S(0,1,0.38,1); S(0.38,1,0.6,0.78); S(0.6,0.78,0.6,0.22); S(0.6,0.22,0.38,0); S(0.38,0,0,0); break;
    case 'E': S(0,0,0,1); S(0,1,0.58,1); S(0,0.52,0.46,0.52); S(0,0,0.58,0); break;
    case 'F': S(0,0,0,1); S(0,1,0.58,1); S(0,0.52,0.46,0.52); break;
    case 'G': S(0.6,0.85,0.45,1); S(0.45,1,0.15,1); S(0.15,1,0,0.82); S(0,0.82,0,0.18); S(0,0.18,0.15,0); S(0.15,0,0.48,0); S(0.48,0,0.6,0.16); S(0.6,0.16,0.6,0.46); S(0.6,0.46,0.34,0.46); break;
    case 'H': S(0,0,0,1); S(0.6,0,0.6,1); S(0,0.52,0.6,0.52); break;
    case 'I': S(0.1,1,0.5,1); S(0.3,1,0.3,0); S(0.1,0,0.5,0); break;
    case 'J': S(0.1,1,0.58,1); S(0.45,1,0.45,0.18); S(0.45,0.18,0.3,0); S(0.3,0,0.12,0); S(0.12,0,0,0.16); break;
    case 'K': S(0,0,0,1); S(0.58,1,0,0.48); S(0.18,0.62,0.6,0); break;
    case 'L': S(0,1,0,0); S(0,0,0.56,0); break;
    case 'M': S(0,0,0,1); S(0,1,0.3,0.42); S(0.3,0.42,0.6,1); S(0.6,1,0.6,0); break;
    case 'N': S(0,0,0,1); S(0,1,0.6,0); S(0.6,0,0.6,1); break;
    case 'O': S(0.16,1,0.44,1); S(0.44,1,0.6,0.82); S(0.6,0.82,0.6,0.18); S(0.6,0.18,0.44,0); S(0.44,0,0.16,0); S(0.16,0,0,0.18); S(0,0.18,0,0.82); S(0,0.82,0.16,1); break;
    case 'P': S(0,0,0,1); S(0,1,0.44,1); S(0.44,1,0.6,0.86); S(0.6,0.86,0.6,0.62); S(0.6,0.62,0.44,0.48); S(0.44,0.48,0,0.48); break;
    case 'Q': S(0.16,1,0.44,1); S(0.44,1,0.6,0.82); S(0.6,0.82,0.6,0.18); S(0.6,0.18,0.44,0); S(0.44,0,0.16,0); S(0.16,0,0,0.18); S(0,0.18,0,0.82); S(0,0.82,0.16,1); S(0.38,0.22,0.64,-0.06); break;
    case 'R': S(0,0,0,1); S(0,1,0.44,1); S(0.44,1,0.6,0.86); S(0.6,0.86,0.6,0.64); S(0.6,0.64,0.44,0.5); S(0.44,0.5,0,0.5); S(0.32,0.5,0.6,0); break;
    case 'S': S(0.58,0.86,0.44,1); S(0.44,1,0.14,1); S(0.14,1,0,0.86); S(0,0.86,0,0.64); S(0,0.64,0.16,0.52); S(0.16,0.52,0.44,0.48); S(0.44,0.48,0.6,0.34); S(0.6,0.34,0.6,0.14); S(0.6,0.14,0.44,0); S(0.44,0,0.14,0); S(0.14,0,0,0.14); break;
    case 'T': S(0,1,0.6,1); S(0.3,1,0.3,0); break;
    case 'U': S(0,1,0,0.2); S(0,0.2,0.16,0); S(0.16,0,0.44,0); S(0.44,0,0.6,0.2); S(0.6,0.2,0.6,1); break;
    case 'V': S(0,1,0.3,0); S(0.3,0,0.6,1); break;
    case 'W': S(0,1,0.14,0); S(0.14,0,0.3,0.52); S(0.3,0.52,0.46,0); S(0.46,0,0.6,1); break;
    case 'X': S(0,1,0.6,0); S(0.6,1,0,0); break;
    case 'Y': S(0,1,0.3,0.52); S(0.6,1,0.3,0.52); S(0.3,0.52,0.3,0); break;
    case 'Z': S(0,1,0.6,1); S(0.6,1,0,0); S(0,0,0.6,0); break;
    case '0': S(0.16,1,0.44,1); S(0.44,1,0.6,0.82); S(0.6,0.82,0.6,0.18); S(0.6,0.18,0.44,0); S(0.44,0,0.16,0); S(0.16,0,0,0.18); S(0,0.18,0,0.82); S(0,0.82,0.16,1); S(0.12,0.18,0.48,0.82); break;
    case '1': S(0.12,0.8,0.32,1); S(0.32,1,0.32,0); S(0.1,0,0.54,0); break;
    case '2': S(0,0.82,0.16,1); S(0.16,1,0.44,1); S(0.44,1,0.6,0.82); S(0.6,0.82,0.6,0.64); S(0.6,0.64,0,0); S(0,0,0.6,0); break;
    case '3': S(0,0.86,0.16,1); S(0.16,1,0.44,1); S(0.44,1,0.6,0.84); S(0.6,0.84,0.6,0.64); S(0.6,0.64,0.44,0.52); S(0.2,0.52,0.44,0.52); S(0.44,0.52,0.6,0.38); S(0.6,0.38,0.6,0.16); S(0.6,0.16,0.44,0); S(0.44,0,0.16,0); S(0.16,0,0,0.14); break;
    case '4': S(0.46,0,0.46,1); S(0.46,1,0,0.34); S(0,0.34,0.6,0.34); break;
    case '5': S(0.58,1,0.06,1); S(0.06,1,0.04,0.54); S(0.04,0.54,0.44,0.54); S(0.44,0.54,0.6,0.4); S(0.6,0.4,0.6,0.16); S(0.6,0.16,0.44,0); S(0.44,0,0.14,0); S(0.14,0,0,0.14); break;
    case '6': S(0.56,0.88,0.42,1); S(0.42,1,0.16,1); S(0.16,1,0,0.8); S(0,0.8,0,0.18); S(0,0.18,0.16,0); S(0.16,0,0.44,0); S(0.44,0,0.6,0.18); S(0.6,0.18,0.6,0.42); S(0.6,0.42,0.44,0.54); S(0.44,0.54,0,0.54); break;
    case '7': S(0,1,0.6,1); S(0.6,1,0.2,0); break;
    case '8': S(0.16,0.52,0.44,0.52); S(0.16,1,0.44,1); S(0.44,1,0.58,0.86); S(0.58,0.86,0.58,0.64); S(0.58,0.64,0.44,0.52); S(0.16,0.52,0.02,0.64); S(0.02,0.64,0.02,0.86); S(0.02,0.86,0.16,1); S(0.44,0.52,0.6,0.38); S(0.6,0.38,0.6,0.14); S(0.6,0.14,0.44,0); S(0.44,0,0.16,0); S(0.16,0,0,0.14); S(0,0.14,0,0.38); S(0,0.38,0.16,0.52); break;
    case '9': S(0.04,0.12,0.18,0); S(0.18,0,0.44,0); S(0.44,0,0.6,0.2); S(0.6,0.2,0.6,0.82); S(0.6,0.82,0.44,1); S(0.44,1,0.16,1); S(0.16,1,0,0.82); S(0,0.82,0,0.58); S(0,0.58,0.16,0.46); S(0.16,0.46,0.6,0.46); break;
    case '-': S(0.1,0.5,0.5,0.5); break;
    case '/': S(0.05,0,0.55,1); break;
    case '.': S(0.24,0.02,0.34,0.12); break;
    case ':': S(0.24,0.12,0.34,0.22); S(0.24,0.72,0.34,0.82); break;
    default: break;
    }
}

void appendClosedLoopToCage(SplineCageData& cage, const std::vector<Vec3d>& pts) {
    if (pts.size() < 3) return;
    const u32 baseV = static_cast<u32>(cage.vertices.size());
    const u32 baseS = static_cast<u32>(cage.segments.size());
    const u32 seqIdx = static_cast<u32>(cage.sequences.size());
    SplineSequence seq{};
    seq.id     = "q" + std::to_string(seqIdx);
    seq.closed = true;
    seq.first  = baseV;
    for (size_t i = 0; i < pts.size(); ++i) {
        cage.vertices.push_back({"v" + std::to_string(baseV + i), pts[i]});
    }
    for (size_t i = 0; i < pts.size(); ++i) {
        const u32 a = baseV + static_cast<u32>(i);
        const u32 b = baseV + static_cast<u32>((i + 1) % pts.size());
        SplineSegment s{};
        s.id       = "e" + std::to_string(baseS + i);
        s.a        = a;
        s.b        = b;
        s.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(s));
    }
    cage.sequences.push_back(std::move(seq));
    cage.nextId = static_cast<u32>(cage.vertices.size() + cage.segments.size() + 1);
}

} // namespace

f64 parseMetricDiameterMm(std::string_view sizeStr, f64 fallbackMm) {
    if (sizeStr.empty()) return fallbackMm;
    size_t i = 0;
    while (i < sizeStr.size() && !std::isdigit(static_cast<unsigned char>(sizeStr[i])) && sizeStr[i] != '.') ++i;
    if (i >= sizeStr.size()) return fallbackMm;
    const f64 v = std::atof(std::string(sizeStr.substr(i)).c_str());
    return (std::isfinite(v) && v > 0.5 && v <= 120.0) ? v : fallbackMm;
}

bool isParamSolidType(SplineShapeType t) {
    switch (t) {
    case SplineShapeType::Cube:
    case SplineShapeType::Cylinder:
    case SplineShapeType::Tube:
    case SplineShapeType::Sphere:
    case SplineShapeType::Capsule:
    case SplineShapeType::Nut:
    case SplineShapeType::Washer:
    case SplineShapeType::Bolt:
        return true;
    default:
        return false;
    }
}

bool isParamSplineType(SplineShapeType t) {
    switch (t) {
    case SplineShapeType::Square:
    case SplineShapeType::Circle:
    case SplineShapeType::Polyhedron:
    case SplineShapeType::Text:
    case SplineShapeType::Helix:
    case SplineShapeType::Gear:
    case SplineShapeType::Pulley:
        return true;
    default:
        return false;
    }
}

bool generateParamSolid(const ParamSolidDesc& desc, CanonicalMesh& outMesh) {
    MeshBuilder mb;
    const u32 segs = segmentsForApproxAngle(desc.approxAngleDeg, 16, 72);

    switch (desc.shape) {
    case SplineShapeType::Cube: {
        // Frame authored origin: Cube minimum corner at (0, 0, 0) -> [0..sx] x [0..sy] x [0..sz]!
        const f32 sx = static_cast<f32>(std::max(desc.sizeX, 1e-5));
        const f32 sy = static_cast<f32>(std::max(desc.sizeY, 1e-5));
        const f32 sz = static_cast<f32>(std::max(desc.sizeZ, 1e-5));
        const u32 v0 = mb.addV({0,  0,  0 });
        const u32 v1 = mb.addV({sx, 0,  0 });
        const u32 v2 = mb.addV({sx, sy, 0 });
        const u32 v3 = mb.addV({0,  sy, 0 });
        const u32 v4 = mb.addV({0,  0,  sz});
        const u32 v5 = mb.addV({sx, 0,  sz});
        const u32 v6 = mb.addV({sx, sy, sz});
        const u32 v7 = mb.addV({0,  sy, sz});
        mb.addQuad(v4, v5, v6, v7, {0,0},{1,0},{1,1},{0,1}, true, true, true, true); // +Z
        mb.addQuad(v1, v0, v3, v2, {0,0},{1,0},{1,1},{0,1}, true, true, true, true); // -Z
        mb.addQuad(v5, v1, v2, v6, {0,0},{1,0},{1,1},{0,1}, true, true, true, true); // +X
        mb.addQuad(v0, v4, v7, v3, {0,0},{1,0},{1,1},{0,1}, true, true, true, true); // -X
        mb.addQuad(v7, v6, v2, v3, {0,0},{1,0},{1,1},{0,1}, true, true, true, true); // +Y
        mb.addQuad(v0, v1, v5, v4, {0,0},{1,0},{1,1},{0,1}, true, true, true, true); // -Y
        mb.finalize(outMesh, "Cube");
        return true;
    }

    case SplineShapeType::Cylinder: {
        // Frame authored origin: Cylinder bottom centre at (0, 0, 0) -> Y in [0..h]!
        const f32 r = static_cast<f32>(std::max(desc.diameter * 0.5, 1e-5));
        const f32 h = static_cast<f32>(std::max(desc.height, 1e-5));
        mb.addRevolvedWall(segs, r, 0.0f, r, h, false, false);
        mb.addDisk(segs, r, h, true);
        mb.addDisk(segs, r, 0.0f, false);
        mb.finalize(outMesh, "Cylinder");
        return true;
    }

    case SplineShapeType::Tube: {
        // Frame authored origin: Tube bottom centre at (0, 0, 0) -> Y in [0..h]!
        const f32 rOut = static_cast<f32>(std::max(desc.outerDiameter * 0.5, 2e-5));
        const f32 rIn  = static_cast<f32>(std::clamp(desc.innerDiameter * 0.5, 1e-5, desc.outerDiameter * 0.49));
        const f32 h    = static_cast<f32>(std::max(desc.height, 1e-5));
        mb.addRevolvedWall(segs, rOut, 0.0f, rOut, h, false, false);
        mb.addRevolvedWall(segs, rIn,  0.0f, rIn,  h, true,  false);
        mb.addAnnulus(segs, rIn, rOut, h, true);
        mb.addAnnulus(segs, rIn, rOut, 0.0f, false);
        mb.finalize(outMesh, "Tube");
        return true;
    }

    case SplineShapeType::Sphere: {
        const f32 r = static_cast<f32>(std::max(desc.diameter * 0.5, 1e-5));
        const u32 rings = std::max<u32>(8u, segs / 2u);
        const u32 topV = mb.addV({0.0f, +r, 0.0f});
        const u32 botV = mb.addV({0.0f, -r, 0.0f});
        std::vector<std::vector<u32>> grid(rings - 1u);
        for (u32 j = 1; j < rings; ++j) {
            const f32 phi = kPiF * static_cast<f32>(j) / static_cast<f32>(rings);
            const f32 y   = r * std::cos(phi);
            const f32 rr  = r * std::sin(phi);
            grid[j - 1].resize(segs);
            for (u32 i = 0; i < segs; ++i) {
                const f32 th = 2.0f * kPiF * static_cast<f32>(i) / static_cast<f32>(segs);
                grid[j - 1][i] = mb.addV({rr * std::cos(th), y, rr * std::sin(th)});
            }
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 ni = (i + 1u) % segs;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs);
            mb.addTri(topV, grid[0][ni], grid[0][i], {0.5f * (u0 + u1), 0.0f}, {u1, 1.0f / rings}, {u0, 1.0f / rings}, 0u);
            const auto& last = grid.back();
            mb.addTri(botV, last[i], last[ni], {0.5f * (u0 + u1), 1.0f}, {u0, 1.0f - 1.0f / rings}, {u1, 1.0f - 1.0f / rings}, 0u);
        }
        for (u32 j = 0; j + 1 < grid.size(); ++j) {
            const f32 v0 = static_cast<f32>(j + 1) / static_cast<f32>(rings);
            const f32 v1 = static_cast<f32>(j + 2) / static_cast<f32>(rings);
            for (u32 i = 0; i < segs; ++i) {
                const u32 ni = (i + 1u) % segs;
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs);
                mb.addQuad(grid[j][i], grid[j][ni], grid[j + 1][ni], grid[j + 1][i],
                           {u0, v0}, {u1, v0}, {u1, v1}, {u0, v1});
            }
        }
        mb.finalize(outMesh, "Sphere");
        return true;
    }

    case SplineShapeType::Capsule: {
        const f32 r     = static_cast<f32>(std::max(desc.diameter * 0.5, 1e-5));
        const f32 cylH  = static_cast<f32>(std::max(desc.height, 0.0));
        const f32 halfC = 0.5f * cylH;
        const u32 hemi  = std::max<u32>(5u, segs / 4u);

        struct RingSpec { f32 y; f32 rad; f32 v; bool seam; };
        std::vector<RingSpec> rings;
        for (u32 j = 1; j <= hemi; ++j) {
            const f32 phi = (0.5f * kPiF) * static_cast<f32>(j) / static_cast<f32>(hemi);
            rings.push_back({halfC + r * std::cos(phi), r * std::sin(phi), 0.25f * static_cast<f32>(j) / hemi, j == hemi});
        }
        for (u32 j = 0; j < hemi; ++j) {
            const f32 phi = (0.5f * kPiF) * static_cast<f32>(j) / static_cast<f32>(hemi);
            rings.push_back({-halfC - r * std::sin(phi), r * std::cos(phi), 0.75f + 0.25f * static_cast<f32>(j) / hemi, j == 0});
        }

        const u32 topV = mb.addV({0.0f, +halfC + r, 0.0f});
        const u32 botV = mb.addV({0.0f, -halfC - r, 0.0f});
        std::vector<std::vector<u32>> grid(rings.size());
        for (size_t j = 0; j < rings.size(); ++j) {
            grid[j].resize(segs);
            for (u32 i = 0; i < segs; ++i) {
                const f32 th = 2.0f * kPiF * static_cast<f32>(i) / static_cast<f32>(segs);
                grid[j][i] = mb.addV({rings[j].rad * std::cos(th), rings[j].y, rings[j].rad * std::sin(th)});
            }
        }
        for (u32 i = 0; i < segs; ++i) {
            const u32 ni = (i + 1u) % segs;
            mb.addTri(topV, grid[0][ni], grid[0][i], {0.5f, 0.0f}, {1.0f, 0.1f}, {0.0f, 0.1f});
            mb.addTri(botV, grid.back()[i], grid.back()[ni], {0.5f, 1.0f}, {0.0f, 0.9f}, {1.0f, 0.9f});
        }
        for (size_t j = 0; j + 1 < grid.size(); ++j) {
            for (u32 i = 0; i < segs; ++i) {
                const u32 ni = (i + 1u) % segs;
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs);
                mb.addQuad(grid[j][i], grid[j][ni], grid[j + 1][ni], grid[j + 1][i],
                           {u0, rings[j].v}, {u1, rings[j].v}, {u1, rings[j + 1].v}, {u0, rings[j + 1].v},
                           rings[j].seam, false, rings[j + 1].seam, false);
            }
        }
        mb.finalize(outMesh, "Capsule");
        return true;
    }

    case SplineShapeType::Nut: {
        // Exact DIN hex nut grounded at mounting plane Y=0!
        const f64 dMm = parseMetricDiameterMm(desc.hardwareSize, 6.0);
        const auto& dim = findNearestDin(kDinNuts, dMm);
        const f32 sc = static_cast<f32>(desc.unitScale);
        const f32 rIn = static_cast<f32>(dim.d * 0.5) * sc;
        const f32 sFlats = static_cast<f32>(dim.s) * sc;
        const f32 rHexCorner = sFlats / std::sqrt(3.0f);
        f32 h = static_cast<f32>(dim.h) * sc;
        if (desc.hardwareType == "high") h *= 3.0f;
        else if (desc.hardwareType == "self-locking") h *= 1.2f;
        const bool isFlange = (desc.hardwareType == "flange");
        const f32 cFlange = isFlange ? static_cast<f32>(dim.c) * sc : 0.0f;
        const f32 rFlange = isFlange ? static_cast<f32>(dim.flange * 0.5) * sc : rHexCorner;

        const u32 cSegs = 24u;
        if (isFlange) {
            mb.addRevolvedWall(cSegs, rFlange, 0.0f, rFlange, cFlange, false, false);
            mb.addAnnulus(cSegs, rIn, rFlange, 0.0f, false);
            mb.addAnnulus(cSegs, rHexCorner * 0.866f, rFlange, cFlange, true);
        } else {
            mb.addHexToCircleCap(sFlats, rIn, cSegs, 0.0f, false);
        }
        mb.addRevolvedWall(6u, rHexCorner, cFlange, rHexCorner, h, false, true);
        mb.addHexToCircleCap(sFlats, rIn, cSegs, h, true);
        mb.addRevolvedWall(cSegs, rIn, 0.0f, rIn, h, true, false);
        mb.finalize(outMesh, "Nut " + desc.hardwareSize);
        return true;
    }

    case SplineShapeType::Washer: {
        // Exact DIN washer grounded at mounting plane Y=0!
        const f64 dMm = parseMetricDiameterMm(desc.hardwareSize, 6.0);
        const auto& dim = findNearestDin(kDinWashers125, dMm);
        const f32 sc = static_cast<f32>(desc.unitScale);
        f32 rIn  = static_cast<f32>(dim.id * 0.5) * sc;
        f32 rOut = static_cast<f32>(dim.od * 0.5) * sc;
        f32 t    = static_cast<f32>(dim.t) * sc;
        if (desc.hardwareType == "DIN 9021") { rOut *= 1.5f; }
        else if (desc.hardwareType == "DIN 127A") { t *= 1.35f; }
        else if (desc.hardwareType == "DIN 6797J") { t *= 0.65f; }

        mb.addRevolvedWall(segs, rOut, 0.0f, rOut, t, false, false);
        mb.addRevolvedWall(segs, rIn,  0.0f, rIn,  t, true,  false);
        mb.addAnnulus(segs, rIn, rOut, t, true);
        mb.addAnnulus(segs, rIn, rOut, 0.0f, false);
        mb.finalize(outMesh, "Washer " + desc.hardwareSize);
        return true;
    }

    case SplineShapeType::Bolt: {
        // Exact DIN bolt with mounting plane at Y=0: head extends +Y, threaded shank extends -Y (length under head!)
        const f64 dMm = parseMetricDiameterMm(desc.hardwareSize, 6.0);
        const auto& dim = findNearestDin(kDinBolts, dMm);
        const f32 sc = static_cast<f32>(desc.unitScale);
        const f32 rShank = static_cast<f32>(dim.d * 0.5) * sc;
        const f32 len    = static_cast<f32>(std::max(desc.boltLength, dim.d * sc * 0.5));
        const bool isHexHead = (desc.hardwareType.find("933") != std::string::npos ||
                                desc.hardwareType.find("6921") != std::string::npos);
        const bool isCsk     = (desc.hardwareType.find("7991") != std::string::npos ||
                                desc.hardwareType.find("965") != std::string::npos);

        // Shank (-len .. 0) with small end chamfer
        const f32 chamf = std::min(rShank * 0.25f, len * 0.15f);
        mb.addRevolvedWall(segs, rShank * 0.8f, -len, rShank, -len + chamf, false, false);
        mb.addRevolvedWall(segs, rShank, -len + chamf, rShank, 0.0f, false, false);
        mb.addDisk(segs, rShank * 0.8f, -len, false);

        if (isHexHead) {
            const f32 sFlats = static_cast<f32>(dim.headHex) * sc;
            const f32 rHex   = sFlats / std::sqrt(3.0f);
            const f32 hHead  = static_cast<f32>(dim.hHex) * sc;
            mb.addHexToCircleCap(sFlats, rShank, 24u, 0.0f, false);
            mb.addRevolvedWall(6u, rHex, 0.0f, rHex, hHead, false, true);
            mb.addDisk(6u, rHex, hHead, true);
        } else if (isCsk) {
            const f32 rHead = static_cast<f32>(dim.headCyl * 1.18 * 0.5) * sc;
            const f32 hHead = static_cast<f32>(dim.hCyl * 0.55) * sc;
            mb.addRevolvedWall(segs, rShank, -hHead, rHead, 0.0f, false, false);
            mb.addDisk(segs, rHead, 0.0f, true);
        } else {
            // DIN 912 socket head cap screw with recessed hex socket!
            const f32 rHead = static_cast<f32>(dim.headCyl * 0.5) * sc;
            const f32 hHead = static_cast<f32>(dim.hCyl) * sc;
            const f32 sDrive = static_cast<f32>(dim.driveHex) * sc;
            const f32 rDrive = sDrive / std::sqrt(3.0f);
            const f32 sockDepth = hHead * 0.5f;
            mb.addAnnulus(segs, rShank, rHead, 0.0f, false);
            mb.addRevolvedWall(segs, rHead, 0.0f, rHead, hHead, false, false);
            mb.addRevolvedWall(6u, rDrive, hHead - sockDepth, rDrive, hHead, true, true);
            mb.addDisk(6u, rDrive, hHead - sockDepth, true);
            mb.addAnnulus(24u, std::min(rDrive, rHead * 0.95f), rHead, hHead, true);
        }
        mb.finalize(outMesh, "Bolt " + desc.hardwareSize);
        return true;
    }

    default:
        return false;
    }
}

bool generateParamSpline(const ParamSplineDesc& desc, SplineCageData& outCage) {
    outCage = SplineCageData{};
    outCage.version = 4;
    outCage.approxAngle = std::clamp(desc.approxAngleDeg, 2.0, 60.0);

    switch (desc.shape) {
    case SplineShapeType::Square:
        outCage = spline_edit::makeSquareSpline(std::max(desc.side1, 1e-5), std::max(desc.side2, 1e-5), 0.0, 2);
        return true;

    case SplineShapeType::Circle:
        outCage = spline_edit::makeCircleSpline(std::max(desc.diameter * 0.5, 1e-5), 2);
        return true;

    case SplineShapeType::Polyhedron:
        outCage = spline_edit::makeNGonSpline(std::max(desc.diameter * 0.5, 1e-5), std::clamp(desc.faces, 3u, 64u), 2);
        return true;

    case SplineShapeType::Helix: {
        const f64 r0 = std::max(desc.startDiameter * 0.5, 1e-5);
        const f64 r1 = std::max(desc.endDiameter * 0.5, 1e-5);
        const f64 turns = std::clamp(desc.turns, 0.25, 64.0);
        const f64 height = desc.pitch * turns;
        const u32 totalPts = std::clamp<u32>(static_cast<u32>(std::ceil(turns * 12.0)), 8u, 512u);
        SplineSequence seq{};
        seq.id = "q0"; seq.closed = false; seq.first = 0;
        for (u32 i = 0; i <= totalPts; ++i) {
            const f64 u = static_cast<f64>(i) / static_cast<f64>(totalPts);
            const f64 ang = u * turns * 2.0 * kPiD;
            const f64 r = r0 + (r1 - r0) * u;
            outCage.vertices.push_back({"v" + std::to_string(i), {r * std::cos(ang), u * height, r * std::sin(ang)}});
        }
        for (u32 i = 0; i < totalPts; ++i) {
            const Vec3d p0 = outCage.vertices[i].pos;
            const Vec3d p1 = outCage.vertices[i + 1].pos;
            const Vec3d d = (p1 - p0) * (1.0 / 3.0);
            SplineSegment s{};
            s.id = "e" + std::to_string(i);
            s.a = i; s.b = i + 1;
            s.ha = d; s.hb = -d;
            s.sequence = seq.id;
            s.hasSoft = true; s.soft = true;
            seq.segments.push_back(i);
            outCage.segments.push_back(std::move(s));
        }
        outCage.sequences.push_back(std::move(seq));
        outCage.nextId = static_cast<u32>(outCage.vertices.size() + outCage.segments.size() + 1);
        return true;
    }

    case SplineShapeType::Gear: {
        // Involute spur gear 2D closed profile (with optional circular center bore!)
        const u32 z = std::clamp(desc.teeth, 5u, 200u);
        const f64 m = std::max(desc.moduleMm * desc.unitScale, 1e-5);
        const f64 rp = 0.5 * m * static_cast<f64>(z); // pitch radius
        const f64 ra = rp + m;                         // addendum (tip)
        const f64 rf = std::max(rp - 1.25 * m, m * 0.4); // dedendum (root)
        const f64 pitchAng = 2.0 * kPiD / static_cast<f64>(z);

        std::vector<Vec3d> toothPts;
        toothPts.reserve(static_cast<size_t>(z) * 6u);
        for (u32 i = 0; i < z; ++i) {
            const f64 baseA = static_cast<f64>(i) * pitchAng;
            const f64 a0 = baseA - 0.34 * pitchAng;
            const f64 a1 = baseA - 0.25 * pitchAng;
            const f64 a2 = baseA - 0.14 * pitchAng;
            const f64 a3 = baseA + 0.14 * pitchAng;
            const f64 a4 = baseA + 0.25 * pitchAng;
            const f64 a5 = baseA + 0.34 * pitchAng;
            toothPts.push_back({rf * std::cos(a0), rf * std::sin(a0), 0.0});
            toothPts.push_back({rp * std::cos(a1), rp * std::sin(a1), 0.0});
            toothPts.push_back({ra * std::cos(a2), ra * std::sin(a2), 0.0});
            toothPts.push_back({ra * std::cos(a3), ra * std::sin(a3), 0.0});
            toothPts.push_back({rp * std::cos(a4), rp * std::sin(a4), 0.0});
            toothPts.push_back({rf * std::cos(a5), rf * std::sin(a5), 0.0});
        }
        appendClosedLoopToCage(outCage, toothPts);

        const f64 boreR = desc.boreDiameter * 0.5;
        if (boreR > 1e-5 && boreR < rf * 0.85) {
            const u32 bSegs = 24u;
            std::vector<Vec3d> borePts;
            borePts.reserve(bSegs);
            for (u32 i = 0; i < bSegs; ++i) {
                // Opposite winding for hole contour
                const f64 a = -2.0 * kPiD * static_cast<f64>(i) / static_cast<f64>(bSegs);
                borePts.push_back({boreR * std::cos(a), boreR * std::sin(a), 0.0});
            }
            appendClosedLoopToCage(outCage, borePts);
        }
        return true;
    }

    case SplineShapeType::Pulley: {
        // Timing belt pulley (GT2=2mm, GT3=3mm, GT5=5mm, H3M=3mm, H5M=5mm)
        f64 pitchMm = 2.0;
        if (desc.pulleyProfile == "GT3" || desc.pulleyProfile == "H3M") pitchMm = 3.0;
        else if (desc.pulleyProfile == "GT5" || desc.pulleyProfile == "H5M") pitchMm = 5.0;
        const u32 z = std::clamp(desc.teeth, 8u, 200u);
        const f64 pitch = pitchMm * desc.unitScale;
        const f64 rp = (static_cast<f64>(z) * pitch) / (2.0 * kPiD);
        const f64 rOut = rp - 0.12 * pitch;
        const f64 rIn  = std::max(rOut - 0.38 * pitch, pitch * 0.25);
        const f64 pitchAng = 2.0 * kPiD / static_cast<f64>(z);

        std::vector<Vec3d> pts;
        pts.reserve(static_cast<size_t>(z) * 4u);
        for (u32 i = 0; i < z; ++i) {
            const f64 baseA = static_cast<f64>(i) * pitchAng;
            pts.push_back({rOut * std::cos(baseA - 0.26 * pitchAng), rOut * std::sin(baseA - 0.26 * pitchAng), 0.0});
            pts.push_back({rIn  * std::cos(baseA - 0.18 * pitchAng), rIn  * std::sin(baseA - 0.18 * pitchAng), 0.0});
            pts.push_back({rIn  * std::cos(baseA + 0.18 * pitchAng), rIn  * std::sin(baseA + 0.18 * pitchAng), 0.0});
            pts.push_back({rOut * std::cos(baseA + 0.26 * pitchAng), rOut * std::sin(baseA + 0.26 * pitchAng), 0.0});
        }
        appendClosedLoopToCage(outCage, pts);

        const f64 boreR = desc.boreDiameter * 0.5;
        if (boreR > 1e-5 && boreR < rIn * 0.85) {
            const u32 bSegs = 24u;
            std::vector<Vec3d> borePts;
            for (u32 i = 0; i < bSegs; ++i) {
                const f64 a = -2.0 * kPiD * static_cast<f64>(i) / static_cast<f64>(bSegs);
                borePts.push_back({boreR * std::cos(a), boreR * std::sin(a), 0.0});
            }
            appendClosedLoopToCage(outCage, borePts);
        }
        return true;
    }

    case SplineShapeType::Text: {
        // Thickened closed outline strokes at baseline Y=0, left X=0 (exact Frame Text origin!)
        const std::string& txt = desc.text.empty() ? std::string("Text") : desc.text;
        const f64 H = std::max(desc.textHeight, 1e-4);
        const f64 halfW = H * 0.065;
        const f64 advance = H * 0.82;
        f64 cursorX = 0.0;
        f64 cursorY = 0.0;
        std::vector<StrokeSeg> strokes;
        for (char ch : txt) {
            if (ch == '\n') { cursorX = 0.0; cursorY -= H * 1.35; continue; }
            if (ch == ' ')  { cursorX += advance * 0.65; continue; }
            getGlyphStrokes(ch, strokes);
            for (const auto& s : strokes) {
                const Vec2d p0{cursorX + static_cast<f64>(s.x0) * H, cursorY + static_cast<f64>(s.y0) * H};
                const Vec2d p1{cursorX + static_cast<f64>(s.x1) * H, cursorY + static_cast<f64>(s.y1) * H};
                const Vec2d d{p1.x - p0.x, p1.y - p0.y};
                const f64 l = std::hypot(d.x, d.y);
                if (l < 1e-9) continue;
                const Vec2d t{d.x / l, d.y / l};
                const Vec2d n{-t.y * halfW, t.x * halfW};
                const Vec2d e{t.x * (halfW * 0.45), t.y * (halfW * 0.45)};
                std::vector<Vec3d> quad = {
                    {p0.x - e.x - n.x, p0.y - e.y - n.y, 0.0},
                    {p1.x + e.x - n.x, p1.y + e.y - n.y, 0.0},
                    {p1.x + e.x + n.x, p1.y + e.y + n.y, 0.0},
                    {p0.x - e.x + n.x, p0.y - e.y + n.y, 0.0},
                };
                appendClosedLoopToCage(outCage, quad);
            }
            cursorX += advance;
        }
        if (outCage.vertices.empty()) {
            outCage = spline_edit::makeSquareSpline(H * 0.5, H, 0.0, 2);
        }
        return true;
    }

    default:
        return false;
    }
}

ParamSolidDesc paramSolidFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale) {
    ParamSolidDesc d{};
    d.shape     = blob.type;
    d.unitScale = mmToSceneScale;
    d.sizeX         = 100.0 * mmToSceneScale;
    d.sizeY         = 100.0 * mmToSceneScale;
    d.sizeZ         = 100.0 * mmToSceneScale;
    d.diameter      = 100.0 * mmToSceneScale;
    d.outerDiameter = 100.0 * mmToSceneScale;
    d.innerDiameter =  50.0 * mmToSceneScale;
    d.height        = 100.0 * mmToSceneScale;
    d.totalHeight   = 200.0 * mmToSceneScale;
    d.boltLength    =  20.0 * mmToSceneScale;

    if (auto v = blob.findNumberParam("size x"))              d.sizeX = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("size y"))              d.sizeY = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("size z"))              d.sizeZ = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("diameter"))            d.diameter = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("outer diameter"))      d.outerDiameter = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("inner diameter"))      d.innerDiameter = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("height"))              d.height = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("cylinder height"))     d.height = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("total height"))        d.totalHeight = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("length"))              d.boltLength = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("angle approximation")) d.approxAngleDeg = std::clamp(*v, 3.0, 60.0);
    if (auto s = blob.findStringParam("type"))                d.hardwareType = *s;
    if (auto s = blob.findStringParam("size"))                d.hardwareSize = *s;
    return d;
}

ParamSplineDesc paramSplineFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale) {
    ParamSplineDesc d{};
    d.shape          = blob.type;
    d.unitScale      = mmToSceneScale;
    d.side1          = 100.0 * mmToSceneScale;
    d.side2          = 100.0 * mmToSceneScale;
    d.diameter       = 100.0 * mmToSceneScale;
    d.textHeight     =  40.0 * mmToSceneScale;
    d.startDiameter  =  20.0 * mmToSceneScale;
    d.endDiameter    =  20.0 * mmToSceneScale;
    d.pitch          =  10.0 * mmToSceneScale;
    d.boreDiameter   =   5.0 * mmToSceneScale;

    if (auto v = blob.findNumberParam("side 1"))              d.side1 = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("side 2"))              d.side2 = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("diameter"))            d.diameter = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("faces"))               d.faces = static_cast<u32>(std::clamp(std::lround(*v), 3l, 64l));
    if (auto s = blob.findStringParam("text"))                d.text = *s;
    if (auto v = blob.findNumberParam("start diameter"))      d.startDiameter = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("end diameter"))        d.endDiameter = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("pitch"))               d.pitch = (*v) * mmToSceneScale;
    if (auto v = blob.findNumberParam("turns"))               d.turns = *v;
    if (auto v = blob.findNumberParam("teeth"))               d.teeth = static_cast<u32>(std::clamp(std::lround(*v), 5l, 200l));
    if (auto v = blob.findNumberParam("module"))              d.moduleMm = *v;
    if (auto v = blob.findNumberParam("bore diameter"))       d.boreDiameter = (*v) * mmToSceneScale;
    if (auto s = blob.findStringParam("profile"))             d.pulleyProfile = *s;
    if (auto v = blob.findNumberParam("angle approximation")) d.approxAngleDeg = std::clamp(*v, 3.0, 60.0);
    return d;
}

SplineAuthoringBlob paramSolidToSplineBlob(const ParamSolidDesc& desc, f64 sceneToMmScale) {
    SplineAuthoringBlob b{};
    b.type = desc.shape;
    switch (desc.shape) {
    case SplineShapeType::Cube:
        b.params.push_back({"size x", desc.sizeX * sceneToMmScale});
        b.params.push_back({"size y", desc.sizeY * sceneToMmScale});
        b.params.push_back({"size z", desc.sizeZ * sceneToMmScale});
        break;
    case SplineShapeType::Cylinder:
        b.params.push_back({"diameter", desc.diameter * sceneToMmScale});
        b.params.push_back({"height", desc.height * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Tube:
        b.params.push_back({"outer diameter", desc.outerDiameter * sceneToMmScale});
        b.params.push_back({"inner diameter", desc.innerDiameter * sceneToMmScale});
        b.params.push_back({"height", desc.height * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Sphere:
        b.params.push_back({"diameter", desc.diameter * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Capsule:
        b.params.push_back({"diameter", desc.diameter * sceneToMmScale});
        b.params.push_back({"cylinder height", desc.height * sceneToMmScale});
        b.params.push_back({"total height", desc.totalHeight * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Nut:
    case SplineShapeType::Washer:
        b.params.push_back({"type", desc.hardwareType});
        b.params.push_back({"size", desc.hardwareSize});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Bolt:
        b.params.push_back({"type", desc.hardwareType});
        b.params.push_back({"size", desc.hardwareSize});
        b.params.push_back({"length", desc.boltLength * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    default: break;
    }
    return b;
}

SplineAuthoringBlob paramSplineToSplineBlob(const ParamSplineDesc& desc, f64 sceneToMmScale) {
    SplineAuthoringBlob b{};
    b.type = desc.shape;
    switch (desc.shape) {
    case SplineShapeType::Square:
        b.params.push_back({"side 1", desc.side1 * sceneToMmScale});
        b.params.push_back({"side 2", desc.side2 * sceneToMmScale});
        break;
    case SplineShapeType::Circle:
        b.params.push_back({"diameter", desc.diameter * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Polyhedron:
        b.params.push_back({"faces", static_cast<f64>(desc.faces)});
        b.params.push_back({"diameter", desc.diameter * sceneToMmScale});
        break;
    case SplineShapeType::Text:
        b.params.push_back({"text", desc.text});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Helix:
        b.params.push_back({"start diameter", desc.startDiameter * sceneToMmScale});
        b.params.push_back({"end diameter", desc.endDiameter * sceneToMmScale});
        b.params.push_back({"pitch", desc.pitch * sceneToMmScale});
        b.params.push_back({"turns", desc.turns});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Gear:
        b.params.push_back({"teeth", static_cast<f64>(desc.teeth)});
        b.params.push_back({"module", desc.moduleMm});
        b.params.push_back({"bore diameter", desc.boreDiameter * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Pulley:
        b.params.push_back({"profile", desc.pulleyProfile});
        b.params.push_back({"teeth", static_cast<f64>(desc.teeth)});
        b.params.push_back({"bore diameter", desc.boreDiameter * sceneToMmScale});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    default: break;
    }
    return b;
}

} // namespace frame::parametric

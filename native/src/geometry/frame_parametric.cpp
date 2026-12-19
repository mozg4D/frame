#include "geometry/pwa_cage.hpp"
#include "geometry/frame_parametric.hpp"

#include "geometry/cad_generators.hpp"
#include "geometry/frame_font_data.hpp"
#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace frame::parametric {

namespace {

u32 segmentsForApproxAngle(f64 approxAngleDeg, u32 minSegs = 12, u32 maxSegs = 96) {
    const f64 a = std::clamp(approxAngleDeg, 3.0, 60.0);
    return std::clamp<u32>(static_cast<u32>(std::ceil(360.0 / a)), minSegs, maxSegs);
}

// =============================================================================
// Exact DIN / ISO / MISUMI / BRALO Hardware Tables (from tests/hardware-reference.json)
// All dimensions in mm, scaled by desc.unitScale. Mounting plane strictly at Y = 0!
// =============================================================================

struct DinNutRegDim   { f64 d, s, h; };
struct DinNutLockDim  { f64 d, s, h, m; };
struct DinNutFlange   { f64 d, s, h, flange, c; };
struct DinRivetNut    { f64 d, body, L, head, K, hole; };
struct DinTSlotNut    { f64 slot, d, w, l, h, h1, crown, bevel; };

constexpr DinNutRegDim kDinNutRegular[] = {
    { 1.6,  3.2,  1.3}, { 2.0,  4.0,  1.6}, { 2.5,  5.0,  2.0},
    { 3.0,  5.5,  2.4}, { 4.0,  7.0,  3.2}, { 5.0,  8.0,  4.0},
    { 6.0, 10.0,  5.0}, { 8.0, 13.0,  6.5}, {10.0, 17.0,  8.0},
    {12.0, 19.0, 10.0}, {16.0, 24.0, 13.0}, {20.0, 30.0, 16.0},
    {24.0, 36.0, 19.0}, {30.0, 46.0, 24.0},
};

constexpr DinNutLockDim kDinNutSelfLock[] = {
    { 2.5,  5.0,  3.8,  2.0},
    { 3.0,  5.5,  4.0,  2.4}, { 4.0,  7.0,  5.0,  2.9}, { 5.0,  8.0,  5.0,  3.2},
    { 6.0, 10.0,  6.0,  4.0}, { 8.0, 13.0,  8.0,  5.5}, {10.0, 17.0, 10.0,  6.5},
    {12.0, 19.0, 12.0,  8.0}, {16.0, 24.0, 16.0, 10.5}, {20.0, 30.0, 20.0, 14.0},
    {24.0, 36.0, 24.0, 15.0}, {30.0, 46.0, 30.0, 19.0},
};

constexpr DinNutRegDim kDinNutHigh[] = {
    { 4.0,  7.0, 12.0}, { 5.0,  8.0, 15.0},
    { 6.0, 10.0, 18.0}, { 8.0, 13.0, 24.0}, {10.0, 17.0, 30.0},
    {12.0, 19.0, 36.0}, {16.0, 24.0, 48.0}, {20.0, 30.0, 60.0},
    {24.0, 36.0, 72.0}, {30.0, 46.0, 90.0},
};

constexpr DinNutFlange kDinNutFlange[] = {
    { 3.0,  5.5,  4.0,  8.0, 0.8}, { 4.0,  7.0,  4.65, 10.0, 0.9},
    { 5.0,  8.0,  5.0, 11.8, 1.0}, { 6.0, 10.0,  6.0, 14.2, 1.1},
    { 8.0, 13.0,  8.0, 17.9, 1.2}, {10.0, 15.0, 10.0, 21.8, 1.5},
    {12.0, 18.0, 12.0, 26.0, 1.8}, {16.0, 24.0, 16.0, 34.5, 2.4},
    {20.0, 30.0, 20.0, 42.8, 3.0},
};

constexpr DinRivetNut kDinRivetNut[] = {
    { 3.0,  4.90,  9.2,  8.0, 0.8,  5.1}, { 4.0,  5.90,  9.7,  9.0, 0.8,  6.1},
    { 5.0,  6.90, 12.0, 10.0, 1.0,  7.1}, { 6.0,  8.95, 14.5, 13.0, 1.5,  9.1},
    { 8.0, 10.95, 17.0, 16.0, 1.5, 11.1}, {10.0, 12.95, 19.5, 19.0, 2.0, 13.1},
    {12.0, 15.90, 25.0, 23.0, 2.0, 16.1},
};

constexpr DinRivetNut kDinRivetNutCsk[] = {
    { 3.0,  4.90,  9.5,  7.0, 1.1,  5.0},
    { 4.0,  5.95, 11.0,  8.2, 1.4,  6.1}, { 5.0,  6.95, 13.0,  9.6, 1.6,  7.1},
    { 6.0,  8.95, 16.0, 11.7, 1.6,  9.1}, { 8.0, 10.95, 18.5, 13.5, 1.6, 11.1},
    {10.0, 12.95, 22.0, 15.8, 1.6, 13.1}, {12.0, 15.90, 26.5, 19.0, 2.0, 16.0},
};

constexpr DinTSlotNut kDinTSlot[] = {
    { 5.0, 3.0,  9.8, 10.0, 3.8, 0.8, 4.8, 1.2},
    { 5.0, 4.0,  9.8, 10.0, 3.8, 0.8, 4.8, 1.2},
    { 6.0, 3.0, 10.0, 10.0, 4.1, 0.8, 5.8, 1.5},
    { 6.0, 4.0, 10.0, 10.0, 4.1, 0.8, 5.8, 1.5},
    { 6.0, 5.0, 10.0, 10.0, 4.1, 0.8, 5.8, 1.5},
    { 8.0, 3.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    { 8.0, 4.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    { 8.0, 5.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    { 8.0, 6.0, 15.0, 14.0, 6.3, 0.8, 7.8, 2.0},
    {10.0, 4.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
    {10.0, 5.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
    {10.0, 6.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
    {10.0, 8.0, 19.0, 18.0, 8.5, 1.2, 9.8, 2.5},
};

struct DinWasherDim     { f64 d, id, od, t; };
struct DinWasherTooth   { f64 d, id, od, t, e; u32 teeth; };
struct DinWasherSpring  { f64 d, id, od, b, t, h; };

constexpr DinWasherDim kDinWasher125[] = {
    { 1.6,  1.7,  4.0, 0.3}, { 2.0,  2.2,  5.0, 0.3}, { 2.5,  2.7,  6.0, 0.5},
    { 3.0,  3.2,  7.0, 0.5}, { 4.0,  4.3,  9.0, 0.8}, { 5.0,  5.3, 10.0, 1.0},
    { 6.0,  6.4, 12.0, 1.6}, { 8.0,  8.4, 16.0, 1.6}, {10.0, 10.5, 20.0, 2.0},
    {12.0, 13.0, 24.0, 2.5}, {16.0, 17.0, 30.0, 3.0}, {20.0, 21.0, 37.0, 3.0},
    {24.0, 25.0, 44.0, 4.0}, {30.0, 31.0, 56.0, 4.0},
};

constexpr DinWasherDim kDinWasher9021[] = {
    { 2.5,  2.7,  8.0, 0.8},
    { 3.0,  3.2,  9.0, 0.8}, { 4.0,  4.3, 12.0, 1.0}, { 5.0,  5.3, 15.0, 1.2},
    { 6.0,  6.4, 18.0, 1.6}, { 8.0,  8.4, 24.0, 2.0}, {10.0, 10.5, 30.0, 2.5},
    {12.0, 13.0, 37.0, 3.0}, {16.0, 17.0, 50.0, 3.0}, {20.0, 22.0, 60.0, 4.0},
};

constexpr DinWasherTooth kDinWasher6797J[] = {
    { 2.5,  2.7,  5.5, 0.4, 0.8,  6},
    { 3.0,  3.2,  6.0, 0.4, 0.8,  6}, { 4.0,  4.3,  8.0, 0.5, 1.2,  8},
    { 5.0,  5.3, 10.0, 0.6, 1.2,  8}, { 6.0,  6.4, 11.0, 0.7, 1.4,  8},
    { 8.0,  8.4, 15.0, 0.8, 1.6,  8}, {10.0, 10.5, 18.0, 0.9, 1.8,  9},
    {12.0, 13.0, 20.5, 1.0, 2.0, 10}, {16.0, 17.0, 26.0, 1.2, 2.4, 12},
    {20.0, 21.0, 33.0, 1.4, 2.8, 12},
};

constexpr DinWasherSpring kDinWasher127A[] = {
    { 2.0,  2.1,  4.4, 0.9, 0.5, 1.20}, { 2.5,  2.6,  5.1, 1.0, 0.6, 1.45},
    { 3.0,  3.1,  6.2, 1.3, 0.8, 2.00}, { 4.0,  4.1,  7.6, 1.5, 0.9, 2.30},
    { 5.0,  5.1,  9.2, 1.8, 1.2, 2.95}, { 6.0,  6.1, 11.8, 2.5, 1.6, 3.90},
    { 8.0,  8.1, 14.8, 3.0, 2.0, 5.00}, {10.0, 10.2, 18.1, 3.5, 2.2, 5.45},
    {12.0, 12.2, 21.1, 4.0, 2.5, 6.30}, {16.0, 16.2, 27.4, 5.0, 3.5, 8.50},
    {20.0, 20.2, 33.6, 6.0, 4.0, 9.60},
};

struct DinBoltRow { f64 d, head, h, drive, depth, pitch; };

constexpr DinBoltRow kDinBolt912[] = {
    { 1.6,  3.0,  1.6,  1.5, 0.7, 0.35}, { 2.0,  3.8,  2.0,  1.5, 1.0, 0.40},
    { 2.5,  4.5,  2.5,  2.0, 1.1, 0.45}, { 3.0,  5.5,  3.0,  2.5, 1.3, 0.50},
    { 4.0,  7.0,  4.0,  3.0, 2.0, 0.70}, { 5.0,  8.5,  5.0,  4.0, 2.5, 0.80},
    { 6.0, 10.0,  6.0,  5.0, 3.0, 1.00}, { 8.0, 13.0,  8.0,  6.0, 4.0, 1.25},
    {10.0, 16.0, 10.0,  8.0, 5.0, 1.50}, {12.0, 18.0, 12.0, 10.0, 6.0, 1.75},
    {16.0, 24.0, 16.0, 14.0, 8.0, 2.00}, {20.0, 30.0, 20.0, 17.0, 10.0, 2.50},
    {24.0, 36.0, 24.0, 19.0, 12.0, 3.00},{30.0, 45.0, 30.0, 22.0, 15.5, 3.50},
};

constexpr DinBoltRow kDinBolt933[] = {
    { 3.0, 0.0,  2.0,  5.5, 0.0, 0.50}, { 4.0, 0.0,  2.8,  7.0, 0.0, 0.70},
    { 5.0, 0.0,  3.5,  8.0, 0.0, 0.80}, { 6.0, 0.0,  4.0, 10.0, 0.0, 1.00},
    { 8.0, 0.0,  5.3, 13.0, 0.0, 1.25}, {10.0, 0.0,  6.4, 17.0, 0.0, 1.50},
    {12.0, 0.0,  7.5, 19.0, 0.0, 1.75}, {16.0, 0.0, 10.0, 24.0, 0.0, 2.00},
    {20.0, 0.0, 12.5, 30.0, 0.0, 2.50}, {24.0, 0.0, 15.0, 36.0, 0.0, 3.00},
    {30.0, 0.0, 18.7, 46.0, 0.0, 3.50},
};

constexpr DinBoltRow kDinBolt6921[] = {
    { 4.0,  9.4,  4.4,  7.0, 0.8, 0.70},
    { 5.0, 11.8,  5.4,  8.0, 1.0, 0.80}, { 6.0, 14.2,  6.6, 10.0, 1.1, 1.00},
    { 8.0, 18.0,  8.1, 13.0, 1.2, 1.25}, {10.0, 22.3,  9.2, 15.0, 1.5, 1.50},
    {12.0, 26.6, 11.5, 16.0, 1.8, 1.75}, {16.0, 35.0, 14.4, 21.0, 2.4, 2.00},
};

constexpr DinBoltRow kDinBolt7991[] = {
    { 2.5,  5.0, 1.5, 1.5, 1.0, 0.45},
    { 3.0,  6.0, 1.7, 2.0, 1.2, 0.50}, { 4.0,  8.0, 2.3, 2.5, 1.8, 0.70},
    { 5.0, 10.0, 2.8, 3.0, 2.3, 0.80}, { 6.0, 12.0, 3.3, 4.0, 2.5, 1.00},
    { 8.0, 16.0, 4.4, 5.0, 3.5, 1.25}, {10.0, 20.0, 5.5, 6.0, 4.4, 1.50},
    {12.0, 24.0, 6.5, 8.0, 4.6, 1.75}, {16.0, 30.0, 7.5, 10.0, 5.3, 2.00},
};

constexpr DinBoltRow kIsoBolt7380[] = {
    { 2.0,  3.5, 1.30, 1.3, 0.60, 0.40}, { 2.5,  4.5, 1.50, 1.5, 0.80, 0.45},
    { 3.0,  5.7, 1.65, 2.0, 1.04, 0.50}, { 4.0,  7.6, 2.20, 2.5, 1.30, 0.70},
    { 5.0,  9.5, 2.75, 3.0, 1.56, 0.80}, { 6.0, 10.5, 3.30, 4.0, 2.08, 1.00},
    { 8.0, 14.0, 4.40, 5.0, 2.60, 1.25}, {10.0, 17.5, 5.50, 6.0, 3.12, 1.50},
    {12.0, 21.0, 6.60, 8.0, 4.16, 1.75},
};

constexpr DinBoltRow kDinBolt7985[] = {
    { 2.0,  4.0, 1.6,  2.3, 1.20, 0.40}, { 2.5,  5.0, 2.0,  2.7, 1.50, 0.45},
    { 3.0,  6.0, 2.4,  3.1, 1.85, 0.50}, { 4.0,  8.0, 3.1,  4.6, 2.29, 0.70},
    { 5.0, 10.0, 3.8,  5.3, 3.02, 0.80}, { 6.0, 12.0, 4.6,  6.8, 3.28, 1.00},
    { 8.0, 16.0, 6.0,  9.0, 4.43, 1.25}, {10.0, 20.0, 7.5, 10.2, 5.63, 1.50},
};

constexpr DinBoltRow kDinBolt965[] = {
    { 2.0,  3.8, 1.20, 2.2, 1.00, 0.40}, { 2.5,  4.7, 1.50, 2.5, 1.30, 0.45},
    { 3.0,  5.6, 1.65, 2.9, 1.60, 0.50}, { 4.0,  7.5, 2.20, 4.4, 2.15, 0.70},
    { 5.0,  9.2, 2.50, 4.6, 2.35, 0.80}, { 6.0, 11.0, 3.00, 6.6, 3.05, 1.00},
    { 8.0, 14.5, 4.00, 8.7, 4.15, 1.25}, {10.0, 18.0, 5.00, 9.6, 5.05, 1.50},
};

constexpr DinBoltRow kDinBolt7982[] = {
    { 2.2,  4.3, 1.3, 2.4, 1.10, 0.8},
    { 2.9,  5.5, 1.7, 3.0, 1.40, 1.1}, { 3.5,  6.8, 2.1, 4.2, 1.80, 1.3},
    { 4.2,  8.1, 2.5, 4.7, 2.35, 1.4}, { 4.8,  9.5, 3.0, 5.1, 2.60, 1.6},
    { 5.5, 10.8, 3.4, 6.8, 3.24, 1.8}, { 6.3, 12.4, 3.8, 7.1, 3.62, 1.8},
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

    void addRevolvedWall(u32 segs, f32 r0, f32 y0, f32 r1, f32 y1, bool inward = false,
                         bool sharpVertical = false, f32 phaseRad = 0.0f, u32 verticalSeamStride = 0u) {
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
            const bool vI  = sharpVertical || (verticalSeamStride > 0u && (i % verticalSeamStride) == 0u);
            const bool vNi = sharpVertical || (verticalSeamStride > 0u && (ni % verticalSeamStride) == 0u);
            if (!inward) {
                addQuad(bRing[ni], bRing[i], tRing[i], tRing[ni],
                        {u1, 0.0f}, {u0, 0.0f}, {u0, 1.0f}, {u1, 1.0f},
                        true, vI, true, vNi);
            } else {
                addQuad(bRing[i], bRing[ni], tRing[ni], tRing[i],
                        {u0, 0.0f}, {u1, 0.0f}, {u1, 1.0f}, {u0, 1.0f},
                        true, vNi, true, vI);
            }
        }
    }

    void addAnnulus(u32 segs, f32 rInner, f32 rOuter, f32 y, bool top, f32 phaseRad = 0.0f,
                    u32 radialSeamStride = 0u) {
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
            const bool rI  = (radialSeamStride > 0u && (i % radialSeamStride) == 0u);
            const bool rNi = (radialSeamStride > 0u && (ni % radialSeamStride) == 0u);
            if (top) {
                addQuad(outR[ni], outR[i], inR[i], inR[ni],
                        {u1, 1.0f}, {u0, 1.0f}, {u0, 0.0f}, {u1, 0.0f},
                        true, rI, true, rNi);
            } else {
                addQuad(outR[i], outR[ni], inR[ni], inR[i],
                        {u0, 1.0f}, {u1, 1.0f}, {u1, 0.0f}, {u0, 0.0f},
                        true, rNi, true, rI);
            }
        }
    }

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

    static std::vector<Vec2f> makeHexLoop2D(f32 rCorner, u32 segs) {
        const u32 s = std::max<u32>(6u, (segs / 6u) * 6u);
        const u32 perSide = s / 6u;
        std::vector<Vec2f> out(s);
        for (u32 side = 0; side < 6u; ++side) {
            const f32 a0 = static_cast<f32>(side) * (kPiF / 3.0f);
            const f32 a1 = static_cast<f32>(side + 1u) * (kPiF / 3.0f);
            const Vec2f p0{rCorner * std::cos(a0), rCorner * std::sin(a0)};
            const Vec2f p1{rCorner * std::cos(a1), rCorner * std::sin(a1)};
            for (u32 k = 0; k < perSide; ++k) {
                const f32 t = static_cast<f32>(k) / static_cast<f32>(perSide);
                out[side * perSide + k] = {p0.x + (p1.x - p0.x) * t, p0.y + (p1.y - p0.y) * t};
            }
        }
        return out;
    }

    void addSubdividedHexWall(u32 segs, f32 rCorner, f32 y0, f32 y1, bool inward = false) {
        const u32 s = std::max<u32>(6u, (segs / 6u) * 6u);
        const u32 perSide = s / 6u;
        const auto loop = makeHexLoop2D(rCorner, s);
        std::vector<u32> bRing(s), tRing(s);
        for (u32 i = 0; i < s; ++i) {
            bRing[i] = addV({loop[i].x, y0, loop[i].y});
            tRing[i] = addV({loop[i].x, y1, loop[i].y});
        }
        for (u32 i = 0; i < s; ++i) {
            const u32 ni = (i + 1u) % s;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(s);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(s);
            const bool sharpStart = (i % perSide) == 0u;
            const bool sharpEnd   = (ni % perSide) == 0u;
            if (!inward) {
                addQuad(bRing[ni], bRing[i], tRing[i], tRing[ni],
                        {u1, 0.0f}, {u0, 0.0f}, {u0, 1.0f}, {u1, 1.0f},
                        true, sharpStart, true, sharpEnd);
            } else {
                addQuad(bRing[i], bRing[ni], tRing[ni], tRing[i],
                        {u0, 0.0f}, {u1, 0.0f}, {u1, 1.0f}, {u0, 1.0f},
                        true, sharpEnd, true, sharpStart);
            }
        }
    }

    void addHexDisk(u32 segs, f32 rCorner, f32 y, bool top) {
        const u32 s = std::max<u32>(6u, (segs / 6u) * 6u);
        const auto loop = makeHexLoop2D(rCorner, s);
        const u32 center = addV({0.0f, y, 0.0f});
        std::vector<u32> ring(s);
        for (u32 i = 0; i < s; ++i) ring[i] = addV({loop[i].x, y, loop[i].y});
        for (u32 i = 0; i < s; ++i) {
            const u32 ni = (i + 1u) % s;
            const Vec2f uv0{0.5f + 0.5f * (loop[i].x / std::max(rCorner, 1e-9f)),
                            0.5f + 0.5f * (loop[i].y / std::max(rCorner, 1e-9f))};
            const Vec2f uv1{0.5f + 0.5f * (loop[ni].x / std::max(rCorner, 1e-9f)),
                            0.5f + 0.5f * (loop[ni].y / std::max(rCorner, 1e-9f))};
            if (top) addTri(center, ring[ni], ring[i], {0.5f, 0.5f}, uv1, uv0, 1u);
            else     addTri(center, ring[i], ring[ni], {0.5f, 0.5f}, uv0, uv1, 1u);
        }
    }

    void addHexToCircleCap(f32 hexAcrossFlats, f32 innerR, u32 circleSegs, f32 y, bool top) {
        const u32 segs = std::max<u32>(6u, (circleSegs / 6u) * 6u);
        const f32 rCorner = hexAcrossFlats / std::sqrt(3.0f);
        const auto hexLoop = makeHexLoop2D(rCorner, segs);
        std::vector<u32> outR(segs), inR(segs);
        for (u32 i = 0; i < segs; ++i) {
            const f32 ang = (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(segs);
            outR[i] = addV({hexLoop[i].x, y, hexLoop[i].y});
            inR[i]  = addV({innerR * std::cos(ang), y, innerR * std::sin(ang)});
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

    void addCircleToHexCap(f32 outerR, f32 hexAcrossFlats, u32 circleSegs, f32 y, bool top) {
        const u32 segs = std::max<u32>(6u, (circleSegs / 6u) * 6u);
        const f32 rCorner = hexAcrossFlats / std::sqrt(3.0f);
        const auto hexLoop = makeHexLoop2D(rCorner, segs);
        std::vector<u32> outR(segs), inR(segs);
        for (u32 i = 0; i < segs; ++i) {
            const f32 ang = (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(segs);
            outR[i] = addV({outerR * std::cos(ang), y, outerR * std::sin(ang)});
            inR[i]  = addV({hexLoop[i].x, y, hexLoop[i].y});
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

    // Adds an axis-aligned box with sharp edges
    void addBox(f32 x0, f32 y0, f32 z0, f32 x1, f32 y1, f32 z1) {
        const u32 v0 = addV({x0, y0, z0}), v1 = addV({x1, y0, z0});
        const u32 v2 = addV({x1, y1, z0}), v3 = addV({x0, y1, z0});
        const u32 v4 = addV({x0, y0, z1}), v5 = addV({x1, y0, z1});
        const u32 v6 = addV({x1, y1, z1}), v7 = addV({x0, y1, z1});
        addQuad(v4, v5, v6, v7, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
        addQuad(v1, v0, v3, v2, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
        addQuad(v5, v1, v2, v6, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
        addQuad(v0, v4, v7, v3, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
        addQuad(v7, v6, v2, v3, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
        addQuad(v0, v1, v5, v4, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
    }

    // Adds a recessed hex socket (or Phillips cross recess) at top height yTop
    void addHexSocketTop(u32 segs, f32 rOuter, f32 rDrive, f32 yTop, f32 sockDepth) {
        const u32 cSegs = std::max<u32>(6u, (segs / 6u) * 6u);
        const f32 rD = std::min(rDrive, rOuter * 0.90f);
        addSubdividedHexWall(cSegs, rD, yTop - sockDepth, yTop, true);
        addHexDisk(cSegs, rD, yTop - sockDepth, true);
        // Connect outer circle (uniform angles) to inner hex (matching subdivided hex wall)
        const auto hexLoop = makeHexLoop2D(rD, cSegs);
        std::vector<u32> outR(cSegs), inR(cSegs);
        for (u32 i = 0; i < cSegs; ++i) {
            const f32 ang = (2.0f * kPiF * static_cast<f32>(i)) / static_cast<f32>(cSegs);
            inR[i]  = addV({hexLoop[i].x, yTop, hexLoop[i].y});
            outR[i] = addV({rOuter * std::cos(ang), yTop, rOuter * std::sin(ang)});
        }
        for (u32 i = 0; i < cSegs; ++i) {
            const u32 ni = (i + 1u) % cSegs;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(cSegs);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(cSegs);
            addQuad(outR[ni], outR[i], inR[i], inR[ni],
                    {u1, 1.0f}, {u0, 1.0f}, {u0, 0.0f}, {u1, 0.0f},
                    true, false, true, false);
        }
    }

    // Adds a domed cap with recessed hex socket (for ISO 7380-1 button head / DIN 7985 pan head)
    void addDomedHeadWithSocket(u32 segs, f32 rHead, f32 hHead, f32 rDrive, f32 sockDepth, bool phillips) {
        const u32 rings = 4u;
        const f32 rTop = std::min(rDrive * (phillips ? 0.85f : 1.05f), rHead * 0.72f);
        f32 prevR = rHead, prevY = hHead * 0.25f;
        addRevolvedWall(segs, rHead, 0.0f, rHead, prevY, false, false);
        for (u32 k = 1; k <= rings; ++k) {
            const f32 t = static_cast<f32>(k) / static_cast<f32>(rings);
            const f32 ang = t * (0.5f * kPiF);
            const f32 rr = rTop + (rHead - rTop) * std::cos(ang);
            const f32 yy = hHead * 0.25f + (hHead * 0.75f) * std::sin(ang);
            addRevolvedWall(segs, prevR, prevY, rr, yy, false, false);
            prevR = rr;
            prevY = yy;
        }
        if (phillips) {
            // Simple recessed cross-slotted center depression matching `segs` watertightly
            const f32 d = std::min(sockDepth, hHead * 0.7f);
            const f32 rCross = std::min(rDrive * 0.5f, rTop * 0.88f);
            addRevolvedWall(segs, rCross * 0.35f, hHead - d, rCross, hHead, true, false);
            addDisk(segs, rCross * 0.35f, hHead - d, true);
            addAnnulus(segs, rCross, rTop, hHead, true);
        } else {
            addHexSocketTop(segs, rTop, rDrive, hHead, std::min(sockDepth, hHead * 0.75f));
        }
    }

    void finalize(CanonicalMesh& outMesh, const std::string& name, f32 creaseDeg = 44.0f) {
        outMesh = CanonicalMesh{};
        outMesh.name           = name;
        outMesh.positions      = std::move(pos);
        outMesh.indices        = std::move(idx);
        outMesh.creaseAngleDeg = creaseDeg;
        outMesh.triEdgeFlags   = std::move(triEdgeFlags);
        outMesh.computeCreaseNormals(cornerUvs);
        outMesh.hasAuthoredUv  = false;
        outMesh.recomputeBounds();
    }
};

// =============================================================================
// Exact Embedded Droid Sans Cubic Bezier Font Decoder (591 Unicode glyphs!)
// Matches index.html #frame-spline-font byte-for-byte.
// =============================================================================

struct FontContourVertex {
    Vec3d point{};
    Vec3d ha{};
    Vec3d hb{};
    bool  soft = false;
};

struct FontGlyph {
    f64 advance = 0.0;
    std::vector<u32> contourIndices;
};

struct EmbeddedFontCache {
    std::vector<std::vector<FontContourVertex>> contours;
    std::unordered_map<u32, FontGlyph>          glyphs;

    EmbeddedFontCache() {
        auto readUint = [](const u8* bytes, size_t len, size_t& at) -> u32 {
            u32 value = 0;
            u32 shift = 0;
            for (int k = 0; k < 5 && at < len; ++k) {
                const u8 b = bytes[at++];
                value |= static_cast<u32>(b & 0x7Fu) << shift;
                if ((b & 0x80u) == 0u) break;
                shift += 7u;
            }
            return value;
        };
        auto readNum = [&](const u8* bytes, size_t len, size_t& at) -> f64 {
            const u32 idx = readUint(bytes, len, at);
            return idx < embedded_font::kNumberCount ? static_cast<f64>(embedded_font::kNumbers[idx]) : 0.0;
        };

        // 1. Decode all 744 exact cubic Bezier contours
        contours.resize(embedded_font::kContourCount);
        size_t atC = 0;
        const size_t cLen = sizeof(embedded_font::kContours);
        for (u32 i = 0; i < embedded_font::kContourCount && atC < cLen; ++i) {
            const u32 count = readUint(embedded_font::kContours, cLen, atC);
            auto& ctr = contours[i];
            ctr.resize(count);
            for (u32 j = 0; j < count && atC < cLen; ++j) {
                const f64 px = readNum(embedded_font::kContours, cLen, atC);
                const f64 py = readNum(embedded_font::kContours, cLen, atC);
                const u32 fl = readUint(embedded_font::kContours, cLen, atC);
                ctr[j].point = {px, py, 0.0};
                ctr[j].soft  = (fl & 1u) != 0u;
                if (fl & 2u) {
                    const f64 hax = readNum(embedded_font::kContours, cLen, atC);
                    const f64 hay = readNum(embedded_font::kContours, cLen, atC);
                    ctr[j].ha = {hax, hay, 0.0};
                }
                if (fl & 4u) {
                    const f64 hbx = readNum(embedded_font::kContours, cLen, atC);
                    const f64 hby = readNum(embedded_font::kContours, cLen, atC);
                    ctr[j].hb = {hbx, hby, 0.0};
                }
            }
        }

        // 2. Decode all 591 Unicode characters
        glyphs.reserve(embedded_font::kCharacterCount * 2u);
        size_t atCh = 0;
        const size_t chLen = sizeof(embedded_font::kCharacters);
        for (u32 i = 0; i < embedded_font::kCharacterCount && atCh < chLen; ++i) {
            const u32 cp      = readUint(embedded_font::kCharacters, chLen, atCh);
            const f64 advance = readNum(embedded_font::kCharacters, chLen, atCh);
            const u32 pCount  = readUint(embedded_font::kCharacters, chLen, atCh);
            FontGlyph g{};
            g.advance = advance;
            g.contourIndices.reserve(pCount);
            for (u32 k = 0; k < pCount && atCh < chLen; ++k) {
                const u32 ci = readUint(embedded_font::kCharacters, chLen, atCh);
                if (ci < contours.size()) g.contourIndices.push_back(ci);
            }
            glyphs.emplace(cp, std::move(g));
        }
    }
};

const EmbeddedFontCache& embeddedFont() {
    static const EmbeddedFontCache kFont{};
    return kFont;
}

// Decodes UTF-8 string into Unicode codepoints (Latin, Cyrillic, Greek, symbols)
std::vector<u32> decodeUtf8Codepoints(std::string_view s) {
    std::vector<u32> out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        const u8 b0 = static_cast<u8>(s[i]);
        if (b0 < 0x80u) {
            out.push_back(b0);
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            const u32 cp = ((b0 & 0x1Fu) << 6) | (static_cast<u8>(s[i + 1]) & 0x3Fu);
            out.push_back(cp);
            i += 2;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            const u32 cp = ((b0 & 0x0Fu) << 12) |
                           ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 6) |
                           (static_cast<u8>(s[i + 2]) & 0x3Fu);
            out.push_back(cp);
            i += 3;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            const u32 cp = ((b0 & 0x07u) << 18) |
                           ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 12) |
                           ((static_cast<u8>(s[i + 2]) & 0x3Fu) << 6) |
                           (static_cast<u8>(s[i + 3]) & 0x3Fu);
            out.push_back(cp);
            i += 4;
        } else {
            out.push_back(static_cast<u32>('?'));
            ++i;
        }
    }
    return out;
}

// =============================================================================
// Cubic Bezier Loop Builder (used by exact Involute Gear & Timing Pulley)
// =============================================================================

struct CubicSpan {
    Vec3d p0, p1, p2, p3;
    bool  soft = false;
};

CubicSpan makeCircularArcSpan(f64 radius, f64 a0, f64 a1) {
    const f64 da = a1 - a0;
    const f64 k  = (4.0 / 3.0) * std::tan(da * 0.25) * radius;
    const f64 c0 = std::cos(a0), s0 = std::sin(a0);
    const f64 c1 = std::cos(a1), s1 = std::sin(a1);
    const Vec3d p0{radius * c0, radius * s0, 0.0};
    const Vec3d p3{radius * c1, radius * s1, 0.0};
    const Vec3d p1{p0.x - s0 * k, p0.y + c0 * k, 0.0};
    const Vec3d p2{p3.x + s1 * k, p3.y - c1 * k, 0.0};
    return {p0, p1, p2, p3, true};
}

void appendCubicSpansClosedLoop(SplineCageData& cage, const std::vector<CubicSpan>& spans) {
    if (spans.empty()) return;
    const u32 baseV  = static_cast<u32>(cage.vertices.size());
    const u32 baseS  = static_cast<u32>(cage.segments.size());
    const u32 seqIdx = static_cast<u32>(cage.sequences.size());
    SplineSequence seq{};
    seq.id     = "q" + std::to_string(seqIdx);
    seq.closed = true;
    seq.first  = baseV;

    const u32 n = static_cast<u32>(spans.size());
    for (u32 i = 0; i < n; ++i) {
        cage.vertices.push_back({"v" + std::to_string(baseV + i), spans[i].p0});
    }
    for (u32 i = 0; i < n; ++i) {
        const u32 a = baseV + i;
        const u32 b = baseV + ((i + 1u) % n);
        const auto& sp = spans[i];
        SplineSegment s{};
        s.id       = "e" + std::to_string(baseS + i);
        s.a        = a;
        s.b        = b;
        s.ha       = sp.p1 - sp.p0;
        s.hb       = sp.p2 - sp.p3;
        s.sequence = seq.id;
        if (sp.soft) { s.hasSoft = true; s.soft = true; }
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(s));
    }
    cage.sequences.push_back(std::move(seq));
    cage.nextId = static_cast<u32>(cage.vertices.size() + cage.segments.size() + 1);
}

void appendCircularHoleLoop(SplineCageData& cage, f64 boreRadius) {
    if (boreRadius <= 1e-6) return;
    // Exact 4-span clockwise cubic Bezier circle (opposite winding for inner bore hole)
    std::vector<CubicSpan> hole;
    hole.reserve(4);
    for (int i = 0; i < 4; ++i) {
        const f64 a0 = -0.5 * kPiD * static_cast<f64>(i);
        const f64 a1 = -0.5 * kPiD * static_cast<f64>(i + 1);
        hole.push_back(makeCircularArcSpan(boreRadius, a0, a1));
    }
    appendCubicSpansClosedLoop(cage, hole);
}

// =============================================================================
// Exact Timing Pulley Profile Tables (matching index.html Je profiles in mm)
// =============================================================================

struct PulleyProfileDef {
    f64 pitch;
    f64 pld;
    const Vec2d* pts;
    size_t count;
};

constexpr Vec2d kPulleyGT2[] = {
    {-0.747183,0.0},{-0.648009,0.037218},{-0.598311,0.130528},{-0.578605,0.238423},
    {-0.547291,0.343077},{-0.504797,0.443762},{-0.451556,0.53975},{-0.358229,0.636924},
    {-0.2484,0.707276},{-0.127259,0.750044},{0.0,0.76447},{0.127259,0.750044},
    {0.2484,0.707276},{0.358229,0.636924},{0.451556,0.53975},{0.504649,0.443762},
    {0.547158,0.343077},{0.578556,0.238423},{0.598311,0.130528},{0.647876,0.037218},
    {0.747183,0.0}
};
constexpr Vec2d kPulleyGT3[] = {
    {-1.155171,0.0},{-1.065317,0.016448},{-0.989057,0.062001},{-0.93297,0.130969},
    {-0.90364,0.217664},{-0.863705,0.408181},{-0.800056,0.591388},{-0.713587,0.765004},
    {-0.60519,0.926747},{-0.469751,1.032548},{-0.320719,1.108119},{-0.162625,1.153462},
    {0.0,1.168577},{0.162625,1.153462},{0.320719,1.108119},{0.469751,1.032548},
    {0.60519,0.926747},{0.713587,0.765004},{0.800056,0.591388},{0.863705,0.408181},
    {0.90364,0.217664},{0.932921,0.130969},{0.988924,0.062001},{1.065168,0.016448},
    {1.155171,0.0}
};
constexpr Vec2d kPulleyGT5[] = {
    {-1.975908,0.0},{-1.797959,0.03212},{-1.646634,0.121224},{-1.534534,0.256431},
    {-1.474258,0.426861},{-1.411774,0.712722},{-1.318597,0.989189},{-1.195654,1.25375},
    {-1.043869,1.503892},{-0.815,1.72},{-0.555,1.87},{-0.28,1.955},{0.0,1.985},
    {0.28,1.955},{0.555,1.87},{0.815,1.72},{1.043869,1.503892},{1.195654,1.25375},
    {1.318597,0.989189},{1.411774,0.712722},{1.474258,0.426861},{1.534534,0.256431},
    {1.646634,0.121224},{1.797959,0.03212},{1.975908,0.0}
};
constexpr Vec2d kPulleyH3M[] = {
    {-1.135062,0.0},{-1.048362,0.015484},{-0.974328,0.058517},{-0.919014,0.123974},
    {-0.888471,0.206728},{-0.816857,0.579614},{-0.750022,0.792167},{-0.634307,0.975857},
    {-0.477831,1.123623},{-0.289019,1.228257},{-0.148854,1.270793},{0.0,1.28905},
    {0.148515,1.270895},{0.288716,1.228406},{0.477831,1.123623},{0.634307,0.975857},
    {0.750022,0.792167},{0.816857,0.579614},{0.888471,0.206728},{0.919014,0.123974},
    {0.974328,0.058517},{1.048362,0.015484},{1.135062,0.0}
};
constexpr Vec2d kPulleyH5M[] = {
    {-1.89036,0.0},{-1.741168,0.02669},{-1.61387,0.100806},{-1.518984,0.21342},
    {-1.467026,0.3556},{-1.427162,0.960967},{-1.310296,1.332296},{-1.108081,1.653042},
    {-0.834736,1.910872},{-0.504478,2.09345},{-0.259708,2.167271},{0.0,2.198511},
    {0.259588,2.167387},{0.504527,2.093648},{0.834934,1.911132},{1.108311,1.653291},
    {1.310455,1.332457},{1.427162,0.960967},{1.467026,0.3556},{1.518984,0.21342},
    {1.61387,0.100806},{1.741168,0.02669},{1.89036,0.0}
};

PulleyProfileDef getPulleyProfile(std::string_view name) {
    if (name == "GT3") return {3.0, 0.381,  kPulleyGT3, std::size(kPulleyGT3)};
    if (name == "GT5") return {5.0, 0.5715, kPulleyGT5, std::size(kPulleyGT5)};
    if (name == "H3M") return {3.0, 0.381,  kPulleyH3M, std::size(kPulleyH3M)};
    if (name == "H5M") return {5.0, 0.5715, kPulleyH5M, std::size(kPulleyH5M)};
    return {2.0, 0.254, kPulleyGT2, std::size(kPulleyGT2)};
}

} // namespace

f64 parseMetricDiameterMm(std::string_view sizeStr, f64 fallbackMm) {
    if (sizeStr.empty()) return fallbackMm;
    size_t start = 0;
    if (const size_t slash = sizeStr.find('/'); slash != std::string_view::npos) {
        start = slash + 1u;
    }
    for (size_t k = start; k < sizeStr.size(); ++k) {
        if (sizeStr[k] == 'M' || sizeStr[k] == 'm') { start = k + 1u; break; }
    }
    size_t i = start;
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
        const f32 sx = static_cast<f32>(std::max(desc.sizeX, 1e-9));
        const f32 sy = static_cast<f32>(std::max(desc.sizeY, 1e-9));
        const f32 sz = static_cast<f32>(std::max(desc.sizeZ, 1e-9));
        mb.addBox(0.0f, 0.0f, 0.0f, sx, sy, sz);
        mb.finalize(outMesh, "Cube");
        return true;
    }

    case SplineShapeType::Cylinder: {
        // Frame authored origin: Cylinder bottom centre at (0, 0, 0) -> Y in [0..h]!
        const u32 segs4 = std::max<u32>(16u, ((segs + 3u) / 4u) * 4u);
        const u32 qStride = segs4 / 4u;
        const f32 r = static_cast<f32>(std::max(desc.diameter * 0.5, 1e-9));
        const f32 h = static_cast<f32>(std::max(desc.height, 1e-9));
        mb.addRevolvedWall(segs4, r, 0.0f, r, h, false, false, 0.0f, qStride);
        mb.addDisk(segs4, r, h, true);
        mb.addDisk(segs4, r, 0.0f, false);
        mb.finalize(outMesh, "Cylinder");
        return true;
    }

    case SplineShapeType::Tube: {
        // Frame authored origin: Tube bottom centre at (0, 0, 0) -> Y in [0..h]!
        const u32 segs4 = std::max<u32>(16u, ((segs + 3u) / 4u) * 4u);
        const u32 qStride = segs4 / 4u;
        const f64 rOutD = std::max(desc.outerDiameter * 0.5, 2e-9);
        const f64 rInD  = std::clamp(desc.innerDiameter * 0.5, 1e-9, rOutD * 0.99);
        const f32 rOut  = static_cast<f32>(rOutD);
        const f32 rIn   = static_cast<f32>(rInD);
        const f32 h     = static_cast<f32>(std::max(desc.height, 1e-9));
        mb.addRevolvedWall(segs4, rOut, 0.0f, rOut, h, false, false, 0.0f, qStride);
        mb.addRevolvedWall(segs4, rIn,  0.0f, rIn,  h, true,  false, 0.0f, qStride);
        mb.addAnnulus(segs4, rIn, rOut, h,    true,  0.0f, qStride);
        mb.addAnnulus(segs4, rIn, rOut, 0.0f, false, 0.0f, qStride);
        mb.finalize(outMesh, "Tube");
        return true;
    }

    case SplineShapeType::Sphere: {
        const u32 segs4   = std::max<u32>(16u, ((segs + 3u) / 4u) * 4u);
        const u32 qStride = segs4 / 4u;
        const f32 r       = static_cast<f32>(std::max(desc.diameter * 0.5, 1e-9));
        u32 rings         = std::max<u32>(8u, segs4 / 2u);
        if ((rings & 1u) != 0u) ++rings;
        const u32 eqIdx   = rings / 2u - 1u;
        const u32 topV    = mb.addV({0.0f, +r, 0.0f});
        const u32 botV    = mb.addV({0.0f, -r, 0.0f});
        std::vector<std::vector<u32>> grid(rings - 1u);
        for (u32 j = 1; j < rings; ++j) {
            const f32 phi = kPiF * static_cast<f32>(j) / static_cast<f32>(rings);
            const f32 y   = r * std::cos(phi);
            const f32 rr  = r * std::sin(phi);
            grid[j - 1].resize(segs4);
            for (u32 i = 0; i < segs4; ++i) {
                const f32 th = 2.0f * kPiF * static_cast<f32>(i) / static_cast<f32>(segs4);
                grid[j - 1][i] = mb.addV({rr * std::cos(th), y, rr * std::sin(th)});
            }
        }
        for (u32 i = 0; i < segs4; ++i) {
            const u32 ni = (i + 1u) % segs4;
            const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs4);
            const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs4);
            const u8 topFlags = static_cast<u8>(((ni % qStride) == 0u ? 4u : 0u) | ((i % qStride) == 0u ? 2u : 0u));
            mb.addTri(topV, grid[0][ni], grid[0][i], {0.5f * (u0 + u1), 0.0f}, {u1, 1.0f / rings}, {u0, 1.0f / rings}, topFlags);
            const auto& last = grid.back();
            const u8 botFlags = static_cast<u8>(((i % qStride) == 0u ? 4u : 0u) | ((ni % qStride) == 0u ? 2u : 0u));
            mb.addTri(botV, last[i], last[ni], {0.5f * (u0 + u1), 1.0f}, {u0, 1.0f - 1.0f / rings}, {u1, 1.0f - 1.0f / rings}, botFlags);
        }
        for (u32 j = 0; j + 1 < grid.size(); ++j) {
            const f32 v0 = static_cast<f32>(j + 1) / static_cast<f32>(rings);
            const f32 v1 = static_cast<f32>(j + 2) / static_cast<f32>(rings);
            for (u32 i = 0; i < segs4; ++i) {
                const u32 ni = (i + 1u) % segs4;
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs4);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs4);
                mb.addQuad(grid[j][i], grid[j][ni], grid[j + 1][ni], grid[j + 1][i],
                           {u0, v0}, {u1, v0}, {u1, v1}, {u0, v1},
                           (j == eqIdx), ((ni % qStride) == 0u), (j + 1u == eqIdx), ((i % qStride) == 0u));
            }
        }
        mb.finalize(outMesh, "Sphere");
        return true;
    }

    case SplineShapeType::Capsule: {
        const u32 segs4   = std::max<u32>(16u, ((segs + 3u) / 4u) * 4u);
        const u32 qStride = segs4 / 4u;
        const f32 r       = static_cast<f32>(std::max(desc.diameter * 0.5, 1e-9));
        const f32 cylH    = static_cast<f32>(std::max(desc.height, 0.0));
        const f32 totalH  = static_cast<f32>(std::max(static_cast<f64>(cylH), desc.totalHeight));
        const f32 capH    = std::max(0.0f, 0.5f * (totalH - cylH));
        const f32 halfC   = 0.5f * cylH;
        const u32 hemi    = std::max<u32>(5u, segs4 / 4u);
        const bool hasCyl = (cylH > 1e-6f * std::max(1.0f, r));

        if (capH <= 1e-6f * std::max(1.0f, r)) {
            mb.addRevolvedWall(segs4, r, -halfC, r, +halfC, false, false, 0.0f, qStride);
            mb.addDisk(segs4, r, +halfC, true);
            mb.addDisk(segs4, r, -halfC, false);
            mb.finalize(outMesh, "Capsule");
            return true;
        }

        struct RingSpec { f32 y; f32 rad; f32 v; bool seam; };
        std::vector<RingSpec> rings;
        for (u32 j = 1; j <= hemi; ++j) {
            const f32 phi = (0.5f * kPiF) * static_cast<f32>(j) / static_cast<f32>(hemi);
            rings.push_back({halfC + capH * std::cos(phi), r * std::sin(phi), 0.25f * static_cast<f32>(j) / hemi, hasCyl && j == hemi});
        }
        // When cylinder height == 0, omit the duplicate equator ring (j=0) so the two hemispheres merge smoothly with zero crease!
        for (u32 j = hasCyl ? 0u : 1u; j < hemi; ++j) {
            const f32 phi = (0.5f * kPiF) * static_cast<f32>(j) / static_cast<f32>(hemi);
            rings.push_back({-halfC - capH * std::sin(phi), r * std::cos(phi), 0.75f + 0.25f * static_cast<f32>(j) / hemi, hasCyl && j == 0});
        }

        const u32 topV = mb.addV({0.0f, +halfC + capH, 0.0f});
        const u32 botV = mb.addV({0.0f, -halfC - capH, 0.0f});
        std::vector<std::vector<u32>> grid(rings.size());
        for (size_t j = 0; j < rings.size(); ++j) {
            grid[j].resize(segs4);
            for (u32 i = 0; i < segs4; ++i) {
                const f32 th = 2.0f * kPiF * static_cast<f32>(i) / static_cast<f32>(segs4);
                grid[j][i] = mb.addV({rings[j].rad * std::cos(th), rings[j].y, rings[j].rad * std::sin(th)});
            }
        }
        for (u32 i = 0; i < segs4; ++i) {
            const u32 ni = (i + 1u) % segs4;
            const u8 topFlags = static_cast<u8>(((ni % qStride) == 0u ? 4u : 0u) | ((i % qStride) == 0u ? 2u : 0u));
            mb.addTri(topV, grid[0][ni], grid[0][i], {0.5f, 0.0f}, {1.0f, 0.1f}, {0.0f, 0.1f}, topFlags);
            const u8 botFlags = static_cast<u8>(((i % qStride) == 0u ? 4u : 0u) | ((ni % qStride) == 0u ? 2u : 0u));
            mb.addTri(botV, grid.back()[i], grid.back()[ni], {0.5f, 1.0f}, {0.0f, 0.9f}, {1.0f, 0.9f}, botFlags);
        }
        for (size_t j = 0; j + 1 < grid.size(); ++j) {
            for (u32 i = 0; i < segs4; ++i) {
                const u32 ni = (i + 1u) % segs4;
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(segs4);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(segs4);
                mb.addQuad(grid[j][i], grid[j][ni], grid[j + 1][ni], grid[j + 1][i],
                           {u0, rings[j].v}, {u1, rings[j].v}, {u1, rings[j + 1].v}, {u0, rings[j + 1].v},
                           rings[j].seam, ((ni % qStride) == 0u), rings[j + 1].seam, ((i % qStride) == 0u));
            }
        }
        mb.finalize(outMesh, "Capsule");
        return true;
    }

    case SplineShapeType::Nut: {
        // Exact DIN / BRALO / MISUMI Nut grounded at mounting plane Y=0!
        const f64 dMm = parseMetricDiameterMm(desc.hardwareSize, 6.0);
        const f32 sc = static_cast<f32>(desc.unitScale);
        const u32 cSegs = std::max<u32>(24u, (segs / 6u) * 6u);

        if (desc.hardwareType == "rivet nut" || desc.hardwareType == "rivet") {
            const auto& dim = findNearestDin(kDinRivetNut, dMm);
            const f32 rIn   = static_cast<f32>(dim.d * 0.5) * sc;
            const f32 rBody = static_cast<f32>(dim.body * 0.5) * sc;
            const f32 rHead = static_cast<f32>(dim.head * 0.5) * sc;
            const f32 K     = static_cast<f32>(dim.K) * sc;
            const f32 L     = static_cast<f32>(dim.L) * sc;
            // Mounting plane at Y=0: flange head in [0..K], knurled cylindrical body in [-L..0]
            mb.addRevolvedWall(cSegs, rHead, 0.0f, rHead, K, false, false);
            mb.addAnnulus(cSegs, rIn, rHead, K, true);
            mb.addAnnulus(cSegs, rBody, rHead, 0.0f, false);
            mb.addRevolvedWall(cSegs, rBody, -L, rBody, 0.0f, false, false);
            mb.addAnnulus(cSegs, rIn, rBody, -L, false);
            mb.addRevolvedWall(cSegs, rIn, -L, rIn, K, true, false);
        } else if (desc.hardwareType == "rivet nut CSK" || desc.hardwareType == "rivet_csk") {
            const auto& dim = findNearestDin(kDinRivetNutCsk, dMm);
            const f32 rIn   = static_cast<f32>(dim.d * 0.5) * sc;
            const f32 rBody = static_cast<f32>(dim.body * 0.5) * sc;
            const f32 rHead = static_cast<f32>(dim.head * 0.5) * sc;
            const f32 K     = static_cast<f32>(dim.K) * sc;
            const f32 L     = static_cast<f32>(dim.L) * sc;
            // Flush countersunk head top at Y=0, cone down to -K, body down to -L
            mb.addAnnulus(cSegs, rIn, rHead, 0.0f, true);
            mb.addRevolvedWall(cSegs, rBody, -K, rHead, 0.0f, false, false);
            mb.addRevolvedWall(cSegs, rBody, -L, rBody, -K, false, false);
            mb.addAnnulus(cSegs, rIn, rBody, -L, false);
            mb.addRevolvedWall(cSegs, rIn, -L, rIn, 0.0f, true, false);
        } else if (desc.hardwareType == "T-slot slide" || desc.hardwareType == "tslide") {
            // Match exact "<slot>/M<d>" entry in kDinTSlot (e.g. "6/M3" -> slot=6, d=3, h=4.1 mm; BUG-C021)
            f64 reqSlot = -1.0;
            if (const size_t slash = desc.hardwareSize.find('/'); slash != std::string::npos) {
                reqSlot = std::strtod(desc.hardwareSize.substr(0, slash).c_str(), nullptr);
                if (!std::isfinite(reqSlot) || reqSlot <= 0.0) reqSlot = -1.0;
            }
            size_t bestIdx = 0;
            f64 bestScore = 1e30;
            for (size_t i = 0; i < std::size(kDinTSlot); ++i) {
                const f64 slotPen = (reqSlot > 0.0) ? std::abs(kDinTSlot[i].slot - reqSlot) * 100.0 : 0.0;
                const f64 score   = slotPen + std::abs(kDinTSlot[i].d - dMm);
                if (score < bestScore) { bestScore = score; bestIdx = i; }
            }
            const auto& dim = kDinTSlot[bestIdx];
            const f32 hw    = static_cast<f32>(dim.w * 0.5) * sc;
            const f32 hl    = static_cast<f32>(dim.l * 0.5) * sc;
            const f32 h     = static_cast<f32>(dim.h) * sc;
            const f32 h1    = static_cast<f32>(dim.h1) * sc;
            const f32 hc    = static_cast<f32>(dim.crown * 0.5) * sc;
            const f32 yStep = std::max(h - h1, h * 0.25f);
            const f32 rIn   = std::min(static_cast<f32>(dim.d * 0.5) * sc, std::min(hc, hl) * 0.92f);

            // Build a single closed, watertight, stepped T-slot slide solid with vertical through-bore (Y = 0..h)
            // Perimeter points ordered by increasing atan2(z, x): +X side -> +Z side -> -X side -> -Z side
            const u32 segSide = std::max<u32>(4u, (std::max<u32>(16u, segs) / 4u));
            const u32 nMid    = segSide - 2u; // interior subdivisions across [-hc, +hc]
            auto makeRectLoop = [&](f32 rx, f32 rz, f32 splitX) {
                std::vector<Vec2f> pts;
                pts.reserve(segSide * 4u);
                // Side 0 (+X): z from -rz to +rz
                for (u32 k = 0; k < segSide; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(segSide);
                    pts.push_back({+rx, -rz + 2.0f * rz * t});
                }
                // Side 1 (+Z): x from +rx down to -rx (hitting +splitX and -splitX exactly)
                pts.push_back({+rx, +rz});
                for (u32 k = 0; k < nMid; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(nMid);
                    pts.push_back({+splitX - 2.0f * splitX * t, +rz});
                }
                pts.push_back({-splitX, +rz});
                // Side 2 (-X): z from +rz down to -rz
                for (u32 k = 0; k < segSide; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(segSide);
                    pts.push_back({-rx, +rz - 2.0f * rz * t});
                }
                // Side 3 (-Z): x from -rx up to +rx (hitting -splitX and +splitX exactly)
                pts.push_back({-rx, -rz});
                for (u32 k = 0; k < nMid; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(nMid);
                    pts.push_back({-splitX + 2.0f * splitX * t, -rz});
                }
                pts.push_back({+splitX, -rz});
                return pts;
            };
            const auto botLoop2D = makeRectLoop(hw, hl, hc);
            const auto topLoop2D = makeRectLoop(hc, hl, hc * 0.85f);
            // Actually use exact same x-coordinates along z = ±hl for top crown (only clamping |x| <= hc)
            std::vector<Vec2f> crownLoop2D = botLoop2D;
            for (auto& p : crownLoop2D) p.x = std::clamp(p.x, -hc, hc);
            // Notice: when clamping botLoop2D to [-hc, hc], the 4 corner steps (±hw -> ±hc) project vertically onto ±hc!
            // Build explicit watertight rings:
            // Ring A (y=0, full base hw x hl) -> Ring B (y=yStep, full base hw x hl) ->
            // Ring C (y=yStep, crown hc x hl) -> Ring D (y=h, crown hc x hl)
            const size_t nLoop = botLoop2D.size();
            std::vector<u32> botOut(nLoop), stepOut(nLoop), stepCrown(nLoop), topOut(nLoop);
            std::vector<u32> botIn(nLoop), topIn(nLoop);
            for (size_t i = 0; i < nLoop; ++i) {
                const Vec2f& bp = botLoop2D[i];
                const Vec2f& cp = crownLoop2D[i];
                botOut[i]    = mb.addV({bp.x, 0.0f,  bp.y});
                stepOut[i]   = mb.addV({bp.x, yStep, bp.y});
                stepCrown[i] = mb.addV({cp.x, yStep, cp.y});
                topOut[i]    = mb.addV({cp.x, h,     cp.y});
                const f32 ang = std::atan2(bp.y, bp.x);
                botIn[i]     = mb.addV({rIn * std::cos(ang), 0.0f, rIn * std::sin(ang)});
                topIn[i]     = mb.addV({rIn * std::cos(ang), h,    rIn * std::sin(ang)});
            }
            for (size_t i = 0; i < nLoop; ++i) {
                const size_t ni = (i + 1u) % nLoop;
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(nLoop);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(nLoop);
                // 1. Bottom annular cap (normal -Y)
                mb.addQuad(botOut[i], botOut[ni], botIn[ni], botIn[i], {u0, 1}, {u1, 1}, {u1, 0}, {u0, 0}, true, false, true, false);
                // 2. Base outer vertical wall (y = 0..yStep, outward normal)
                mb.addQuad(botOut[ni], botOut[i], stepOut[i], stepOut[ni], {u1, 0}, {u0, 0}, {u0, 1}, {u1, 1}, true, false, true, false);
                // 3. Horizontal shoulder step (y = yStep, normal +Y; skip zero-width degenerate segments on z = ±hl middle)
                const Vec2f d0 = botLoop2D[i]  - crownLoop2D[i];
                const Vec2f d1 = botLoop2D[ni] - crownLoop2D[ni];
                const bool hasShoulder = (d0.x * d0.x + d0.y * d0.y > 1e-12f) || (d1.x * d1.x + d1.y * d1.y > 1e-12f);
                if (hasShoulder) {
                    const Vec2f segOut = botLoop2D[ni] - botLoop2D[i];
                    const Vec2f segIn  = crownLoop2D[ni] - crownLoop2D[i];
                    const f32 area1 = std::abs(segOut.x * d0.y - segOut.y * d0.x);
                    const f32 area2 = std::abs(segIn.x * d1.y - segIn.y * d1.x);
                    if (area1 > 1e-12f || area2 > 1e-12f) {
                        mb.addQuad(stepOut[ni], stepOut[i], stepCrown[i], stepCrown[ni], {u1, 1}, {u0, 1}, {u0, 0}, {u1, 0}, true, false, true, false);
                    } else if (std::abs(botLoop2D[i].y - crownLoop2D[i].y) < 1e-9f && std::abs(botLoop2D[ni].y - crownLoop2D[ni].y) < 1e-9f) {
                        // On z = ±hl step segment (both points move inward along x, zero area in XZ), skip horizontal quad!
                    }
                }
                // 4. Crown vertical wall (y = yStep..h, skip zero-length collapsed segments at x = ±hc corners)
                const Vec2f cEdge = crownLoop2D[ni] - crownLoop2D[i];
                if (cEdge.x * cEdge.x + cEdge.y * cEdge.y > 1e-12f) {
                    mb.addQuad(stepCrown[ni], stepCrown[i], topOut[i], topOut[ni], {u1, 0}, {u0, 0}, {u0, 1}, {u1, 1}, true, false, true, false);
                }
                // 5. Top crown annular cap (normal +Y)
                if (cEdge.x * cEdge.x + cEdge.y * cEdge.y > 1e-12f) {
                    mb.addQuad(topOut[ni], topOut[i], topIn[i], topIn[ni], {u1, 1}, {u0, 1}, {u0, 0}, {u1, 0}, true, false, true, false);
                } else {
                    // Collapsed crown edge (at x = ±hc corner): emit single fan triangle connecting topOut[i] to bore arc!
                    mb.addTri(topOut[i], topIn[i], topIn[ni], {u0, 1}, {u0, 0}, {u1, 0}, 2u);
                }
                // 6. Inner bore wall (y = 0..h, normal pointing INTO the bore)
                mb.addQuad(botIn[i], botIn[ni], topIn[ni], topIn[i], {u0, 0}, {u1, 0}, {u1, 1}, {u0, 1}, true, false, true, false);
            }
            (void)topLoop2D;
        } else if (desc.hardwareType == "flange") {
            const auto& dim = findNearestDin(kDinNutFlange, dMm);
            const f32 rIn      = static_cast<f32>(dim.d * 0.5) * sc;
            const f32 sFlats   = static_cast<f32>(dim.s) * sc;
            const f32 rHex     = sFlats / std::sqrt(3.0f);
            const f32 h        = static_cast<f32>(dim.h) * sc;
            const f32 cFlange  = static_cast<f32>(dim.c) * sc;
            const f32 rFlange  = static_cast<f32>(dim.flange * 0.5) * sc;
            mb.addRevolvedWall(cSegs, rFlange, 0.0f, rFlange, cFlange, false, false);
            mb.addAnnulus(cSegs, rIn, rFlange, 0.0f, false);
            mb.addCircleToHexCap(rFlange, sFlats, cSegs, cFlange, true);
            mb.addSubdividedHexWall(cSegs, rHex, cFlange, h, false);
            mb.addHexToCircleCap(sFlats, rIn, cSegs, h, true);
            mb.addRevolvedWall(cSegs, rIn, 0.0f, rIn, h, true, false);
        } else if (desc.hardwareType == "self-locking" || desc.hardwareType == "nyloc") {
            const auto& dim = findNearestDin(kDinNutSelfLock, dMm);
            const f32 rIn    = static_cast<f32>(dim.d * 0.5) * sc;
            const f32 sFlats = static_cast<f32>(dim.s) * sc;
            const f32 rHex   = sFlats / std::sqrt(3.0f);
            const f32 h      = static_cast<f32>(dim.h) * sc;
            const f32 m      = static_cast<f32>(dim.m) * sc;
            const f32 rCollar = sFlats * 0.48f;
            const f32 rDome   = sFlats * 0.41f;
            mb.addHexToCircleCap(sFlats, rIn, cSegs, 0.0f, false);
            mb.addSubdividedHexWall(cSegs, rHex, 0.0f, m, false);
            mb.addHexToCircleCap(sFlats, rCollar, cSegs, m, true);
            mb.addRevolvedWall(cSegs, rCollar, m, rDome, h, false, false);
            mb.addAnnulus(cSegs, rIn, rDome, h, true);
            mb.addRevolvedWall(cSegs, rIn, 0.0f, rIn, h, true, false);
        } else if (desc.hardwareType == "high") {
            const auto& dim = findNearestDin(kDinNutHigh, dMm);
            const f32 rIn    = static_cast<f32>(dim.d * 0.5) * sc;
            const f32 sFlats = static_cast<f32>(dim.s) * sc;
            const f32 rHex   = sFlats / std::sqrt(3.0f);
            const f32 h      = static_cast<f32>(dim.h) * sc;
            mb.addHexToCircleCap(sFlats, rIn, cSegs, 0.0f, false);
            mb.addSubdividedHexWall(cSegs, rHex, 0.0f, h, false);
            mb.addHexToCircleCap(sFlats, rIn, cSegs, h, true);
            mb.addRevolvedWall(cSegs, rIn, 0.0f, rIn, h, true, false);
        } else {
            // Regular DIN 934 hex nut with top/bottom crown bevels
            const auto& dim = findNearestDin(kDinNutRegular, dMm);
            const f32 rIn    = static_cast<f32>(dim.d * 0.5) * sc;
            const f32 sFlats = static_cast<f32>(dim.s) * sc;
            const f32 rHex   = sFlats / std::sqrt(3.0f);
            const f32 h      = static_cast<f32>(dim.h) * sc;
            mb.addHexToCircleCap(sFlats, rIn, cSegs, 0.0f, false);
            mb.addSubdividedHexWall(cSegs, rHex, 0.0f, h, false);
            mb.addHexToCircleCap(sFlats, rIn, cSegs, h, true);
            mb.addRevolvedWall(cSegs, rIn, 0.0f, rIn, h, true, false);
        }
        mb.finalize(outMesh, "Nut " + desc.hardwareSize);
        return true;
    }

    case SplineShapeType::Washer: {
        // Exact DIN 125 / DIN 9021 / DIN 6797J / DIN 127A washer grounded at mounting plane Y=0!
        const f64 dMm = parseMetricDiameterMm(desc.hardwareSize, 6.0);
        const f32 sc  = static_cast<f32>(desc.unitScale);

        if (desc.hardwareType == "DIN 9021" || desc.hardwareType == "DIN9021") {
            const auto& dim = findNearestDin(kDinWasher9021, dMm);
            const f32 rIn = static_cast<f32>(dim.id * 0.5) * sc;
            const f32 rOut = static_cast<f32>(dim.od * 0.5) * sc;
            const f32 t = static_cast<f32>(dim.t) * sc;
            mb.addRevolvedWall(segs, rOut, 0.0f, rOut, t, false, false);
            mb.addRevolvedWall(segs, rIn,  0.0f, rIn,  t, true,  false);
            mb.addAnnulus(segs, rIn, rOut, t, true);
            mb.addAnnulus(segs, rIn, rOut, 0.0f, false);
        } else if (desc.hardwareType == "DIN 127A" || desc.hardwareType == "DIN127A") {
            // Split helical spring lock washer with open gap and free height h!
            const auto& dim = findNearestDin(kDinWasher127A, dMm);
            const f32 rIn  = static_cast<f32>(dim.id * 0.5) * sc;
            const f32 rOut = static_cast<f32>(dim.od * 0.5) * sc;
            const f32 t    = static_cast<f32>(dim.t) * sc;
            const f32 rise = static_cast<f32>(std::max(dim.h - dim.t, dim.t * 0.5)) * sc;
            const u32 nSeg = std::max<u32>(24u, segs);
            const f32 gapRad = 0.22f;
            const f32 sweepRad = 2.0f * kPiF - gapRad;
            std::vector<std::array<u32, 4>> rings(nSeg + 1);
            for (u32 i = 0; i <= nSeg; ++i) {
                const f32 u = static_cast<f32>(i) / static_cast<f32>(nSeg);
                const f32 ang = gapRad * 0.5f + sweepRad * u;
                const f32 ca = std::cos(ang), sa = std::sin(ang);
                const f32 y0 = rise * u;
                const f32 y1 = y0 + t;
                rings[i][0] = mb.addV({rIn  * ca, y0, rIn  * sa});
                rings[i][1] = mb.addV({rOut * ca, y0, rOut * sa});
                rings[i][2] = mb.addV({rOut * ca, y1, rOut * sa});
                rings[i][3] = mb.addV({rIn  * ca, y1, rIn  * sa});
            }
            for (u32 i = 0; i < nSeg; ++i) {
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(nSeg);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(nSeg);
                mb.addQuad(rings[i + 1][1], rings[i][1], rings[i][2], rings[i + 1][2], {u1,0},{u0,0},{u0,1},{u1,1}, true, false, true, false);
                mb.addQuad(rings[i][0], rings[i + 1][0], rings[i + 1][3], rings[i][3], {u0,0},{u1,0},{u1,1},{u0,1}, true, false, true, false);
                mb.addQuad(rings[i + 1][2], rings[i][2], rings[i][3], rings[i + 1][3], {u1,0},{u0,0},{u0,1},{u1,1}, true, false, true, false);
                mb.addQuad(rings[i][1], rings[i + 1][1], rings[i + 1][0], rings[i][0], {u0,0},{u1,0},{u1,1},{u0,1}, true, false, true, false);
            }
            // Start & end cut faces (outward normals)
            mb.addQuad(rings[0][1], rings[0][0], rings[0][3], rings[0][2], {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
            mb.addQuad(rings[nSeg][0], rings[nSeg][1], rings[nSeg][2], rings[nSeg][3], {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
        } else if (desc.hardwareType == "DIN 6797J" || desc.hardwareType == "DIN6797J") {
            // Internal-tooth serrated lock washer: single watertight 2-manifold solid
            const auto& dim = findNearestDin(kDinWasher6797J, dMm);
            const f32 rIn  = static_cast<f32>(dim.id * 0.5) * sc;
            const f32 rOut = static_cast<f32>(dim.od * 0.5) * sc;
            const f32 rMid = rIn + (rOut - rIn) * 0.45f;
            const f32 t    = static_cast<f32>(dim.t) * sc;
            const f32 eH   = static_cast<f32>(dim.e) * sc;
            const u32 nT   = dim.teeth;
            const u32 nStations = nT * 2u;
            std::vector<f32> angs(nStations);
            std::vector<u32> outBot(nStations), outTop(nStations), midBot(nStations), midTop(nStations);
            for (u32 k = 0; k < nT; ++k) {
                const f32 step = (2.0f * kPiF) / static_cast<f32>(nT);
                angs[2u * k]      = step * static_cast<f32>(k);
                angs[2u * k + 1u] = angs[2u * k] + 0.65f * step;
            }
            for (u32 i = 0; i < nStations; ++i) {
                const f32 ca = std::cos(angs[i]), sa = std::sin(angs[i]);
                outBot[i] = mb.addV({rOut * ca, 0.0f, rOut * sa});
                outTop[i] = mb.addV({rOut * ca, t,    rOut * sa});
                midBot[i] = mb.addV({rMid * ca, 0.0f, rMid * sa});
                midTop[i] = mb.addV({rMid * ca, t,    rMid * sa});
            }
            for (u32 i = 0; i < nStations; ++i) {
                const u32 ni = (i + 1u) % nStations;
                const f32 u0 = static_cast<f32>(i) / static_cast<f32>(nStations);
                const f32 u1 = static_cast<f32>(i + 1u) / static_cast<f32>(nStations);
                // Outer solid ring: outer wall, top annulus, bottom annulus
                mb.addQuad(outBot[ni], outBot[i], outTop[i], outTop[ni], {u1,0},{u0,0},{u0,1},{u1,1}, true, false, true, false);
                mb.addQuad(outTop[ni], outTop[i], midTop[i], midTop[ni], {u1,1},{u0,1},{u0,0},{u1,0}, true, false, true, false);
                mb.addQuad(outBot[i], outBot[ni], midBot[ni], midBot[i], {u0,1},{u1,1},{u1,0},{u0,0}, true, false, true, false);
                if ((i & 1u) == 1u) {
                    // Gap between teeth: inward bore wall at rMid
                    mb.addQuad(midBot[i], midBot[ni], midTop[ni], midTop[i], {u0,0},{u1,0},{u1,1},{u0,1}, true, true, true, true);
                } else {
                    // Twisted internal locking tooth seamlessly attached to the open rMid port [i..ni]
                    const f32 a0 = angs[i], a1 = angs[ni];
                    const u32 tipBot0 = mb.addV({rIn * std::cos(a0), 0.0f,   rIn * std::sin(a0)});
                    const u32 tipTop0 = mb.addV({rIn * std::cos(a0), t,      rIn * std::sin(a0)});
                    const u32 tipBot1 = mb.addV({rIn * std::cos(a1), eH - t, rIn * std::sin(a1)});
                    const u32 tipTop1 = mb.addV({rIn * std::cos(a1), eH,     rIn * std::sin(a1)});
                    mb.addQuad(midTop[ni], midTop[i], tipTop0, tipTop1, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
                    mb.addQuad(midBot[i], midBot[ni], tipBot1, tipBot0, {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
                    mb.addQuad(tipBot0, tipBot1, tipTop1, tipTop0,      {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
                    mb.addQuad(midTop[i], midBot[i], tipBot0, tipTop0,  {0,0},{1,0},{1,1},{0,1}, true, true, true, true);
                    mb.addQuad(midBot[ni], midTop[ni], tipTop1, tipBot1,{0,0},{1,0},{1,1},{0,1}, true, true, true, true);
                }
            }
        } else {
            const auto& dim = findNearestDin(kDinWasher125, dMm);
            const f32 rIn  = static_cast<f32>(dim.id * 0.5) * sc;
            const f32 rOut = static_cast<f32>(dim.od * 0.5) * sc;
            const f32 t    = static_cast<f32>(dim.t) * sc;
            mb.addRevolvedWall(segs, rOut, 0.0f, rOut, t, false, false);
            mb.addRevolvedWall(segs, rIn,  0.0f, rIn,  t, true,  false);
            mb.addAnnulus(segs, rIn, rOut, t, true);
            mb.addAnnulus(segs, rIn, rOut, 0.0f, false);
        }
        mb.finalize(outMesh, "Washer " + desc.hardwareSize);
        return true;
    }

    case SplineShapeType::Bolt: {
        // Exact analytical cubic Bezier Bolt cage evaluated through unified SplinePatch CAD kernel
        // (100% parity with index.html: true Phillips cross drives, smooth 1-span button/pan domes, crisp hex sockets & Make Editable!)
        SplineCageData boltCage{};
        if (!generateParamSolidCage(desc, boltCage)) return false;
        SplinePatchOptions opts{};
        opts.mode    = SplinePatchMode::Cad;
        opts.subdiv  = 6u;
        opts.autoLod = false;
        if (!evaluateSplinePatch(boltCage, opts, outMesh)) return false;
        outMesh.name = "Bolt " + desc.hardwareSize;
        return true;
    }

    default:
        return false;
    }
}

bool generateParamSolidCage(const ParamSolidDesc& desc, SplineCageData& outCage) {
    outCage = SplineCageData{};
    outCage.version = 4;
    outCage.approxAngle = std::clamp(desc.approxAngleDeg, 2.0, 60.0);

    constexpr f64 kKappa = 0.5522847498307936;
    auto addV = [&](Vec3d p) -> u32 {
        const u32 idx = static_cast<u32>(outCage.vertices.size());
        outCage.vertices.push_back({"v" + std::to_string(idx), p});
        return idx;
    };
    auto addSeg = [&](u32 a, u32 b, Vec3d ha, Vec3d hb, bool soft) -> u32 {
        const u32 idx = static_cast<u32>(outCage.segments.size());
        SplineSegment s{};
        s.id      = "s" + std::to_string(idx);
        s.a       = a;
        s.b       = b;
        s.ha      = ha;
        s.hb      = hb;
        s.soft    = soft;
        s.hasSoft = soft;
        outCage.segments.push_back(std::move(s));
        return idx;
    };
    auto addCell = [&](std::initializer_list<SplineCellEdgeRef> refs, bool /*planar*/) {
        SplineCell cell{};
        cell.loops.emplace_back(refs.begin(), refs.end());
        outCage.sourceCells.push_back(std::move(cell));
    };

    auto buildSphereCage = [&](f64 r) {
        const f64 k = kKappa * r;
        const u32 px = addV({+r, 0.0, 0.0});
        const u32 nx = addV({-r, 0.0, 0.0});
        const u32 py = addV({0.0, +r, 0.0});
        const u32 ny = addV({0.0, -r, 0.0});
        const u32 pz = addV({0.0, 0.0, +r});
        const u32 nz = addV({0.0, 0.0, -r});

        auto arc = [&](u32 a, u32 b) -> u32 {
            const Vec3d ua = normalize(outCage.vertices[a].pos);
            const Vec3d ub = normalize(outCage.vertices[b].pos);
            return addSeg(a, b, ub * k, ua * k, true);
        };
        // Equator XZ (CCW from -Y: px -> pz -> nx -> nz -> px)
        const u32 e_px_pz = arc(px, pz);
        const u32 e_pz_nx = arc(pz, nx);
        const u32 e_nx_nz = arc(nx, nz);
        const u32 e_nz_px = arc(nz, px);
        // Upper meridians (py -> equator)
        const u32 e_py_px = arc(py, px);
        const u32 e_py_pz = arc(py, pz);
        const u32 e_py_nx = arc(py, nx);
        const u32 e_py_nz = arc(py, nz);
        // Lower meridians (ny -> equator)
        const u32 e_ny_px = arc(ny, px);
        const u32 e_ny_pz = arc(ny, pz);
        const u32 e_ny_nx = arc(ny, nx);
        const u32 e_ny_nz = arc(ny, nz);

        // 4 upper octants (outward CCW)
        addCell({{e_py_pz, false}, {e_px_pz, true},  {e_py_px, true}},  false);
        addCell({{e_py_nx, false}, {e_pz_nx, true},  {e_py_pz, true}},  false);
        addCell({{e_py_nz, false}, {e_nx_nz, true},  {e_py_nx, true}},  false);
        addCell({{e_py_px, false}, {e_nz_px, true},  {e_py_nz, true}},  false);
        // 4 lower octants (outward CCW)
        addCell({{e_ny_px, false}, {e_px_pz, false}, {e_ny_pz, true}},  false);
        addCell({{e_ny_pz, false}, {e_pz_nx, false}, {e_ny_nx, true}},  false);
        addCell({{e_ny_nx, false}, {e_nx_nz, false}, {e_ny_nz, true}},  false);
        addCell({{e_ny_nz, false}, {e_nz_px, false}, {e_ny_px, true}},  false);
    };

    switch (desc.shape) {
    case SplineShapeType::Cube: {
        // Exact authored origin: minimum corner at (0, 0, 0) -> [0..sx] x [0..sy] x [0..sz]
        const f64 sx = std::max(desc.sizeX, 1e-9);
        const f64 sy = std::max(desc.sizeY, 1e-9);
        const f64 sz = std::max(desc.sizeZ, 1e-9);
        const u32 v000 = addV({0.0, 0.0, 0.0});
        const u32 v100 = addV({sx,  0.0, 0.0});
        const u32 v110 = addV({sx,  sy,  0.0});
        const u32 v010 = addV({0.0, sy,  0.0});
        const u32 v001 = addV({0.0, 0.0, sz});
        const u32 v101 = addV({sx,  0.0, sz});
        const u32 v111 = addV({sx,  sy,  sz});
        const u32 v011 = addV({0.0, sy,  sz});

        const Vec3d z0{0.0, 0.0, 0.0};
        const u32 e000_100 = addSeg(v000, v100, z0, z0, false);
        const u32 e100_110 = addSeg(v100, v110, z0, z0, false);
        const u32 e110_010 = addSeg(v110, v010, z0, z0, false);
        const u32 e010_000 = addSeg(v010, v000, z0, z0, false);

        const u32 e001_101 = addSeg(v001, v101, z0, z0, false);
        const u32 e101_111 = addSeg(v101, v111, z0, z0, false);
        const u32 e111_011 = addSeg(v111, v011, z0, z0, false);
        const u32 e011_001 = addSeg(v011, v001, z0, z0, false);

        const u32 e000_001 = addSeg(v000, v001, z0, z0, false);
        const u32 e100_101 = addSeg(v100, v101, z0, z0, false);
        const u32 e110_111 = addSeg(v110, v111, z0, z0, false);
        const u32 e010_011 = addSeg(v010, v011, z0, z0, false);

        // 6 planar outward-facing quad cells
        addCell({{e001_101, false}, {e101_111, false}, {e111_011, false}, {e011_001, false}}, true); // +Z
        addCell({{e000_100, true},  {e010_000, true},  {e110_010, true},  {e100_110, true}},  true); // -Z
        addCell({{e100_101, true},  {e100_110, false}, {e110_111, false}, {e101_111, true}},  true); // +X
        addCell({{e000_001, false}, {e011_001, true},  {e010_011, true},  {e010_000, false}}, true); // -X
        addCell({{e111_011, true},  {e110_111, true},  {e110_010, false}, {e010_011, false}}, true); // +Y
        addCell({{e000_100, false}, {e100_101, false}, {e001_101, true},  {e000_001, true}},  true); // -Y
        return true;
    }

    case SplineShapeType::Cylinder: {
        // Exact authored origin: bottom centre at (0, 0, 0), Y in [0..h]
        const f64 r = std::max(desc.diameter * 0.5, 1e-9);
        const f64 h = std::max(desc.height, 1e-9);
        const f64 k = kKappa * r;
        const Vec3d z0{0.0, 0.0, 0.0};
        u32 bot[4]{}, top[4]{};
        for (int i = 0; i < 4; ++i) {
            const f64 a = static_cast<f64>(i) * (kPiD * 0.5);
            bot[i] = addV({r * std::cos(a), 0.0, r * std::sin(a)});
            top[i] = addV({r * std::cos(a), h,   r * std::sin(a)});
        }
        u32 botArc[4]{}, topArc[4]{}, rail[4]{};
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) & 3;
            const f64 a0 = static_cast<f64>(i) * (kPiD * 0.5);
            const f64 a1 = static_cast<f64>(j) * (kPiD * 0.5);
            const Vec3d ha{-std::sin(a0) * k, 0.0,  std::cos(a0) * k};
            const Vec3d hb{ std::sin(a1) * k, 0.0, -std::cos(a1) * k};
            botArc[i] = addSeg(bot[i], bot[j], ha, hb, true);
            topArc[i] = addSeg(top[i], top[j], ha, hb, true);
            rail[i]   = addSeg(bot[i], top[i], z0, z0, false);
        }
        // Bottom cap (-Y), Top cap (+Y), and 4 side walls (outward)
        addCell({{botArc[0], false}, {botArc[1], false}, {botArc[2], false}, {botArc[3], false}}, true);
        addCell({{topArc[3], true},  {topArc[2], true},  {topArc[1], true},  {topArc[0], true}},  true);
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) & 3;
            addCell({{topArc[i], false}, {rail[j], true}, {botArc[i], true}, {rail[i], false}}, false);
        }
        return true;
    }

    case SplineShapeType::Tube: {
        // Exact authored origin: bottom centre at (0, 0, 0), Y in [0..h]; center bore strictly OPEN!
        const f64 rOut = std::max(desc.outerDiameter * 0.5, 2e-9);
        const f64 rIn  = std::clamp(desc.innerDiameter * 0.5, 1e-9, rOut * 0.99);
        const f64 h    = std::max(desc.height, 1e-9);
        const f64 kOut = kKappa * rOut;
        const f64 kIn  = kKappa * rIn;
        const Vec3d z0{0.0, 0.0, 0.0};

        u32 oBot[4]{}, oTop[4]{}, iBot[4]{}, iTop[4]{};
        for (int i = 0; i < 4; ++i) {
            const f64 a = static_cast<f64>(i) * (kPiD * 0.5);
            const f64 ca = std::cos(a), sa = std::sin(a);
            oBot[i] = addV({rOut * ca, 0.0, rOut * sa});
            oTop[i] = addV({rOut * ca, h,   rOut * sa});
            iBot[i] = addV({rIn  * ca, 0.0, rIn  * sa});
            iTop[i] = addV({rIn  * ca, h,   rIn  * sa});
        }
        u32 oBotA[4]{}, oTopA[4]{}, iBotA[4]{}, iTopA[4]{};
        u32 oRail[4]{}, iRail[4]{}, bRad[4]{}, tRad[4]{};
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) & 3;
            const f64 a0 = static_cast<f64>(i) * (kPiD * 0.5);
            const f64 a1 = static_cast<f64>(j) * (kPiD * 0.5);
            const Vec3d haO{-std::sin(a0) * kOut, 0.0,  std::cos(a0) * kOut};
            const Vec3d hbO{ std::sin(a1) * kOut, 0.0, -std::cos(a1) * kOut};
            const Vec3d haI{-std::sin(a0) * kIn,  0.0,  std::cos(a0) * kIn};
            const Vec3d hbI{ std::sin(a1) * kIn,  0.0, -std::cos(a1) * kIn};
            oBotA[i] = addSeg(oBot[i], oBot[j], haO, hbO, true);
            oTopA[i] = addSeg(oTop[i], oTop[j], haO, hbO, true);
            iBotA[i] = addSeg(iBot[i], iBot[j], haI, hbI, true);
            iTopA[i] = addSeg(iTop[i], iTop[j], haI, hbI, true);
            oRail[i] = addSeg(oBot[i], oTop[i], z0, z0, false);
            iRail[i] = addSeg(iBot[i], iTop[i], z0, z0, false);
            bRad[i]  = addSeg(oBot[i], iBot[i], z0, z0, false);
            tRad[i]  = addSeg(oTop[i], iTop[i], z0, z0, false);
        }
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) & 3;
            // Outer wall (outward)
            addCell({{oTopA[i], false}, {oRail[j], true},  {oBotA[i], true},  {oRail[i], false}}, false);
            // Inner wall (inward toward bore axis)
            addCell({{iBotA[i], false}, {iRail[j], false}, {iTopA[i], true},  {iRail[i], true}},  false);
            // Top annular ring sector (+Y)
            addCell({{oTopA[i], true},  {tRad[i],  false}, {iTopA[i], false}, {tRad[j],  true}},  true);
            // Bottom annular ring sector (-Y)
            addCell({{oBotA[i], false}, {bRad[j],  false}, {iBotA[i], true},  {bRad[i],  true}},  true);
        }
        return true;
    }

    case SplineShapeType::Sphere: {
        const f64 r = std::max(desc.diameter * 0.5, 1e-9);
        buildSphereCage(r);
        return true;
    }

    case SplineShapeType::Capsule: {
        const f64 r      = std::max(desc.diameter * 0.5, 1e-9);
        const f64 cylH   = std::max(desc.height, 0.0);
        const f64 totalH = std::max(cylH, desc.totalHeight);
        const f64 capH   = std::max(0.0, 0.5 * (totalH - cylH));
        if (capH <= 1e-6 * std::max(1.0, r)) {
            // Flat-capped cylinder
            const f64 halfC = 0.5 * cylH;
            const f64 k = kKappa * r;
            u32 low[4]{}, high[4]{};
            for (int i = 0; i < 4; ++i) {
                const f64 a = static_cast<f64>(i) * (kPiD * 0.5);
                low[i]  = addV({r * std::cos(a), -halfC, r * std::sin(a)});
                high[i] = addV({r * std::cos(a), +halfC, r * std::sin(a)});
            }
            u32 lowA[4]{}, highA[4]{}, midR[4]{};
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                const f64 a0 = static_cast<f64>(i) * (kPiD * 0.5);
                const f64 a1 = static_cast<f64>(j) * (kPiD * 0.5);
                const Vec3d ha{-std::sin(a0) * k, 0.0,  std::cos(a0) * k};
                const Vec3d hb{ std::sin(a1) * k, 0.0, -std::cos(a1) * k};
                lowA[i]  = addSeg(low[i],  low[j],  ha, hb, true);
                highA[i] = addSeg(high[i], high[j], ha, hb, true);
                midR[i]  = addSeg(low[i],  high[i], {0,0,0}, {0,0,0}, false);
            }
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                addCell({{highA[i], false}, {midR[j], true}, {lowA[i], true}, {midR[i], false}}, false);
            }
            addCell({{highA[0], true}, {highA[3], true}, {highA[2], true}, {highA[1], true}}, true);
            addCell({{lowA[0], false}, {lowA[1], false}, {lowA[2], false}, {lowA[3], false}}, true);
            return true;
        }
        if (cylH <= 1e-6 * std::max(1.0, r)) {
            // Smooth ellipsoid/sphere with ONE shared equator ring (zero crease!)
            const f64 kr = kKappa * r;
            const f64 ky = kKappa * capH;
            const u32 botV = addV({0.0, -capH, 0.0});
            const u32 topV = addV({0.0, +capH, 0.0});
            u32 eq[4]{}, botM[4]{}, topM[4]{}, eqA[4]{};
            for (int i = 0; i < 4; ++i) {
                const f64 a = static_cast<f64>(i) * (kPiD * 0.5);
                eq[i] = addV({r * std::cos(a), 0.0, r * std::sin(a)});
            }
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                const f64 a0 = static_cast<f64>(i) * (kPiD * 0.5);
                const f64 a1 = static_cast<f64>(j) * (kPiD * 0.5);
                const Vec3d rad0{std::cos(a0), 0.0, std::sin(a0)};
                botM[i] = addSeg(botV, eq[i], rad0 * kr, Vec3d{0.0, -ky, 0.0}, true);
                topM[i] = addSeg(eq[i], topV, Vec3d{0.0, +ky, 0.0}, rad0 * kr, true);
                const Vec3d ha{-std::sin(a0) * kr, 0.0,  std::cos(a0) * kr};
                const Vec3d hb{ std::sin(a1) * kr, 0.0, -std::cos(a1) * kr};
                eqA[i]  = addSeg(eq[i], eq[j], ha, hb, true);
            }
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                addCell({{topM[j], true}, {eqA[i], true}, {topM[i], false}}, false);
                addCell({{botM[i], false}, {eqA[i], false}, {botM[j], true}}, false);
            }
            return true;
        }
        const f64 halfC = 0.5 * cylH;
        const f64 kr    = kKappa * r;
        const f64 ky    = kKappa * capH;
        const u32 botV  = addV({0.0, -halfC - capH, 0.0});
        const u32 topV  = addV({0.0, +halfC + capH, 0.0});
        u32 low[4]{}, high[4]{};
        for (int i = 0; i < 4; ++i) {
            const f64 a = static_cast<f64>(i) * (kPiD * 0.5);
            low[i]  = addV({r * std::cos(a), -halfC, r * std::sin(a)});
            high[i] = addV({r * std::cos(a), +halfC, r * std::sin(a)});
        }
        u32 botM[4]{}, midR[4]{}, topM[4]{}, lowA[4]{}, highA[4]{};
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) & 3;
            const f64 a0 = static_cast<f64>(i) * (kPiD * 0.5);
            const f64 a1 = static_cast<f64>(j) * (kPiD * 0.5);
            const Vec3d rad0{std::cos(a0), 0.0, std::sin(a0)};
            botM[i]  = addSeg(botV,    low[i],  rad0 * kr, Vec3d{0.0, -ky, 0.0}, true);
            midR[i]  = addSeg(low[i],  high[i], Vec3d{0.0, cylH / 3.0, 0.0}, Vec3d{0.0, -cylH / 3.0, 0.0}, true);
            topM[i]  = addSeg(high[i], topV,    Vec3d{0.0, +ky, 0.0}, rad0 * kr, true);
            const Vec3d ha{-std::sin(a0) * kr, 0.0,  std::cos(a0) * kr};
            const Vec3d hb{ std::sin(a1) * kr, 0.0, -std::cos(a1) * kr};
            lowA[i]  = addSeg(low[i],  low[j],  ha, hb, true);
            highA[i] = addSeg(high[i], high[j], ha, hb, true);
        }
        for (int i = 0; i < 4; ++i) {
            const int j = (i + 1) & 3;
            addCell({{topM[j],  true},  {highA[i], true},  {topM[i], false}}, false);
            addCell({{highA[i], false}, {midR[j],  true},  {lowA[i], true}, {midR[i], false}}, false);
            addCell({{botM[i],  false}, {lowA[i],  false}, {botM[j], true}},  false);
        }
        return true;
    }

    case SplineShapeType::Bolt: {
        // Exact analytical cubic Bezier Bolt cage (direct port of index.html bolt builder + explicit cells!)
        const f64 dMm = parseMetricDiameterMm(desc.hardwareSize, 6.0);
        const f64 sc  = desc.unitScale;
        const std::string& ht = desc.hardwareType;
        const bool isHex933  = (ht.find("933") != std::string::npos);
        const bool isFlange  = (ht.find("6921") != std::string::npos);
        const bool isCsk7991 = (ht.find("7991") != std::string::npos);
        const bool isCsk965  = (ht.find("965") != std::string::npos);
        const bool isCsk7982 = (ht.find("7982") != std::string::npos);
        const bool isBtn7380 = (ht.find("7380") != std::string::npos);
        const bool isPan7985 = (ht.find("7985") != std::string::npos);

        const DinBoltRow& dim =
            isHex933  ? findNearestDin(kDinBolt933, dMm) :
            isFlange  ? findNearestDin(kDinBolt6921, dMm) :
            isCsk7991 ? findNearestDin(kDinBolt7991, dMm) :
            isCsk965  ? findNearestDin(kDinBolt965, dMm) :
            isCsk7982 ? findNearestDin(kDinBolt7982, dMm) :
            isBtn7380 ? findNearestDin(kIsoBolt7380, dMm) :
            isPan7985 ? findNearestDin(kDinBolt7985, dMm) :
                        findNearestDin(kDinBolt912, dMm);

        struct Ring {
            std::vector<u32> verts;
            std::vector<u32> segs;
        };
        auto addSeqRing = [&](const std::vector<Vec2d>& pts2d,
                              const std::vector<std::pair<Vec2d, Vec2d>>* handles2d,
                              f64 y, bool soft) -> Ring {
            Ring rg{};
            const size_t n = pts2d.size();
            rg.verts.reserve(n);
            rg.segs.reserve(n);
            const u32 seqIdx = static_cast<u32>(outCage.sequences.size());
            SplineSequence seq{};
            seq.id = "q" + std::to_string(seqIdx);
            seq.closed = true;
            for (size_t i = 0; i < n; ++i) {
                rg.verts.push_back(addV({pts2d[i].x, y, pts2d[i].y}));
            }
            seq.first = rg.verts[0];
            for (size_t i = 0; i < n; ++i) {
                const size_t j = (i + 1) % n;
                Vec3d ha{0,0,0}, hb{0,0,0};
                if (handles2d) {
                    ha = {(*handles2d)[i].first.x,  0.0, (*handles2d)[i].first.y};
                    hb = {(*handles2d)[i].second.x, 0.0, (*handles2d)[i].second.y};
                }
                const u32 sid = addSeg(rg.verts[i], rg.verts[j], ha, hb, soft);
                outCage.segments[sid].sequence = seq.id;
                seq.segments.push_back(sid);
                rg.segs.push_back(sid);
            }
            outCage.sequences.push_back(std::move(seq));
            return rg;
        };
        auto addCircleRing = [&](f64 rad, f64 y) -> Ring {
            std::vector<Vec2d> pts(4);
            std::vector<std::pair<Vec2d, Vec2d>> hs(4);
            const f64 k = kKappa * rad;
            for (int i = 0; i < 4; ++i) {
                const f64 a0 = static_cast<f64>(i) * (kPiD * 0.5);
                const f64 a1 = static_cast<f64>(i + 1) * (kPiD * 0.5);
                pts[i] = {std::cos(a0) * rad, std::sin(a0) * rad};
                hs[i]  = {{-std::sin(a0) * k, std::cos(a0) * k},
                          { std::sin(a1) * k, -std::cos(a1) * k}};
            }
            return addSeqRing(pts, &hs, y, true);
        };
        auto addHexRing = [&](f64 sFlats, f64 y) -> Ring {
            const f64 rad = sFlats / std::sqrt(3.0);
            std::vector<Vec2d> pts(6);
            for (int i = 0; i < 6; ++i) {
                const f64 a = (2.0 * kPiD * static_cast<f64>(i)) / 6.0;
                pts[i] = {std::cos(a) * rad, std::sin(a) * rad};
            }
            return addSeqRing(pts, nullptr, y, false);
        };
        auto addPhillipsRing = [&](f64 drvD, f64 scaleF, f64 y) -> Ring {
            const f64 n = 0.5 * drvD * scaleF;
            const f64 r = 0.115 * drvD * scaleF;
            // Exact index.html xe(a, t) 12-point cross profile
            const std::vector<Vec2d> pts = {
                { n,  r}, { r,  r}, { r,  n}, {-r,  n}, {-r,  r}, {-n,  r},
                {-n, -r}, {-r, -r}, {-r, -n}, { r, -n}, { r, -r}, { n, -r}
            };
            return addSeqRing(pts, nullptr, y, false);
        };
        auto addRibSeg = [&](u32 va, u32 vb, Vec3d ha, Vec3d hb, bool soft) -> u32 {
            const u32 seqIdx = static_cast<u32>(outCage.sequences.size());
            SplineSequence seq{};
            seq.id = "q" + std::to_string(seqIdx);
            seq.closed = false;
            seq.first = va;
            const u32 sid = addSeg(va, vb, ha, hb, soft);
            outCage.segments[sid].sequence = seq.id;
            seq.segments.push_back(sid);
            outCage.sequences.push_back(std::move(seq));
            return sid;
        };
        auto connectRings = [&](const Ring& bot, const Ring& top, bool outward) {
            const size_t n = std::min(bot.verts.size(), top.verts.size());
            std::vector<u32> ribs(n);
            for (size_t i = 0; i < n; ++i) {
                ribs[i] = addRibSeg(bot.verts[i], top.verts[i], {0,0,0}, {0,0,0}, false);
            }
            for (size_t i = 0; i < n; ++i) {
                const size_t j = (i + 1) % n;
                SplineCell cell{};
                if (outward) {
                    cell.loops.push_back({{bot.segs[i], true}, {ribs[i], false}, {top.segs[i], false}, {ribs[j], true}});
                } else {
                    cell.loops.push_back({{bot.segs[i], false}, {ribs[j], false}, {top.segs[i], true}, {ribs[i], true}});
                }
                outCage.sourceCells.push_back(std::move(cell));
            }
        };
        auto addCapCell = [&](const Ring& outer, const Ring* hole, bool normalUp) {
            SplineCell cell{};
            std::vector<SplineCellEdgeRef> lp0;
            lp0.reserve(outer.segs.size());
            if (normalUp) {
                // Ring runs CCW in (x, z) -> reversing yields +Y normal
                for (size_t i = outer.segs.size(); i > 0; --i) lp0.push_back({outer.segs[i - 1], true});
            } else {
                for (size_t i = 0; i < outer.segs.size(); ++i) lp0.push_back({outer.segs[i], false});
            }
            cell.loops.push_back(std::move(lp0));
            if (hole) {
                std::vector<SplineCellEdgeRef> lp1;
                lp1.reserve(hole->segs.size());
                if (normalUp) {
                    for (size_t i = 0; i < hole->segs.size(); ++i) lp1.push_back({hole->segs[i], false});
                } else {
                    for (size_t i = hole->segs.size(); i > 0; --i) lp1.push_back({hole->segs[i - 1], true});
                }
                cell.loops.push_back(std::move(lp1));
            }
            outCage.sourceCells.push_back(std::move(cell));
        };

        const f64 d     = dim.d * sc;
        const f64 headD = dim.head * sc;
        const f64 hHead = dim.h * sc;
        const f64 drv   = dim.drive * sc;
        const f64 dDep  = dim.depth * sc;
        const f64 pitch = dim.pitch * sc;
        const f64 len   = std::max(desc.boltLength, d * 0.5);
        const bool isCsk = isCsk7991 || isCsk965 || isCsk7982;
        const f64 yShankTop = isCsk ? -hHead : 0.0;
        const f64 yDriveTop = isCsk ? 0.0 : hHead;

        // 1. Shank + Tip (mounting plane strictly at Y = 0!)
        Ring shankTop{};
        if (isCsk7982) {
            const f64 tipLen = std::min(0.85 * d, 0.4 * std::max(0.0, len - hHead));
            const u32 vTip = addV({0.0, -len, 0.0});
            const Ring m = addCircleRing(d * 0.5, -len + tipLen);
            u32 tipRibs[4]{};
            for (int i = 0; i < 4; ++i) tipRibs[i] = addRibSeg(vTip, m.verts[i], {0,0,0}, {0,0,0}, false);
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                addCell({{tipRibs[i], false}, {m.segs[i], false}, {tipRibs[j], true}}, false);
            }
            if (yShankTop > -len + tipLen + 1e-9 * sc) {
                shankTop = addCircleRing(d * 0.5, yShankTop);
                connectRings(m, shankTop, true);
            } else {
                shankTop = m;
            }
        } else {
            const f64 chamf = std::min({0.45 * pitch, 0.1 * d, std::max(0.0, (len - (isCsk ? hHead : 0.0)) * 0.25)});
            if (chamf > 1e-9 * sc && len > (isCsk ? hHead : 0.0) + chamf + 1e-9 * sc) {
                const Ring bot = addCircleRing(d * 0.5 - chamf, -len);
                addCapCell(bot, nullptr, false);
                const Ring mid = addCircleRing(d * 0.5, -len + chamf);
                connectRings(bot, mid, true);
                shankTop = addCircleRing(d * 0.5, yShankTop);
                connectRings(mid, shankTop, true);
            } else {
                const Ring bot = addCircleRing(d * 0.5, -len);
                addCapCell(bot, nullptr, false);
                shankTop = addCircleRing(d * 0.5, yShankTop);
                connectRings(bot, shankTop, true);
            }
        }

        // 2. Head + Drive Socket
        const bool hasHexDrive = isCsk7991 || isBtn7380 || (!isHex933 && !isFlange && !isCsk965 && !isCsk7982 && !isPan7985);
        const bool hasPhDrive  = isCsk965 || isCsk7982 || isPan7985;
        Ring headTopRing{};
        if (isHex933) {
            const Ring hex0 = addHexRing(drv, 0.0);
            const Ring hex1 = addHexRing(drv, hHead);
            addCapCell(hex0, &shankTop, false);
            connectRings(hex0, hex1, true);
            addCapCell(hex1, nullptr, true);
        } else if (isFlange) {
            const Ring fl0 = addCircleRing(headD * 0.5, 0.0);
            const Ring fl1 = addCircleRing(headD * 0.5, dDep);
            addCapCell(fl0, &shankTop, false);
            connectRings(fl0, fl1, true);
            const Ring hex0 = addHexRing(drv, dDep);
            const Ring hex1 = addHexRing(drv, hHead);
            addCapCell(fl1, &hex0, true);
            connectRings(hex0, hex1, true);
            addCapCell(hex1, nullptr, true);
        } else if (isCsk) {
            const f64 angDeg = isCsk7982 ? 80.0 : 90.0;
            const f64 rimE   = std::max(0.0, hHead - (headD - d) / (2.0 * std::tan(angDeg * kPiD / 360.0)));
            const Ring cskRim = addCircleRing(headD * 0.5, -rimE);
            connectRings(shankTop, cskRim, true);
            if (rimE > 1e-9 * sc) {
                headTopRing = addCircleRing(headD * 0.5, 0.0);
                connectRings(cskRim, headTopRing, true);
            } else {
                headTopRing = cskRim;
            }
        } else if (isBtn7380 || isPan7985) {
            // Exact index.html smooth 1-span cubic Bezier dome (ZERO horizontal ring creases!)
            const f64 rHead = headD * 0.5;
            const f64 rTop  = hasHexDrive
                ? std::min(0.84 * rHead, drv / std::sqrt(3.0) + 0.04 * d)
                : std::min(0.86 * rHead, 0.52 * drv + 0.03 * d);
            const f64 ySh   = isPan7985 ? (0.48 * hHead) : (0.10 * hHead);
            const Ring hd0  = addCircleRing(rHead, 0.0);
            const Ring hd1  = addCircleRing(rHead, ySh);
            headTopRing     = addCircleRing(rTop, hHead);
            addCapCell(hd0, &shankTop, false);
            connectRings(hd0, hd1, true);
            u32 domeRibs[4]{};
            for (int i = 0; i < 4; ++i) {
                const f64 a = static_cast<f64>(i) * (kPiD * 0.5);
                const Vec3d ha{0.0, kKappa * (hHead - ySh), 0.0};
                const Vec3d hb{kKappa * (rHead - rTop) * std::cos(a), 0.0, kKappa * (rHead - rTop) * std::sin(a)};
                domeRibs[i] = addRibSeg(hd1.verts[i], headTopRing.verts[i], ha, hb, true);
            }
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                addCell({{hd1.segs[i], true}, {domeRibs[i], false}, {headTopRing.segs[i], false}, {domeRibs[j], true}}, false);
            }
        } else {
            // DIN 912 Socket Head Cap Screw
            const Ring hd0 = addCircleRing(headD * 0.5, 0.0);
            headTopRing    = addCircleRing(headD * 0.5, hHead);
            addCapCell(hd0, &shankTop, false);
            connectRings(hd0, headTopRing, true);
        }

        if (hasHexDrive) {
            const f64 effDepth = std::min(dDep, std::max(0.1 * sc, (isCsk ? hHead : hHead) * 0.92));
            const Ring drvTop = addHexRing(drv, yDriveTop);
            const Ring drvBot = addHexRing(drv, yDriveTop - effDepth);
            addCapCell(headTopRing, &drvTop, true);
            connectRings(drvBot, drvTop, false);
            addCapCell(drvBot, nullptr, true);
        } else if (hasPhDrive) {
            const f64 effDepth = std::min(dDep, std::max(0.1 * sc, hHead * 0.92));
            const Ring drvTop = addPhillipsRing(drv, 1.0, yDriveTop);
            const Ring drvBot = addPhillipsRing(drv, 0.48, yDriveTop - effDepth);
            addCapCell(headTopRing, &drvTop, true);
            connectRings(drvBot, drvTop, false);
            addCapCell(drvBot, nullptr, true);
        }

        outCage.nextId = static_cast<u32>(outCage.vertices.size() + outCage.segments.size() + 1);
        return true;
    }

    case SplineShapeType::Nut:
    case SplineShapeType::Washer: {
        CanonicalMesh tmp{};
        if (!generateParamSolid(desc, tmp)) return false;
        return spline_edit::convertMeshToSplinePatch(tmp, outCage, 44.0f);
    }

    default:
        return false;
    }
}

bool generateParamSpline(const ParamSplineDesc& desc, SplineCageData& outCage) {
    outCage = SplineCageData{};
    outCage.version = 4;
    outCage.approxAngle = std::clamp(desc.approxAngleDeg, 2.0, 60.0);

#ifndef __EMSCRIPTEN__
    // Text uses the native decoder for the shared embedded font. Other
    // profiles use the same primitive builder as the PWA spline worker.
    if (desc.shape != SplineShapeType::Text)
        return cad::buildPwaProfile(paramSplineToSplineBlob(desc, 1000.0), outCage);
#endif

    switch (desc.shape) {
    case SplineShapeType::Square: {
        // Frame authored origin: Square minimum corner at (0, 0, 0) -> [0..side1] x [0..side2]!
        const f64 w = std::max(desc.side1, 1e-9);
        const f64 h = std::max(desc.side2, 1e-9);
        outCage = spline_edit::makeSquareSpline(w, h, 0.0, 2);
        const Vec3d shift{0.5 * w, 0.5 * h, 0.0};
        for (auto& v : outCage.vertices) v.pos = v.pos + shift;
        return true;
    }

    case SplineShapeType::Circle:
        outCage = spline_edit::makeCircleSpline(std::max(desc.diameter * 0.5, 1e-9), 2);
        return true;

    case SplineShapeType::Polyhedron:
        outCage = spline_edit::makeNGonSpline(std::max(desc.diameter * 0.5, 1e-9), std::clamp(desc.faces, 3u, 64u), 2);
        return true;

    case SplineShapeType::Helix: {
        // Frame authored origin: Helix first point at (0, 0, 0), built in local XY advancing along +Z
        // (so Persp/Top splineCreationFrame rotates +Z vertical and Front/Right keep authored axes).
        const f64 r0 = std::max(desc.startDiameter * 0.5, 1e-9);
        const f64 r1 = std::max(desc.endDiameter * 0.5, 1e-9);
        const f64 turns = std::clamp(desc.turns, 0.001, 256.0);
        const f64 pitch = std::max(desc.pitch, 0.0);
        const f64 totalAng = 2.0 * kPiD * turns;
        const u32 segCount = std::clamp<u32>(static_cast<u32>(std::ceil(4.0 * turns)), 1u, 512u);
        const f64 drDa = (r1 - r0) / std::max(totalAng, 1e-9);
        const f64 dzDa = pitch / (2.0 * kPiD);

        SplineSequence seq{};
        seq.id = "q0"; seq.closed = false; seq.first = 0;
        const Vec3d firstPt{r0, 0.0, 0.0};
        for (u32 i = 0; i <= segCount; ++i) {
            const f64 u = static_cast<f64>(i) / static_cast<f64>(segCount);
            const f64 ang = totalAng * u;
            const f64 r = r0 + (r1 - r0) * u;
            const Vec3d raw{r * std::cos(ang), r * std::sin(ang), u * pitch * turns};
            outCage.vertices.push_back({"v" + std::to_string(i), raw - firstPt});
        }
        for (u32 i = 0; i < segCount; ++i) {
            const f64 u0 = static_cast<f64>(i) / static_cast<f64>(segCount);
            const f64 u1 = static_cast<f64>(i + 1u) / static_cast<f64>(segCount);
            const f64 a0 = totalAng * u0, a1 = totalAng * u1;
            const f64 da = a1 - a0;
            const f64 ra = r0 + (r1 - r0) * u0;
            const f64 rb = r0 + (r1 - r0) * u1;
            const f64 m  = (4.0 / 3.0) * std::tan(da * 0.25);
            const f64 c0 = std::cos(a0), s0 = std::sin(a0);
            const f64 c1 = std::cos(a1), s1 = std::sin(a1);
            SplineSegment s{};
            s.id = "e" + std::to_string(i);
            s.a = i; s.b = i + 1u;
            s.ha = {(drDa * c0 - ra * s0) * m,  (drDa * s0 + ra * c0) * m,  dzDa * da / 3.0};
            s.hb = {-(drDa * c1 - rb * s1) * m, -(drDa * s1 + rb * c1) * m, -dzDa * da / 3.0};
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
        // Exact 20° pressure-angle mathematical involute spur gear with cubic Bezier flanks & arcs
        // (direct port of index.html FrameSpline gear builder!).
        const u32 z = std::clamp(desc.teeth, 4u, 200u);
        const f64 m = std::max(desc.moduleMm * desc.unitScale, 1e-6);
        const f64 alpha = 20.0 * (kPiD / 180.0);
        const f64 pitchAng = (2.0 * kPiD) / static_cast<f64>(z);
        const f64 rp = 0.5 * m * static_cast<f64>(z);
        const f64 rb = rp * std::cos(alpha);
        const f64 ra = rp + m;
        const f64 rf = std::max(0.05 * m, rp - 1.25 * m);
        const f64 rootT = std::sqrt(std::max(0.0, (rf / rb) * (rf / rb) - 1.0));
        const f64 tipT  = std::sqrt(std::max(0.0, (ra / rb) * (ra / rb) - 1.0));
        const f64 invA  = std::tan(alpha) - alpha;
        const f64 halfToothAng = kPiD / (2.0 * static_cast<f64>(z));

        auto rot2 = [](Vec3d p, f64 ang) -> Vec3d {
            const f64 c = std::cos(ang), s = std::sin(ang);
            return {p.x * c - p.y * s, p.x * s + p.y * c, 0.0};
        };
        auto involutePt = [&](f64 t, f64 side, f64 rot) -> Vec3d {
            const Vec3d raw{rb * (std::cos(t) + t * std::sin(t)),
                            rb * (std::sin(t) - t * std::cos(t)), 0.0};
            const Vec3d s = rot2(raw, -halfToothAng - invA);
            const Vec3d o = (side < 0.0) ? s : Vec3d{s.x, -s.y, 0.0};
            return rot2(o, rot);
        };
        auto involuteDeriv = [&](f64 t, f64 side, f64 rot) -> Vec3d {
            const Vec3d v = rot2({rb * t * std::cos(t), rb * t * std::sin(t), 0.0}, -halfToothAng - invA);
            return rot2((side < 0.0) ? v : Vec3d{v.x, -v.y, 0.0}, rot);
        };
        auto evalCubic = [](const CubicSpan& c, f64 u) -> Vec3d {
            const f64 om = 1.0 - u;
            return c.p0 * (om * om * om) + c.p1 * (3.0 * om * om * u) +
                   c.p2 * (3.0 * om * u * u) + c.p3 * (u * u * u);
        };
        auto fitFlank = [&](f64 side, f64 rot) -> std::vector<CubicSpan> {
            std::vector<CubicSpan> curves;
            auto recurse = [&](auto& self, f64 ta, f64 tb, int depth) -> void {
                const Vec3d a = involutePt(ta, side, rot);
                const Vec3d b = involutePt(tb, side, rot);
                const Vec3d da = involuteDeriv(ta, side, rot);
                const Vec3d db = involuteDeriv(tb, side, rot);
                const f64 step = (tb - ta) / 3.0;
                const CubicSpan cp{a, a + da * step, b - db * step, b, true};
                f64 maxErr = 0.0;
                for (f64 u : {0.125, 0.25, 0.5, 0.75, 0.875}) {
                    maxErr = std::max(maxErr, length(evalCubic(cp, u) - involutePt(ta + (tb - ta) * u, side, rot)));
                }
                if (maxErr > m * 0.008 && depth < 8) {
                    const f64 mid = 0.5 * (ta + tb);
                    self(self, ta, mid, depth + 1);
                    self(self, mid, tb, depth + 1);
                } else {
                    curves.push_back(cp);
                }
            };
            const f64 pitchT = std::tan(alpha);
            if (rootT < pitchT && pitchT < tipT) {
                recurse(recurse, rootT, pitchT, 0);
                recurse(recurse, pitchT, tipT, 0);
            } else {
                recurse(recurse, rootT, tipT, 0);
            }
            return curves;
        };

        std::vector<CubicSpan> spans;
        spans.reserve(static_cast<size_t>(z) * 8u);
        for (u32 i = 0; i < z; ++i) {
            const f64 rot = static_cast<f64>(i) * pitchAng;
            const Vec3d pRootL = involutePt(rootT, -1.0, rot);
            const Vec3d pTipL  = involutePt(tipT,  -1.0, rot);
            const Vec3d pTipR  = involutePt(tipT,  +1.0, rot);
            const Vec3d pRootR = involutePt(rootT, +1.0, rot);
            const f64 aRootL = std::atan2(pRootL.y, pRootL.x);
            const f64 aRootR = std::atan2(pRootR.y, pRootR.x);
            const Vec3d hL{rf * std::cos(aRootL), rf * std::sin(aRootL), 0.0};
            const Vec3d hR{rf * std::cos(aRootR), rf * std::sin(aRootR), 0.0};

            if (length(hL - pRootL) > 1e-9) spans.push_back({hL, hL, pRootL, pRootL, false});
            auto leftFlank = fitFlank(-1.0, rot);
            spans.insert(spans.end(), leftFlank.begin(), leftFlank.end());

            f64 aTipL = std::atan2(pTipL.y, pTipL.x);
            f64 aTipR = std::atan2(pTipR.y, pTipR.x);
            while (aTipR < aTipL) aTipR += 2.0 * kPiD;
            spans.push_back(makeCircularArcSpan(ra, aTipL, aTipR));

            auto rightFlank = fitFlank(+1.0, rot);
            for (auto it = rightFlank.rbegin(); it != rightFlank.rend(); ++it) {
                spans.push_back({it->p3, it->p2, it->p1, it->p0, true});
            }
            if (length(pRootR - hR) > 1e-9) spans.push_back({pRootR, pRootR, hR, hR, false});

            const Vec3d nextRootL = involutePt(rootT, -1.0, rot + pitchAng);
            f64 aNext = std::atan2(nextRootL.y, nextRootL.x);
            f64 aCur  = std::atan2(hR.y, hR.x);
            while (aNext < aCur) aNext += 2.0 * kPiD;
            spans.push_back(makeCircularArcSpan(rf, aCur, aNext));
        }
        appendCubicSpansClosedLoop(outCage, spans);

        const f64 boreR = std::min(std::max(0.0, desc.boreDiameter * 0.5), 0.99 * rf);
        if (boreR > 1e-5) appendCircularHoleLoop(outCage, boreR);
        return true;
    }

    case SplineShapeType::Pulley: {
        // Exact GT2 / GT3 / GT5 / H3M / H5M timing pulley using index.html Je profiles
        const auto prof = getPulleyProfile(desc.pulleyProfile);
        const u32 z = std::clamp(desc.teeth, 8u, 200u);
        const f64 sc = desc.unitScale;
        const f64 pitchAng = (2.0 * kPiD) / static_cast<f64>(z);
        const f64 pitchDiam = (static_cast<f64>(z) * prof.pitch) / kPiD;
        const f64 rOuter = 0.5 * std::max(0.2, pitchDiam - 2.0 * prof.pld);
        const f64 halfMouth = std::abs(prof.pts[0].x);
        const f64 uRad = std::sqrt(std::max(rOuter * rOuter - halfMouth * halfMouth, rOuter * rOuter * 1e-4));

        // Map local tooth (x, depth) onto polar tooth position at angle theta, scaled to scene units
        auto mapPt = [&](Vec2d lp, f64 theta) -> Vec3d {
            const f64 c = std::cos(theta), s = std::sin(theta);
            const f64 rad = uRad - lp.y;
            return {(c * rad - s * lp.x) * sc, (s * rad + c * lp.x) * sc, 0.0};
        };

        // Compress half-profile into smooth Catmull-Rom-derived cubic spans (symmetric left & right)
        f64 maxDepth = 0.0;
        for (size_t k = 0; k < prof.count; ++k) maxDepth = std::max(maxDepth, prof.pts[k].y);
        // Pick 5 key samples across full symmetric valley (0, 25%, 50% bottom, 75%, 100%)
        const size_t nP = prof.count;
        const std::array<size_t, 5> keyIdx = {
            0,
            nP / 4,
            nP / 2,
            (nP * 3) / 4,
            nP - 1
        };

        std::vector<CubicSpan> spans;
        spans.reserve(static_cast<size_t>(z) * 5u);
        for (u32 i = 0; i < z; ++i) {
            const f64 theta = static_cast<f64>(i) * pitchAng;
            Vec3d kp[5];
            for (int k = 0; k < 5; ++k) kp[k] = mapPt(prof.pts[keyIdx[k]], theta);
            for (int k = 0; k < 4; ++k) {
                const Vec3d pPrev = (k > 0) ? kp[k - 1] : mapPt({prof.pts[0].x - 0.15 * prof.pitch, 0.0}, theta);
                const Vec3d pNext = (k + 2 < 5) ? kp[k + 2] : mapPt({prof.pts[nP - 1].x + 0.15 * prof.pitch, 0.0}, theta);
                const Vec3d t0 = (kp[k + 1] - pPrev) * (1.0 / 6.0);
                const Vec3d t1 = (pNext - kp[k]) * (1.0 / 6.0);
                spans.push_back({kp[k], kp[k] + t0, kp[k + 1] - t1, kp[k + 1], true});
            }
            // Outer circular land arc to next tooth mouth
            const Vec3d pEnd  = kp[4];
            const Vec3d pNext = mapPt(prof.pts[0], theta + pitchAng);
            f64 a0 = std::atan2(pEnd.y, pEnd.x);
            f64 a1 = std::atan2(pNext.y, pNext.x);
            while (a1 < a0) a1 += 2.0 * kPiD;
            spans.push_back(makeCircularArcSpan(rOuter * sc, a0, a1));
        }
        appendCubicSpansClosedLoop(outCage, spans);

        const f64 rRoot = std::max(0.01, uRad - maxDepth) * sc;
        const f64 boreR = std::min(std::max(0.0, desc.boreDiameter * 0.5), 0.99 * rRoot);
        if (boreR > 1e-5) appendCircularHoleLoop(outCage, boreR);
        return true;
    }

    case SplineShapeType::Text: {
        // Exact embedded Droid Sans cubic Bezier vector font (591 glyphs: Latin, Cyrillic, Greek, math!)
        // Frame authored origin: first-line left baseline at (0, 0, 0)!
        const auto& font = embeddedFont();
        const std::string& rawTxt = desc.text.empty() ? std::string("Text") : desc.text;
        const std::vector<u32> cps = decodeUtf8Codepoints(rawTxt);
        const f64 scale = std::max(desc.textHeight, 1e-4) / 100.0; // Native font cap height = 100 mm
        const f64 lineH = embedded_font::kLineHeight;
        const f64 baseY = -embedded_font::kBaseline; // Shifts glyph baseline from -49.3 to Y = 0!

        auto findGlyph = [&](u32 cp) -> const FontGlyph* {
            if (auto it = font.glyphs.find(cp); it != font.glyphs.end()) return &it->second;
            if (auto it = font.glyphs.find(static_cast<u32>('?')); it != font.glyphs.end()) return &it->second;
            return nullptr;
        };

        f64 x = 0.0;
        f64 y = baseY;
        for (u32 cp : cps) {
            if (cp == '\r') continue;
            if (cp == '\n') {
                x = 0.0;
                y -= lineH;
                continue;
            }
            const FontGlyph* g = findGlyph(cp);
            if (!g) continue;
            const f64 dx = x + 0.5 * g->advance;
            for (u32 ci : g->contourIndices) {
                const auto& ctr = font.contours[ci];
                if (ctr.size() < 2) continue;
                const u32 baseV  = static_cast<u32>(outCage.vertices.size());
                const u32 baseS  = static_cast<u32>(outCage.segments.size());
                const u32 seqIdx = static_cast<u32>(outCage.sequences.size());
                SplineSequence seq{};
                seq.id     = "q" + std::to_string(seqIdx);
                seq.closed = true;
                seq.first  = baseV;
                for (size_t k = 0; k < ctr.size(); ++k) {
                    const Vec3d p{(ctr[k].point.x + dx) * scale,
                                  (ctr[k].point.y + y) * scale,
                                  ctr[k].point.z * scale};
                    outCage.vertices.push_back({"v" + std::to_string(baseV + k), p});
                }
                for (size_t k = 0; k < ctr.size(); ++k) {
                    const u32 a = baseV + static_cast<u32>(k);
                    const u32 b = baseV + static_cast<u32>((k + 1) % ctr.size());
                    SplineSegment s{};
                    s.id       = "e" + std::to_string(baseS + k);
                    s.a        = a;
                    s.b        = b;
                    s.ha       = ctr[k].ha * scale;
                    s.hb       = ctr[k].hb * scale;
                    s.sequence = seq.id;
                    if (ctr[k].soft) { s.hasSoft = true; s.soft = true; }
                    seq.segments.push_back(static_cast<u32>(outCage.segments.size()));
                    outCage.segments.push_back(std::move(s));
                }
                outCage.sequences.push_back(std::move(seq));
            }
            x += g->advance;
        }
        outCage.nextId = static_cast<u32>(outCage.vertices.size() + outCage.segments.size() + 1);
        if (outCage.vertices.empty()) {
            const f64 h = std::max(desc.textHeight, 1e-4);
            outCage = spline_edit::makeSquareSpline(h * 0.5, h, 0.0, 2);
            for (auto& v : outCage.vertices) v.pos = v.pos + Vec3d{h * 0.25, h * 0.5, 0.0};
        } else {
            // Shift Text spline so its exact cubic bounding-box bottom-left corner is at (0, 0, 0) -> text lies in X+ Y+ (world X+ Z+)!
            f64 minX = 1e30, minY = 1e30;
            for (const auto& s : outCage.segments) {
                const Vec3d p0 = outCage.vertices[s.a].pos;
                const Vec3d p3 = outCage.vertices[s.b].pos;
                const Vec3d p1 = p0 + s.ha;
                const Vec3d p2 = p3 + s.hb;
                auto evalAxis = [&](int axis, f64 t) -> f64 {
                    const f64 u = 1.0 - t;
                    const f64 a = axis == 0 ? p0.x : p0.y;
                    const f64 b = axis == 0 ? p1.x : p1.y;
                    const f64 c = axis == 0 ? p2.x : p2.y;
                    const f64 e = axis == 0 ? p3.x : p3.y;
                    return u * u * u * a + 3.0 * u * u * t * b + 3.0 * u * t * t * c + t * t * t * e;
                };
                for (int axis = 0; axis < 2; ++axis) {
                    const f64 a = axis == 0 ? p0.x : p0.y;
                    const f64 b = axis == 0 ? p1.x : p1.y;
                    const f64 c = axis == 0 ? p2.x : p2.y;
                    const f64 e = axis == 0 ? p3.x : p3.y;
                    const f64 A = -a + 3.0 * b - 3.0 * c + e;
                    const f64 B = 2.0 * (a - 2.0 * b + c);
                    const f64 C = b - a;
                    f64 ts[4] = {0.0, 1.0, -1.0, -1.0};
                    int nt = 2;
                    if (std::abs(A) < 1e-15) {
                        if (std::abs(B) > 1e-15) ts[nt++] = -C / B;
                    } else {
                        const f64 D = B * B - 4.0 * A * C;
                        if (D >= 0.0) {
                            const f64 sq = std::sqrt(D);
                            ts[nt++] = (-B - sq) / (2.0 * A);
                            ts[nt++] = (-B + sq) / (2.0 * A);
                        }
                    }
                    for (int k = 0; k < nt; ++k) {
                        if (ts[k] >= 0.0 && ts[k] <= 1.0) {
                            const f64 val = evalAxis(axis, ts[k]);
                            if (axis == 0) minX = std::min(minX, val);
                            else           minY = std::min(minY, val);
                        }
                    }
                }
            }
            if (minX < 1e29 && minY < 1e29) {
                for (auto& v : outCage.vertices) {
                    v.pos.x -= minX;
                    v.pos.y -= minY;
                }
            }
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
    const bool isHardware = (d.shape == SplineShapeType::Nut || d.shape == SplineShapeType::Washer || d.shape == SplineShapeType::Bolt);
    d.approxAngleDeg = isHardware ? 20.0 : 10.0;
    if (d.shape == SplineShapeType::Washer) d.hardwareType = "DIN 125";
    if (d.shape == SplineShapeType::Bolt)   d.hardwareType = "DIN 912";
    auto setMm = [&](f64& field, ExactMmEntry& exact, f64 mm) {
        field = mm * mmToSceneScale;
        exact.record(mm, field);
    };
    setMm(d.sizeX,         d.exactSizeX,         100.0);
    setMm(d.sizeY,         d.exactSizeY,         100.0);
    setMm(d.sizeZ,         d.exactSizeZ,         100.0);
    setMm(d.diameter,      d.exactDiameter,      100.0);
    setMm(d.outerDiameter, d.exactOuterDiameter, 100.0);
    setMm(d.innerDiameter, d.exactInnerDiameter,  50.0);
    setMm(d.height,        d.exactHeight,        100.0);
    setMm(d.totalHeight,   d.exactTotalHeight,   200.0);
    setMm(d.boltLength,    d.exactBoltLength,     20.0);

    if (auto v = blob.findNumberParam("size x"))              setMm(d.sizeX, d.exactSizeX, *v);
    if (auto v = blob.findNumberParam("size y"))              setMm(d.sizeY, d.exactSizeY, *v);
    if (auto v = blob.findNumberParam("size z"))              setMm(d.sizeZ, d.exactSizeZ, *v);
    if (auto v = blob.findNumberParam("diameter"))            setMm(d.diameter, d.exactDiameter, *v);
    if (auto v = blob.findNumberParam("outer diameter"))      setMm(d.outerDiameter, d.exactOuterDiameter, *v);
    if (auto v = blob.findNumberParam("inner diameter"))      setMm(d.innerDiameter, d.exactInnerDiameter, *v);
    const bool hasCylH = blob.findNumberParam("height").has_value() || blob.findNumberParam("cylinder height").has_value();
    const bool hasTotH = blob.findNumberParam("total height").has_value();
    if (auto v = blob.findNumberParam("height"))              setMm(d.height, d.exactHeight, *v);
    if (auto v = blob.findNumberParam("cylinder height"))     setMm(d.height, d.exactHeight, *v);
    if (auto v = blob.findNumberParam("total height"))        setMm(d.totalHeight, d.exactTotalHeight, *v);
    if (d.shape == SplineShapeType::Capsule) {
        if (hasTotH && !hasCylH) {
            const f64 hMm = std::max(0.0, d.exactTotalHeight.resolve(d.totalHeight, 1.0 / std::max(mmToSceneScale, 1e-12)) - d.exactDiameter.resolve(d.diameter, 1.0 / std::max(mmToSceneScale, 1e-12)));
            setMm(d.height, d.exactHeight, hMm);
        } else {
            const f64 tMm = d.exactHeight.resolve(d.height, 1.0 / std::max(mmToSceneScale, 1e-12)) + d.exactDiameter.resolve(d.diameter, 1.0 / std::max(mmToSceneScale, 1e-12));
            setMm(d.totalHeight, d.exactTotalHeight, tMm);
        }
    }
    if (auto v = blob.findNumberParam("length"))              setMm(d.boltLength, d.exactBoltLength, *v);
    if (auto v = blob.findNumberParam("angle approximation")) d.approxAngleDeg = std::clamp(*v, 3.0, 60.0);
    if (auto s = blob.findStringParam("type"))                d.hardwareType = *s;
    if (auto s = blob.findStringParam("size"))                d.hardwareSize = *s;
    return d;
}

ParamSplineDesc paramSplineFromSplineBlob(const SplineAuthoringBlob& blob, f64 mmToSceneScale) {
    ParamSplineDesc d{};
    d.shape          = blob.type;
    d.unitScale      = mmToSceneScale;
    d.approxAngleDeg = 10.0;
    auto setMm = [&](f64& field, ExactMmEntry& exact, f64 mm) {
        field = mm * mmToSceneScale;
        exact.record(mm, field);
    };
    setMm(d.side1,         d.exactSide1,         100.0);
    setMm(d.side2,         d.exactSide2,         100.0);
    setMm(d.diameter,      d.exactDiameter,      100.0);
    setMm(d.textHeight,    d.exactTextHeight,    100.0);
    setMm(d.startDiameter, d.exactStartDiameter,  20.0);
    setMm(d.endDiameter,   d.exactEndDiameter,    20.0);
    setMm(d.pitch,         d.exactPitch,          10.0);
    setMm(d.boreDiameter,  d.exactBoreDiameter,    5.0);

    if (auto v = blob.findNumberParam("side 1"))              setMm(d.side1, d.exactSide1, *v);
    if (auto v = blob.findNumberParam("side 2"))              setMm(d.side2, d.exactSide2, *v);
    if (auto v = blob.findNumberParam("diameter"))            setMm(d.diameter, d.exactDiameter, *v);
    if (auto v = blob.findNumberParam("faces"))               d.faces = static_cast<u32>(std::clamp(std::lround(*v), 3l, 64l));
    if (auto s = blob.findStringParam("text"))                d.text = *s;
    if (auto v = blob.findNumberParam("text height"))         setMm(d.textHeight, d.exactTextHeight, *v);
    else if (auto v2 = blob.findNumberParam("height"))        setMm(d.textHeight, d.exactTextHeight, *v2);
    if (auto v = blob.findNumberParam("start diameter"))      setMm(d.startDiameter, d.exactStartDiameter, *v);
    if (auto v = blob.findNumberParam("end diameter"))        setMm(d.endDiameter, d.exactEndDiameter, *v);
    if (auto v = blob.findNumberParam("pitch"))               setMm(d.pitch, d.exactPitch, *v);
    if (auto v = blob.findNumberParam("turns"))               d.turns = *v;
    if (auto v = blob.findNumberParam("teeth"))               d.teeth = static_cast<u32>(std::clamp(std::lround(*v), 4l, 200l));
    if (auto v = blob.findNumberParam("module"))              d.moduleMm = *v;
    if (auto v = blob.findNumberParam("bore diameter"))       setMm(d.boreDiameter, d.exactBoreDiameter, *v);
    if (auto s = blob.findStringParam("profile"))             d.pulleyProfile = *s;
    if (auto v = blob.findNumberParam("angle approximation")) d.approxAngleDeg = std::clamp(*v, 3.0, 60.0);
    return d;
}

SplineAuthoringBlob paramSolidToSplineBlob(const ParamSolidDesc& desc, f64 sceneToMmScale) {
    SplineAuthoringBlob b{};
    b.type = desc.shape;
    switch (desc.shape) {
    case SplineShapeType::Cube:
        b.params.push_back({"size x", desc.exactSizeX.resolve(desc.sizeX, sceneToMmScale)});
        b.params.push_back({"size y", desc.exactSizeY.resolve(desc.sizeY, sceneToMmScale)});
        b.params.push_back({"size z", desc.exactSizeZ.resolve(desc.sizeZ, sceneToMmScale)});
        break;
    case SplineShapeType::Cylinder:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"height", desc.exactHeight.resolve(desc.height, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Tube:
        b.params.push_back({"outer diameter", desc.exactOuterDiameter.resolve(desc.outerDiameter, sceneToMmScale)});
        b.params.push_back({"inner diameter", desc.exactInnerDiameter.resolve(desc.innerDiameter, sceneToMmScale)});
        b.params.push_back({"height", desc.exactHeight.resolve(desc.height, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Sphere:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Capsule:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"cylinder height", desc.exactHeight.resolve(desc.height, sceneToMmScale)});
        b.params.push_back({"total height", desc.exactTotalHeight.resolve(desc.totalHeight, sceneToMmScale)});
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
        b.params.push_back({"length", desc.exactBoltLength.resolve(desc.boltLength, sceneToMmScale)});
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
        b.params.push_back({"side 1", desc.exactSide1.resolve(desc.side1, sceneToMmScale)});
        b.params.push_back({"side 2", desc.exactSide2.resolve(desc.side2, sceneToMmScale)});
        break;
    case SplineShapeType::Circle:
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Polyhedron:
        b.params.push_back({"faces", static_cast<f64>(desc.faces)});
        b.params.push_back({"diameter", desc.exactDiameter.resolve(desc.diameter, sceneToMmScale)});
        break;
    case SplineShapeType::Text:
        b.params.push_back({"text", desc.text});
        b.params.push_back({"text height", desc.exactTextHeight.resolve(desc.textHeight, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Helix:
        b.params.push_back({"start diameter", desc.exactStartDiameter.resolve(desc.startDiameter, sceneToMmScale)});
        b.params.push_back({"end diameter", desc.exactEndDiameter.resolve(desc.endDiameter, sceneToMmScale)});
        b.params.push_back({"pitch", desc.exactPitch.resolve(desc.pitch, sceneToMmScale)});
        b.params.push_back({"turns", desc.turns});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Gear:
        b.params.push_back({"teeth", static_cast<f64>(desc.teeth)});
        b.params.push_back({"module", desc.moduleMm});
        b.params.push_back({"bore diameter", desc.exactBoreDiameter.resolve(desc.boreDiameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    case SplineShapeType::Pulley:
        b.params.push_back({"profile", desc.pulleyProfile});
        b.params.push_back({"teeth", static_cast<f64>(desc.teeth)});
        b.params.push_back({"bore diameter", desc.exactBoreDiameter.resolve(desc.boreDiameter, sceneToMmScale)});
        b.params.push_back({"angle approximation", desc.approxAngleDeg});
        break;
    default: break;
    }
    return b;
}

std::vector<std::string> hardwareTypesForShape(SplineShapeType shape) {
    if (shape == SplineShapeType::Nut) {
        return {"regular", "flange", "self-locking", "high", "T-slot slide", "rivet nut", "rivet nut CSK"};
    }
    if (shape == SplineShapeType::Washer) {
        return {"DIN 125", "DIN 9021", "DIN 6797J", "DIN 127A"};
    }
    if (shape == SplineShapeType::Bolt) {
        return {"ISO 7380-1", "DIN 7985 H", "DIN 6921", "DIN 933", "DIN 965 H", "DIN 7991", "DIN 912", "DIN 7982 C-H"};
    }
    return {};
}

std::vector<std::string> hardwareSizesForType(SplineShapeType shape, std::string_view type) {
    if (shape == SplineShapeType::Nut) {
        if (type == "flange")        return {"M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "self-locking")  return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"};
        if (type == "high")          return {"M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"};
        if (type == "T-slot slide")  return {"5/M3", "5/M4", "6/M3", "6/M4", "6/M5", "8/M3", "8/M4", "8/M5", "8/M6", "10/M4", "10/M5", "10/M6", "10/M8"};
        if (type == "rivet nut")     return {"M3", "M4", "M5", "M6", "M8", "M10", "M12"};
        if (type == "rivet nut CSK") return {"M3", "M4", "M5", "M6", "M8", "M10", "M12"};
        return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"};
    }
    if (shape == SplineShapeType::Washer) {
        if (type == "DIN 9021")  return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "DIN 6797J") return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "DIN 127A")  return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20", "M24"}; // DIN 125
    }
    if (shape == SplineShapeType::Bolt) {
        if (type == "ISO 7380-1")   return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12"};
        if (type == "DIN 7985 H")   return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10"};
        if (type == "DIN 6921")     return {"M4", "M5", "M6", "M8", "M10", "M12", "M16"};
        if (type == "DIN 933")      return {"M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"};
        if (type == "DIN 965 H")    return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10"};
        if (type == "DIN 7991")     return {"M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16"};
        if (type == "DIN 7982 C-H") return {"ST2.2", "ST2.9", "ST3.5", "ST4.2", "ST4.8", "ST5.5", "ST6.3"};
        return {"M2", "M2.5", "M3", "M4", "M5", "M6", "M8", "M10", "M12", "M16", "M20"}; // DIN 912
    }
    return {};
}

std::vector<f64> boltLengthsMmForTypeSize(std::string_view type, std::string_view size) {
    if (type == "ISO 7380-1") {
        if (size == "M2")   return {3,4,5,6,8,10,12};
        if (size == "M2.5") return {4,5,6,8,10,12,16};
        if (size == "M3")   return {4,5,6,8,10,12,16,20,25,30,35,40};
        if (size == "M4")   return {5,6,8,10,12,14,16,20,22,25,30,35,40,45,50};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,70,75};
        if (size == "M6")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,70,80,90};
        if (size == "M8")   return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M10")  return {12,14,16,18,20,25,30,35,40,45,50,55,60,65,70,75,80,85,90};
        if (size == "M12")  return {16,20,25,30,35,40,45,50,55,60,70,90};
        return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,70,80,90};
    }
    if (type == "DIN 7985 H") {
        if (size == "M2")   return {3,4,5,6,8,10,12,16,20};
        if (size == "M2.5") return {4,5,6,8,10,12,16,20,25};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60};
        if (size == "M4")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,32,35,38,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M6")   return {6,8,10,12,14,16,18,20,22,25,28,30,32,35,40,45,50,55,60,65,70,75,80,85,90,95,100};
        if (size == "M8")   return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80};
        if (size == "M10")  return {16,20,25,30,35,40,45,50,60,70,80};
        return {6,8,10,12,14,16,18,20,22,25,28,30,32,35,40,45,50,55,60,65,70,75,80,85,90,95,100};
    }
    if (type == "DIN 6921") {
        if (size == "M4")  return {8,10,12,16,20,25};
        if (size == "M5")  return {10,12,16,20,25,30};
        if (size == "M6")  return {12,16,20,25,30,35,40,45,50,55,60};
        if (size == "M8")  return {10,12,16,20,25,30,35,40,45,50,55,60,65,70,75};
        if (size == "M10") return {16,20,25,30,35,40,45,50,55,60,65,70,110};
        if (size == "M12") return {20,25,30,35,40,45,50,55,60,70,80,90,100,120,200};
        if (size == "M16") return {30,35,40,50,55,60,70,80,90,100,110,130,200};
        return {12,16,20,25,30,35,40,45,50,55,60};
    }
    if (type == "DIN 933") {
        if (size == "M3")  return {4,5,6,8,10,12,16,18,20,22,25,30,35,40,45,50};
        if (size == "M4")  return {6,8,10,12,16,18,20,22,25,30,35,40,45,50,55,60,65,70};
        if (size == "M5")  return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,80,90,100};
        if (size == "M6")  return {8,10,12,14,16,18,20,22,25,27,30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150};
        if (size == "M8")  return {10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150,160,180,200};
        if (size == "M10") return {12,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,120,130,140,150,160,170,180,200};
        if (size == "M12") return {16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,120,130,140,150,160,180,200,220,240,260,280,300};
        if (size == "M16") return {20,25,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,120,130,140,150,160,180,190,200,220,240,260,280,300};
        if (size == "M20") return {30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150,160,180,200};
        return {8,10,12,14,16,18,20,22,25,27,30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150};
    }
    if (type == "DIN 965 H") {
        if (size == "M2")   return {3,4,5,6,8,10,12,16};
        if (size == "M2.5") return {4,5,6,8,10,12,16,20};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,60};
        if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,70,80,90,100,105};
        if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M6")   return {8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
        if (size == "M8")   return {10,12,14,16,18,20,25,30,35,40,45,50,55,60,65,70,80,90,100};
        if (size == "M10")  return {16,20,25,30,35,40,45,50,60,70,80};
        return {8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,100};
    }
    if (type == "DIN 7991") {
        if (size == "M2.5") return {4,5,6,8,10,12,16};
        if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,25,30,35,40,45,50,60,80};
        if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,70};
        if (size == "M5")   return {6,7,8,10,11,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,70,75,80,90,100,105};
        if (size == "M6")   return {6,8,10,11,12,13,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,95,100,110,120,125};
        if (size == "M8")   return {8,10,11,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,130,140,150};
        if (size == "M10")  return {12,16,18,20,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,130,135,140,150,160,180,190,200,250};
        if (size == "M12")  return {13,16,20,25,30,35,40,45,50,55,60,65,70,75,80,85,90,100,110,115,120,130,135,140,150,160,170,180,190,200,210};
        if (size == "M16")  return {25,30,35,40,45,50,55,60,70,80,90,100,120};
        return {6,8,10,11,12,13,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,90,95,100,110,120,125};
    }
    if (type == "DIN 7982 C-H") {
        if (size == "ST2.2") return {4.5,6.5,9.5,13,16,19};
        if (size == "ST2.9") return {6.5,9.5,13,16,19,22,25,32,38};
        if (size == "ST3.5") return {6.5,9.5,13,16,19,22,25,32,38,45,50,60,70};
        if (size == "ST4.2") return {9.5,13,16,19,22,25,32,38,45,50,55,60,70,90};
        if (size == "ST4.8") return {9.5,13,16,19,22,25,32,38,45,50,55,60,70,80,90,100,110,120};
        if (size == "ST5.5") return {13,16,19,22,25,32,38,45,50,55,60,70,80,90,100,110,120};
        if (size == "ST6.3") return {13,16,19,22,25,32,38,45,50,60,70,80,90,100,110,120};
        return {9.5,13,16,19,22,25,32,38,45,50,55,60,70,90};
    }
    // DIN 912 (default)
    if (size == "M2")   return {3,4,5,6,8,10,12,14,16,20};
    if (size == "M2.5") return {4,5,6,8,10,12,14,16,18,20,25};
    if (size == "M3")   return {4,5,6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,60,70};
    if (size == "M4")   return {5,6,8,10,12,14,16,18,20,22,25,28,30,35,40,45,50,55,60,65,70,80,90,100};
    if (size == "M5")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,130,140,150,160,170,180,200};
    if (size == "M6")   return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,125,130,140,145,150,160,165,170,175,180,200};
    if (size == "M8")   return {8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,115,120,125,130,140,145,150,155,160,165,170,180,185,190,200,220};
    if (size == "M10")  return {10,12,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,120,125,130,140,150,160,170,180,190,195,200,210,220,230,240,260,265,280,300};
    if (size == "M12")  return {16,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,115,120,130,135,140,150,160,170,180,190,200,210,220,230,240,260,280,300};
    if (size == "M16")  return {20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,105,110,120,130,140,150,160,170,180,190,195,200,210,220,230,240,250,260,280,300,340};
    if (size == "M20")  return {30,35,40,45,50,55,60,65,70,75,80,90,100,110,120,130,140,150,160,180,200};
    return {6,8,10,12,14,16,18,20,22,25,30,35,40,45,50,55,60,65,70,75,80,85,90,95,100,110,120,125,130,140,145,150,160,165,170,175,180,200};
}

void clampHardwareToCatalogue(ParamSolidDesc& desc) {
    if (desc.shape != SplineShapeType::Nut &&
        desc.shape != SplineShapeType::Washer &&
        desc.shape != SplineShapeType::Bolt) {
        return;
    }
    const auto types = hardwareTypesForShape(desc.shape);
    if (!types.empty() && std::find(types.begin(), types.end(), desc.hardwareType) == types.end()) {
        desc.hardwareType = (desc.shape == SplineShapeType::Bolt) ? "DIN 912" : types.front();
    }
    const auto sizes = hardwareSizesForType(desc.shape, desc.hardwareType);
    if (!sizes.empty() && std::find(sizes.begin(), sizes.end(), desc.hardwareSize) == sizes.end()) {
        if (std::find(sizes.begin(), sizes.end(), "M6") != sizes.end()) desc.hardwareSize = "M6";
        else if (std::find(sizes.begin(), sizes.end(), "8/M6") != sizes.end()) desc.hardwareSize = "8/M6";
        else desc.hardwareSize = sizes.front();
    }
    if (desc.shape == SplineShapeType::Bolt) {
        const auto lens = boltLengthsMmForTypeSize(desc.hardwareType, desc.hardwareSize);
        if (!lens.empty()) {
            const f64 scToMm = (desc.unitScale > 1e-12) ? (1.0 / desc.unitScale) : 1000.0;
            const f64 curMm = desc.exactBoltLength.resolve(desc.boltLength, scToMm);
            f64 best = lens.front();
            f64 bestDiff = std::abs(best - (curMm > 0.0 ? curMm : 20.0));
            for (f64 l : lens) {
                const f64 diff = std::abs(l - (curMm > 0.0 ? curMm : 20.0));
                if (diff < bestDiff) { bestDiff = diff; best = l; }
            }
            desc.boltLength = best * desc.unitScale;
            desc.exactBoltLength.record(best, desc.boltLength);
        }
    }
}

std::string hardwareAutoName(const ParamSolidDesc& desc) {
    if (desc.shape == SplineShapeType::Nut || desc.shape == SplineShapeType::Washer) {
        return desc.hardwareType + " " + desc.hardwareSize;
    }
    if (desc.shape == SplineShapeType::Bolt) {
        const f64 scToMm = (desc.unitScale > 1e-12) ? (1.0 / desc.unitScale) : 1000.0;
        const f64 lenMm = desc.exactBoltLength.resolve(desc.boltLength, scToMm);
        char buf[32];
        if (std::abs(lenMm - std::round(lenMm)) < 1e-6) {
            std::snprintf(buf, sizeof(buf), "%.0f", std::round(lenMm));
        } else {
            std::snprintf(buf, sizeof(buf), "%.1f", lenMm);
        }
        return desc.hardwareType + " " + desc.hardwareSize + "*" + buf;
    }
    return {};
}

} // namespace frame::parametric

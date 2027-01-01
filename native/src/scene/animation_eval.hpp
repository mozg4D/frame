#pragma once

#include "core/types.hpp"

#include <array>
#include <cstdint>

namespace frame::anim {

enum class KeyMode : u8 {
    Hard = 0, // Linear segment endpoint (zero tangent)
    Soft = 1, // Cubic Bezier endpoint (auto or explicit handles)
    Step = 2, // Hold left key value until next key
};

enum class TrackKind : u8 {
    Number   = 0,
    Integer  = 1,
    Discrete = 2,
};

// 64-byte POD layout (8-byte aligned) matching flat WASM ABI buffers directly.
struct AxisKey {
    f64 frame;       // Offset 0
    f64 value;       // Offset 8
    f64 tout;        // Offset 16 (non-negative relative dt for outgoing handle when hasTout != 0)
    f64 hout;        // Offset 24 (relative dv for outgoing handle when hasHout != 0)
    f64 tin;         // Offset 32 (non-negative relative dt for incoming handle when hasTin != 0)
    f64 hin;         // Offset 40 (relative dv for incoming handle when hasHin != 0)
    u8  mode;        // Offset 48 (KeyMode: 0=Hard, 1=Soft, 2=Step)
    u8  autoTangent; // Offset 49 (1 = Fritsch-Butland auto slope, 0 = explicit/secant)
    u8  hasTout;     // Offset 50
    u8  hasHout;     // Offset 51
    u8  hasTin;      // Offset 52
    u8  hasHin;      // Offset 53
    u8  pad0;        // Offset 54
    u8  pad1;        // Offset 55
    u64 reserved;    // Offset 56 (total 64 bytes)
};
static_assert(sizeof(AxisKey) == 64, "Anim AxisKey ABI layout must be 64 bytes");

// A Curves handle is a signed frame delta and a value delta. Drag coupling
// uses display pixels, while interpolation is always stored in authored units.
struct Handle {
    f64 time = 0.0;
    f64 value = 0.0;
    bool operator==(const Handle&) const = default;
};
enum class CurveOp : u8 { Read, Drag, Equal, Hard, Soft };
struct CurveChange {
    CurveOp op = CurveOp::Read;
    int side = 0; // -1 incoming, +1 outgoing, 0 key
    bool independent = false;
    Handle target{};
    f64 pixelsPerFrame = 1.0;
    f64 pixelsPerValue = 1.0;
};
struct CurveHandles {
    Handle in{}, out{};
    KeyMode mode = KeyMode::Hard;
    bool automatic = false;
};
bool curveHandles(const AxisKey* keys, u32 count, u32 index, const CurveChange& change, CurveHandles& result);

// Overflow-safe Fritsch-Butland weighted harmonic auto slope at interior key (fCur, vCur).
f64 autoSlopeFritschButland(f64 fPrev, f64 vPrev, f64 fCur, f64 vCur, f64 fNext, f64 vNext);

// Overflow-safe Fritsch-Butland handle deltas (inDt <= 0, inDv, outDt >= 0, outDv) for AnimationTrack.
void autoTangentsFritschButland(f64 fPrev, f64 vPrev, f64 fCur, f64 vCur, f64 fNext, f64 vNext,
                                bool hasPrev, bool hasNext,
                                f64& outInDt, f64& outInDv, f64& outOutDt, f64& outOutDv);

// Centered secant slope fallback when a soft key is non-auto and lacks explicit hout/hin.
f64 keySecantSlope(const AxisKey* keys, u32 count, u32 idx);

// Computes the 8 cubic Bezier control coordinates [fa, va, x1, y1, x2, y2, fb, vb] for segment [segIdx, segIdx+1].
// Applies proportional handle clamping whenever da + db > span.
bool segmentControl(const AxisKey* keys, u32 count, u32 segIdx, f64 out8[8], f64* unitTimes = nullptr);

// Monotone time coordinates stay normalized so small handles are not
// swallowed when an authored segment sits at a large absolute frame.
struct SegmentHull {
    KeyMode mode = KeyMode::Hard;
    f64 first = 0, last = 0;
    f64 t1 = 0, t2 = 1;
    std::array<f64, 4> values{};
};
SegmentHull segmentHull(const AxisKey* keys, u32 count, u32 index, TrackKind kind);

// Parameters of interior extrema, shared by curve fitting and motion paths.
u32 cubicExtrema(const std::array<f64, 4>& values, f64 (&roots)[2]) noexcept;

// Extend a Time Fit range with finite keys and interior cubic extrema.
// A selected-key subset or a discrete readout has no interpolated segments.
void extendAxisValueBounds(const AxisKey* keys, u32 count, bool keysOnly, f64& lo, f64& hi);

// Fraction of a frame interval, including endpoints of opposite sign near DBL_MAX.
f64 segmentFraction(f64 first, f64 last, f64 frame);

// Unit-interval Newton-Raphson + bisection solver for monotone cubic x(u) = targetF, u in [0, 1].
f64 solveBezierTime(f64 x0, f64 x1, f64 x2, f64 x3, f64 targetF);

// Exact de Casteljau cubic scalar evaluation using std::lerp.
f64 evalCubicScalar(f64 y0, f64 y1, f64 y2, f64 y3, f64 u);

// Evaluates a single cubic/linear/step segment directly in unit time [0, 1] (overflow-safe across full f64 range).
f64 evalCubicSegment(f64 f0, f64 v0, KeyMode mode0, f64 outDt0, f64 outDv0,
                     f64 f1, f64 v1, KeyMode mode1, f64 inDt1, f64 inDv1,
                     f64 targetF);

// Evaluates a sorted 1D axis track at `frame`, applying discrete/integer/min/max semantics.
f64 evalTrackAxis(const AxisKey* keys,
                  u32 count,
                  TrackKind kind,
                  f64 minVal,
                  f64 maxVal,
                  f64 baseVal,
                  f64 frame);

// Batch evaluation for Curves editor plotting & Motion Path sampling (1 WASM call per curve).
void evalTrackAxisBatch(const AxisKey* keys,
                        u32 count,
                        TrackKind kind,
                        f64 minVal,
                        f64 maxVal,
                        f64 baseVal,
                        const f64* frames,
                        u32 frameCount,
                        f64* outValues);

} // namespace frame::anim

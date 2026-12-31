#include "geometry/belt_routing.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

namespace frame::belt_routing {

namespace {

f64 norm(const Vec3d& v) {
    return std::hypot(v.x, v.y, v.z);
}

Vec3d unit(const Vec3d& v, f64 len) {
    return {v.x / len, v.y / len, v.z / len};
}

f64 twistRadians(f64 degrees) {
    return std::remainder(degrees, 360.0) * (kPiD / 180.0);
}

inline bool isFiniteVec3(const Vec3d& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

Vec3d safeNormalize(const Vec3d& v, const Vec3d& fallback) {
    const f64 len = norm(v);
    return len > 0.0 && std::isfinite(len) ? unit(v, len) : fallback;
}

Vec3d anyPerp(const Vec3d& n) {
    const Vec3d ref = (std::abs(n.y) < 0.9) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{1.0, 0.0, 0.0};
    return safeNormalize(cross(n, ref), Vec3d{1.0, 0.0, 0.0});
}

// Rotates vector `v` around unit `axis` by `rad` (Rodrigues).
Vec3d rotateAroundAxis(const Vec3d& v, const Vec3d& axis, f64 rad) {
    const f64 c = std::cos(rad);
    const f64 s = std::sin(rad);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0 - c));
}

// Point-to-circle tangent: ray leaves P0 and arrives tangentially on circle (C, n, r, wrapSign).
bool pointToCircleTangent(const Vec3d& p0, const Vec3d& c, const Vec3d& n, f64 r, i32 wrapSign,
                          Vec3d& outRadial, Vec3d& outPoint, std::string& err) {
    const Vec3d d = c - p0;
    const Vec3d dxy = d - n * dot(d, n);
    const f64 L = norm(dxy);
    if (!std::isfinite(L) || L <= r) {
        err = "Start attachment lies inside or on the first roller pitch circle";
        return false;
    }
    const Vec3d u = unit(dxy, L);
    const Vec3d v = cross(n, u);
    const f64 cosPhi = std::clamp(-r / L, -1.0, 1.0);
    const f64 sinMag = std::sqrt(std::max(0.0, 1.0 - cosPhi * cosPhi));
    const f64 sinPhi = -static_cast<f64>(wrapSign) * sinMag;
    outRadial = safeNormalize(u * cosPhi + v * sinPhi, u);
    outPoint = c + outRadial * r;
    return true;
}

// Circle-to-point tangent: ray leaves circle (C, n, r, wrapSign) tangentially and arrives at P1.
bool circleToPointTangent(const Vec3d& c, const Vec3d& n, f64 r, i32 wrapSign, const Vec3d& p1,
                          Vec3d& outRadial, Vec3d& outPoint, std::string& err) {
    const Vec3d d = p1 - c;
    const Vec3d dxy = d - n * dot(d, n);
    const f64 L = norm(dxy);
    if (!std::isfinite(L) || L <= r) {
        err = "End attachment lies inside or on the last roller pitch circle";
        return false;
    }
    const Vec3d u = unit(dxy, L);
    const Vec3d v = cross(n, u);
    const f64 cosPhi = std::clamp(r / L, -1.0, 1.0);
    const f64 sinMag = std::sqrt(std::max(0.0, 1.0 - cosPhi * cosPhi));
    const f64 sinPhi = -static_cast<f64>(wrapSign) * sinMag;
    outRadial = safeNormalize(u * cosPhi + v * sinPhi, u);
    outPoint = c + outRadial * r;
    return true;
}

// Circle-to-circle common tangent (supports parallel, antiparallel, and skew 3D roller axes).
bool circleToCircleTangent(const Vec3d& cA, const Vec3d& nA, f64 rA, i32 sA,
                           const Vec3d& cB, const Vec3d& nB, f64 rB, i32 sB,
                           Vec3d& outRadA, Vec3d& outPtA,
                           Vec3d& outRadB, Vec3d& outPtB,
                           bool& outCrossed, std::string& err) {
    const f64 axisDot = dot(nA, nB);
    if (std::abs(axisDot) >= 1.0 - 1e-6) {
        // Parallel or antiparallel axes: exact closed-form solution.
        const i32 sBRel = (axisDot >= 0.0) ? sB : -sB;
        outCrossed = (sA != sBRel);
        const Vec3d d = cB - cA;
        const Vec3d dxy = d - nA * dot(d, nA);
        const f64 L = norm(dxy);
        const f64 rDelta = rA - static_cast<f64>(sA * sBRel) * rB;
        if (!std::isfinite(L) || L <= std::abs(rDelta)) {
            err = "Adjacent rollers overlap or are concentric in belt plane; common tangent does not exist";
            return false;
        }
        const Vec3d u = unit(dxy, L);
        const Vec3d v = cross(nA, u);
        const f64 cosPhi = std::clamp(rDelta / L, -1.0, 1.0);
        const f64 sinMag = std::sqrt(std::max(0.0, 1.0 - cosPhi * cosPhi));
        const f64 sinPhi = -static_cast<f64>(sA) * sinMag;
        outRadA = safeNormalize(u * cosPhi + v * sinPhi, u);
        outRadB = (sA == sBRel) ? outRadA : (-outRadA);
        // Project outRadB perpendicular to nB for exactness
        outRadB = safeNormalize(outRadB - nB * dot(outRadB, nB), outRadB);
        outPtA = cA + outRadA * rA;
        outPtB = cB + outRadB * rB;
        return true;
    }

    // Skew 3D axes: alternating exact point-to-circle refinement with multi-seed initialization
    // so valid 3D tangents still converge when cB projects inside rA's pitch circle.
    outCrossed = (sA != sB);
    const Vec3d uB = anyPerp(nB);
    const Vec3d vB = cross(nB, uB);
    std::vector<Vec3d> seeds;
    seeds.reserve(6);
    seeds.push_back(cB);
    {
        Vec3d initRadB{}, initPtB{};
        std::string initErr;
        if (pointToCircleTangent(cA, cB, nB, rB, sB, initRadB, initPtB, initErr)) {
            seeds.push_back(initPtB);
        }
    }
    seeds.push_back(cB + uB * rB);
    seeds.push_back(cB - uB * rB);
    seeds.push_back(cB + vB * rB);
    seeds.push_back(cB - vB * rB);

    std::string lastErr;
    for (const Vec3d& seedB : seeds) {
        Vec3d pA = cA;
        Vec3d pB = seedB;
        Vec3d radA{}, radB{};
        bool ok = true;
        for (int iter = 0; iter < 48; ++iter) {
            const Vec3d prevA = pA;
            const Vec3d prevB = pB;
            if (!circleToPointTangent(cA, nA, rA, sA, pB, radA, pA, lastErr)) { ok = false; break; }
            if (!pointToCircleTangent(pA, cB, nB, rB, sB, radB, pB, lastErr)) { ok = false; break; }
            if (iter > 0 && length(pA - prevA) <= 1e-12 && length(pB - prevB) <= 1e-12) break;
        }
        if (!ok) continue;
        const Vec3d span = pB - pA;
        const f64 spanLen = norm(span);
        if (!(spanLen > 0.0) || !std::isfinite(spanLen)) continue;
        const Vec3d dir = unit(span, spanLen);
        if (std::abs(dot(dir, radA)) <= 1e-5 && std::abs(dot(dir, radB)) <= 1e-5) {
            outRadA = radA;
            outPtA  = pA;
            outRadB = radB;
            outPtB  = pB;
            return true;
        }
    }
    err = lastErr.empty() ? "Adjacent skew rollers have no common tangent" : lastErr;
    return false;
}

f64 computeWrapRad(const Vec3d& n, i32 wrapSign, const Vec3d& eIn, const Vec3d& eOut) {
    const Vec3d a = safeNormalize(eIn - n * dot(eIn, n), eIn);
    const Vec3d b = safeNormalize(eOut - n * dot(eOut, n), eOut);
    if (length(b - a) <= 1e-9) return 0.0;
    const f64 s = dot(n, cross(a, b));
    const f64 c = std::clamp(dot(a, b), -1.0, 1.0);
    f64 angle = std::atan2(s, c) * static_cast<f64>(wrapSign);
    if (angle < -1e-12) angle += 2.0 * kPiD;
    if (angle < 0.0) angle = 0.0;
    if (angle >= 2.0 * kPiD - 1e-10) angle = 0.0;
    return angle;
}

// Infer a consistent base winding sign (+1 or -1) when callers specify only `side` ('tooth'|'back').
i32 inferBaseWindingSign(const BeltRouteInput& input,
                         const std::vector<Vec3d>& axes,
                         const std::vector<bool>& oddHalfTwists) {
    const size_t n = input.rollers.size();
    if (n == 0u) return 1;

    // If any roller has an explicit wrapSign, propagate its implied baseSign immediately.
    const Vec3d refAxis = axes[0];
    for (size_t i = 0; i < n; ++i) {
        if (input.rollers[i].wrapSign != 0) {
            const i32 axisFlip = (dot(axes[i], refAxis) >= 0.0) ? 1 : -1;
            const i32 sideFlip = (input.rollers[i].side == BeltSide::Tooth) ? 1 : -1;
            const i32 twistFlip = oddHalfTwists[i] ? -1 : 1;
            return (input.rollers[i].wrapSign > 0 ? 1 : -1) * axisFlip * sideFlip * twistFlip;
        }
    }

    // Vote from geometric signed turn angles at each roller center along the ordered path.
    f64 scale = 0.0;
    auto include = [&](Vec3d v) { scale = std::max({scale, std::abs(v.x), std::abs(v.y), std::abs(v.z)}); };
    for (const auto& r : input.rollers) include(r.center);
    if (input.hasStartAttachment) include(input.startAttachment);
    if (input.hasEndAttachment) include(input.endAttachment);
    if (scale == 0.0) return 1;
    f64 score = 0.0;
    for (size_t i = 0; i < n; ++i) {
        Vec3d prevPt{};
        Vec3d nextPt{};
        bool hasPrev = false;
        bool hasNext = false;
        if (i > 0u) {
            prevPt = input.rollers[i - 1u].center;
            hasPrev = true;
        } else if (input.closed && n >= 2u) {
            prevPt = input.rollers[n - 1u].center;
            hasPrev = true;
        } else if (input.hasStartAttachment) {
            prevPt = input.startAttachment;
            hasPrev = true;
        }

        if (i + 1u < n) {
            nextPt = input.rollers[i + 1u].center;
            hasNext = true;
        } else if (input.closed && n >= 2u) {
            nextPt = input.rollers[0].center;
            hasNext = true;
        } else if (input.hasEndAttachment) {
            nextPt = input.endAttachment;
            hasNext = true;
        }

        if (!hasPrev || !hasNext) continue;
        const Vec3d vIn  = input.rollers[i].center - prevPt;
        const Vec3d vOut = nextPt - input.rollers[i].center;
        const f64 turn = dot(axes[i], cross(unit(vIn, scale), unit(vOut, scale)));
        const i32 axisFlip  = (dot(axes[i], refAxis) >= 0.0) ? 1 : -1;
        const i32 sideFlip  = (input.rollers[i].side == BeltSide::Tooth) ? 1 : -1;
        const i32 twistFlip = oddHalfTwists[i] ? -1 : 1;
        score += turn * static_cast<f64>(axisFlip * sideFlip * twistFlip);
    }

    return (score >= 0.0) ? 1 : -1;
}

} // namespace

BeltRouteResult solveBeltRoute(const BeltRouteInput& input) {
    BeltRouteResult res{};
    res.closed  = input.closed;
    res.section = input.section;

    if (!std::isfinite(input.initialTwistDeg) ||
        !(input.approxAngleDeg > 0.0 && input.approxAngleDeg <= 180.0) ||
        !std::isfinite(input.section.width) || input.section.width <= 0.0 ||
        !std::isfinite(input.section.backingOffset) || input.section.backingOffset < 0.0 ||
        !std::isfinite(input.section.tipOffset) || input.section.tipOffset < 0.0 ||
        (input.hasStartAttachment && !isFiniteVec3(input.startAttachment)) ||
        (input.hasEndAttachment && !isFiniteVec3(input.endAttachment))) {
        res.error = "Belt route requires finite inputs, positive width and angle, and non-negative offsets";
        return res;
    }

    const size_t n = input.rollers.size();
    if (n == 0u) {
        if (!input.closed && input.hasStartAttachment && input.hasEndAttachment) {
            const Vec3d d = input.endAttachment - input.startAttachment;
            const f64 len = norm(d);
            if (!std::isfinite(len) || len == 0.0) {
                res.error = "Belt attachments require a finite, non-zero separation";
                return res;
            }
            BeltSpanResult sp{};
            sp.fromId = "start";
            sp.toId = "end";
            sp.startPoint = input.startAttachment;
            sp.endPoint = input.endAttachment;
            sp.direction = unit(d, len);
            sp.lengthMm = len;
            sp.twistDeg = input.initialTwistDeg;
            const Vec3d prefW = (std::abs(sp.direction.y) < 0.9) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
            sp.startWidthDir = safeNormalize(prefW - sp.direction * dot(prefW, sp.direction), anyPerp(sp.direction));
            sp.endWidthDir = rotateAroundAxis(sp.startWidthDir, sp.direction, twistRadians(sp.twistDeg));
            sp.startToothDir = safeNormalize(cross(sp.startWidthDir, sp.direction), anyPerp(sp.direction));
            sp.endToothDir = rotateAroundAxis(sp.startToothDir, sp.direction, twistRadians(sp.twistDeg));
            res.spans.push_back(sp);
            res.totalSpanMm = len;
            res.pitchLengthMm = len;
            res.ok = true;
            return res;
        }
        res.error = "Belt route requires at least one roller (or open start/end attachments)";
        return res;
    }
    if (input.closed && n < 2u) {
        res.error = "Closed belt route requires at least two rollers";
        return res;
    }

    std::vector<Vec3d> axes(n);
    std::vector<bool> oddHalfTwists(n, false);
    f64 twistAccum = std::remainder(input.initialTwistDeg, 360.0);
    for (size_t i = 0; i < n; ++i) {
        const f64 axisLength = norm(input.rollers[i].axis);
        if (!isFiniteVec3(input.rollers[i].center) || !(axisLength > 0.0) || !std::isfinite(axisLength) ||
            !std::isfinite(input.rollers[i].pitchRadius) ||
            !(input.rollers[i].pitchRadius > 0.0) ||
            !std::isfinite(input.rollers[i].twistAfterDeg)) {
            res.error = "Roller parameters must be finite with positive pitchRadius and non-zero axis";
            return res;
        }
        axes[i] = unit(input.rollers[i].axis, axisLength);
        // Only true half-twists (~±180 deg mod 360) invert the belt side; a 90 deg quarter-twist does not.
        oddHalfTwists[i] = std::abs(twistAccum) > 135.0;
        twistAccum = std::remainder(twistAccum + std::remainder(input.rollers[i].twistAfterDeg, 360.0), 360.0);
    }

    const i32 baseSign = inferBaseWindingSign(input, axes, oddHalfTwists);
    const Vec3d refAxis = axes[0];

    res.rollers.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const auto& rIn = input.rollers[i];
        auto& rOut = res.rollers[i];
        rOut.id = rIn.id.empty() ? ("roller_" + std::to_string(i)) : rIn.id;
        rOut.center = rIn.center;
        rOut.axis = axes[i];
        rOut.pitchRadius = rIn.pitchRadius;
        rOut.side = rIn.side;
        if (rIn.wrapSign != 0) {
            rOut.wrapSign = (rIn.wrapSign > 0) ? 1 : -1;
        } else {
            const i32 axisFlip  = (dot(axes[i], refAxis) >= 0.0) ? 1 : -1;
            const i32 sideFlip  = (rIn.side == BeltSide::Tooth) ? 1 : -1;
            const i32 twistFlip = oddHalfTwists[i] ? -1 : 1;
            rOut.wrapSign = baseSign * axisFlip * sideFlip * twistFlip;
        }
    }

    auto fillSpanFrame = [&](BeltSpanResult& sp, const Vec3d& wStart, const Vec3d& tStart, f64 twistDeg) {
        const Vec3d d = sp.endPoint - sp.startPoint;
        sp.lengthMm = norm(d);
        sp.direction = safeNormalize(d, Vec3d{1.0, 0.0, 0.0});
        sp.twistDeg = twistDeg;
        Vec3d w0 = safeNormalize(wStart - sp.direction * dot(wStart, sp.direction), anyPerp(sp.direction));
        Vec3d n0 = safeNormalize(tStart - sp.direction * dot(tStart, sp.direction), cross(w0, sp.direction));
        // Orthogonalize w0 against n0 so (direction, n0, w0) is orthonormal
        w0 = safeNormalize(w0 - n0 * dot(w0, n0), cross(sp.direction, n0));
        sp.startWidthDir = w0;
        sp.startToothDir = n0;
        const f64 rad = twistRadians(twistDeg);
        sp.endWidthDir = rotateAroundAxis(w0, sp.direction, rad);
        sp.endToothDir = rotateAroundAxis(n0, sp.direction, rad);
    };

    // 1. Optional startAttachment -> roller[0]
    if (!input.closed && input.hasStartAttachment) {
        Vec3d rad0{}, pt0{};
        if (!pointToCircleTangent(input.startAttachment, res.rollers[0].center, res.rollers[0].axis,
                                  res.rollers[0].pitchRadius, res.rollers[0].wrapSign, rad0, pt0, res.error)) {
            return res;
        }
        res.rollers[0].entryRadial = rad0;
        res.rollers[0].entryPoint  = pt0;

        BeltSpanResult sp{};
        sp.fromId = "start";
        sp.toId = res.rollers[0].id;
        sp.startPoint = input.startAttachment;
        sp.endPoint = pt0;
        const Vec3d toothAtR0 = (res.rollers[0].side == BeltSide::Tooth) ? (-rad0) : rad0;
        const f64 rad = twistRadians(input.initialTwistDeg);
        const Vec3d dir = safeNormalize(pt0 - input.startAttachment, Vec3d{1.0, 0.0, 0.0});
        fillSpanFrame(sp, rotateAroundAxis(res.rollers[0].axis, dir, -rad),
                      rotateAroundAxis(toothAtR0, dir, -rad), input.initialTwistDeg);
        res.spans.push_back(sp);
    }

    // 2. Roller[i] -> Roller[i+1] spans (and wrap-around if closed)
    const size_t pairCount = input.closed ? n : (n > 0u ? n - 1u : 0u);
    for (size_t i = 0; i < pairCount; ++i) {
        const size_t j = (i + 1u) % n;
        auto& rA = res.rollers[i];
        auto& rB = res.rollers[j];

        Vec3d radA{}, ptA{}, radB{}, ptB{};
        bool crossed = false;
        if (!circleToCircleTangent(rA.center, rA.axis, rA.pitchRadius, rA.wrapSign,
                                   rB.center, rB.axis, rB.pitchRadius, rB.wrapSign,
                                   radA, ptA, radB, ptB, crossed, res.error)) {
            return res;
        }
        rA.exitRadial  = radA;
        rA.exitPoint   = ptA;
        rB.entryRadial = radB;
        rB.entryPoint  = ptB;

        BeltSpanResult sp{};
        sp.fromId = rA.id;
        sp.toId = rB.id;
        sp.startPoint = ptA;
        sp.endPoint = ptB;
        sp.crossed = crossed;
        const Vec3d toothAtA = (rA.side == BeltSide::Tooth) ? (-radA) : radA;
        fillSpanFrame(sp, rA.axis, toothAtA, input.rollers[i].twistAfterDeg);
        res.spans.push_back(sp);
    }

    // 3. Optional roller[n-1] -> endAttachment
    if (!input.closed && input.hasEndAttachment) {
        auto& rLast = res.rollers[n - 1u];
        Vec3d radL{}, ptL{};
        if (!circleToPointTangent(rLast.center, rLast.axis, rLast.pitchRadius, rLast.wrapSign,
                                  input.endAttachment, radL, ptL, res.error)) {
            return res;
        }
        rLast.exitRadial = radL;
        rLast.exitPoint  = ptL;

        BeltSpanResult sp{};
        sp.fromId = rLast.id;
        sp.toId = "end";
        sp.startPoint = ptL;
        sp.endPoint = input.endAttachment;
        const Vec3d toothAtL = (rLast.side == BeltSide::Tooth) ? (-radL) : radL;
        fillSpanFrame(sp, rLast.axis, toothAtL, input.rollers[n - 1u].twistAfterDeg);
        res.spans.push_back(sp);
    }

    // 4. For open routes without start/end attachments, set endpoint entry/exit equal to exit/entry (0 wrap)
    if (!input.closed) {
        if (!input.hasStartAttachment) {
            if (n > 1u || input.hasEndAttachment) {
                res.rollers[0].entryRadial = res.rollers[0].exitRadial;
                res.rollers[0].entryPoint  = res.rollers[0].exitPoint;
            } else {
                const Vec3d e = anyPerp(res.rollers[0].axis);
                res.rollers[0].entryRadial = e;
                res.rollers[0].exitRadial  = e;
                res.rollers[0].entryPoint  = res.rollers[0].center + e * res.rollers[0].pitchRadius;
                res.rollers[0].exitPoint   = res.rollers[0].entryPoint;
            }
        }
        if (!input.hasEndAttachment) {
            res.rollers[n - 1u].exitRadial = res.rollers[n - 1u].entryRadial;
            res.rollers[n - 1u].exitPoint  = res.rollers[n - 1u].entryPoint;
        }
    }

    // 5. Compute pulley wrap angles & total pitch length
    res.totalArcMm = 0.0;
    res.totalWrapDeg = 0.0;
    for (auto& r : res.rollers) {
        if (!isFiniteVec3(r.entryPoint) || !isFiniteVec3(r.exitPoint)) return {false, "Belt contact point overflow"};
        const f64 wrapRad = computeWrapRad(r.axis, r.wrapSign, r.entryRadial, r.exitRadial);
        r.wrapAngleDeg = wrapRad * (180.0 / kPiD);
        r.arcLengthMm  = r.pitchRadius * wrapRad;
        res.totalArcMm += r.arcLengthMm;
        res.totalWrapDeg += r.wrapAngleDeg;
    }

    res.totalSpanMm = 0.0;
    for (const auto& sp : res.spans) {
        res.totalSpanMm += sp.lengthMm;
    }

    res.pitchLengthMm = res.totalSpanMm + res.totalArcMm;
    if (!std::isfinite(res.pitchLengthMm)) return {false, "Belt pitch length overflow"};
    res.ok = true;
    return res;
}

bool buildBeltPitchSplineCage(const BeltRouteResult& route,
                              f64 approxAngleDeg,
                              SplineCageData& output) {
    SplineCageData outCage{};
    if (!route.ok || !(approxAngleDeg > 0.0 && approxAngleDeg <= 180.0)) return false;
    outCage.approxAngle = approxAngleDeg;

    u32 nextId = 1u;
    auto addVert = [&](const Vec3d& p) -> u32 {
        const u32 idx = static_cast<u32>(outCage.vertices.size());
        SplineVertex v{};
        v.id = "v" + std::to_string(nextId++);
        v.pos = p;
        outCage.vertices.push_back(std::move(v));
        return idx;
    };

    SplineSequence seq{};
    seq.id = "q" + std::to_string(nextId++);
    seq.closed = route.closed;

    auto addSeg = [&](u32 a, u32 b, const Vec3d& ha, const Vec3d& hb) {
        const u32 idx = static_cast<u32>(outCage.segments.size());
        SplineSegment s{};
        s.id = "s" + std::to_string(nextId++);
        s.a = a;
        s.b = b;
        s.ha = ha;
        s.hb = hb;
        s.sequence = seq.id;
        outCage.segments.push_back(std::move(s));
        seq.segments.push_back(idx);
    };

    // Build ordered path: [startSpan] -> roller[0] arc -> span[0..1] -> roller[1] arc -> ...
    struct Piece {
        bool   isArc = false;
        size_t idx   = 0;
    };
    // Each wrap needs at most four quarter-circle cubics.
    const u64 maxSpans = route.spans.size() + 4ull * route.rollers.size();
    if (maxSpans >= availableCageSpans()) return false;
    std::vector<Piece> pieces;
    pieces.reserve(route.spans.size() + route.rollers.size());
    size_t spanIdx = 0u;
    if (!route.closed && !route.spans.empty() && route.spans[0].fromId == "start") {
        pieces.push_back({false, spanIdx++});
    }
    for (size_t i = 0; i < route.rollers.size(); ++i) {
        if (route.rollers[i].arcLengthMm > 0.0) {
            pieces.push_back({true, i});
        }
        if (spanIdx < route.spans.size()) {
            pieces.push_back({false, spanIdx++});
        }
    }
    if (pieces.empty()) return false;

    u32 firstVert = kInvalidU32;
    u32 curVert   = kInvalidU32;

    for (size_t pi = 0; pi < pieces.size(); ++pi) {
        const Piece& pc = pieces[pi];
        const bool isLast = (pi + 1u == pieces.size());

        if (!pc.isArc) {
            const auto& sp = route.spans[pc.idx];
            if (sp.lengthMm <= 0.0) continue;
            if (curVert == kInvalidU32) {
                curVert = addVert(sp.startPoint);
                firstVert = curVert;
            }
            const u32 nextVert = (route.closed && isLast && firstVert != kInvalidU32)
                ? firstVert
                : addVert(sp.endPoint);
            addSeg(curVert, nextVert, Vec3d{}, Vec3d{});
            curVert = nextVert;
        } else {
            const auto& r = route.rollers[pc.idx];
            const f64 totalRad = r.wrapAngleDeg * (kPiD / 180.0);
            if (totalRad <= 1e-9) continue;
            const u32 chunks = std::max<u32>(1u, static_cast<u32>(std::ceil(totalRad / (kPiD * 0.5))));
            const f64 stepRad = totalRad / static_cast<f64>(chunks);
            const f64 kappa = (4.0 / 3.0) * std::tan(stepRad * 0.25) * r.pitchRadius;

            if (curVert == kInvalidU32) {
                curVert = addVert(r.entryPoint);
                firstVert = curVert;
            }
            for (u32 c = 0; c < chunks; ++c) {
                const f64 a0 = static_cast<f64>(r.wrapSign) * stepRad * static_cast<f64>(c);
                const f64 a1 = static_cast<f64>(r.wrapSign) * stepRad * static_cast<f64>(c + 1u);
                const Vec3d e0 = rotateAroundAxis(r.entryRadial, r.axis, a0);
                const Vec3d e1 = rotateAroundAxis(r.entryRadial, r.axis, a1);
                const Vec3d t0 = cross(r.axis, e0) * static_cast<f64>(r.wrapSign);
                const Vec3d t1 = cross(r.axis, e1) * static_cast<f64>(r.wrapSign);
                const bool closeNow = (route.closed && isLast && (c + 1u == chunks) && firstVert != kInvalidU32);
                const u32 nextVert = closeNow ? firstVert : addVert(r.center + e1 * r.pitchRadius);
                addSeg(curVert, nextVert, t0 * kappa, t1 * (-kappa));
                curVert = nextVert;
            }
        }
    }

    if (seq.segments.empty()) return false;
    seq.first = firstVert;
    outCage.sequences.push_back(std::move(seq));
    outCage.nextId = nextId;
    if (!isValidSplineCageGeometry(outCage)) return false;
    output = std::move(outCage);
    return true;
}

bool buildBeltSurfaceCage(const BeltRouteResult& route,
                          f64 approxAngleDeg,
                          SplineCageData& output) {
    SplineCageData outCage{};
    if (!route.ok || !(approxAngleDeg > 0.0 && approxAngleDeg <= 180.0)) return false;
    outCage.approxAngle = approxAngleDeg;

    const f64 halfW = route.section.width * 0.5;
    const f64 backD = route.section.backingOffset, tipD = route.section.tipOffset;
    if (!(halfW > 0.0 && backD + tipD > 0.0) || !std::isfinite(backD + tipD)) return false;

    // Sample cross-section rings along the route (smoothly splitting twisted spans and arcs).
    struct RingFrame {
        Vec3d pos;
        Vec3d toothDir; // Points toward tooth tip (+tipD)
        Vec3d widthDir; // Points along +width/2
    };
    // A ring carries four perimeter edges, four rails and four quad loops.
    // Price all twist samples before casting, reserving, or emitting any cage.
    auto spanSteps = [](f64 deg) {
        return std::abs(deg) > 1e-3 ? std::max(3.0, std::ceil(std::abs(deg) / 30.0)) : 1.0;
    };
    auto wrapSteps = [](f64 deg) { return std::max(2.0, std::ceil(deg / 22.5)); };
    const size_t ringCapacity = availableCageSpans() / 8u;
    size_t ringCount = 0;
    auto plan = [&](f64 steps) {
        if (!(steps + 1.0 <= ringCapacity - ringCount)) return false;
        ringCount += static_cast<size_t>(steps) + 1u;
        return true;
    };
    for (const auto& sp : route.spans)
        if (sp.lengthMm > 0.0 && !plan(spanSteps(sp.twistDeg))) return false;
    for (const auto& r : route.rollers)
        if (r.wrapAngleDeg > 0.0 && !plan(wrapSteps(r.wrapAngleDeg))) return false;
    std::vector<RingFrame> rings;
    rings.reserve(ringCount);
    const f64 distanceTolerance = std::max(16 * std::numeric_limits<f64>::epsilon() * route.pitchLengthMm,
                                           std::min(1e-6, route.pitchLengthMm * 1e-10));

    auto pushRing = [&](const Vec3d& p, const Vec3d& toothDir, const Vec3d& widthDir) {
        if (!rings.empty() && norm(p - rings.back().pos) <= distanceTolerance &&
            length(toothDir - rings.back().toothDir) <= 1e-5 &&
            length(widthDir - rings.back().widthDir) <= 1e-5) {
            return;
        }
        rings.push_back({p, toothDir, widthDir});
    };

    size_t spanIdx = 0u;
    auto emitSpanRings = [&](const BeltSpanResult& sp) {
        if (sp.lengthMm <= 0.0) return;
        const u32 segs = static_cast<u32>(spanSteps(sp.twistDeg));
        const f64 totalRad = sp.twistDeg * (kPiD / 180.0);
        const Vec3d baseW = (!rings.empty() && dot(sp.startWidthDir, rings.back().widthDir) < 0.0)
            ? (-sp.startWidthDir)
            : sp.startWidthDir;
        for (u32 k = 0; k <= segs; ++k) {
            const f64 u = static_cast<f64>(k) / static_cast<f64>(segs);
            const Vec3d p = sp.startPoint + (sp.endPoint - sp.startPoint) * u;
            const Vec3d td = rotateAroundAxis(sp.startToothDir, sp.direction, totalRad * u);
            const Vec3d wd = rotateAroundAxis(baseW, sp.direction, totalRad * u);
            pushRing(p, td, wd);
        }
    };

    auto emitRollerRings = [&](const BeltRollerResult& r) {
        const f64 totalRad = r.wrapAngleDeg * (kPiD / 180.0);
        if (totalRad <= 1e-9) return;
        const Vec3d wDir = (!rings.empty() && dot(r.axis, rings.back().widthDir) < 0.0)
            ? (-r.axis)
            : r.axis;
        const u32 segs = static_cast<u32>(wrapSteps(r.wrapAngleDeg));
        for (u32 k = 0; k <= segs; ++k) {
            const f64 a = static_cast<f64>(r.wrapSign) * totalRad * (static_cast<f64>(k) / static_cast<f64>(segs));
            const Vec3d e = rotateAroundAxis(r.entryRadial, r.axis, a);
            const Vec3d p = r.center + e * r.pitchRadius;
            const Vec3d td = (r.side == BeltSide::Tooth) ? (-e) : e;
            pushRing(p, td, wDir);
        }
    };

    if (!route.closed && !route.spans.empty() && route.spans[0].fromId == "start") {
        emitSpanRings(route.spans[spanIdx++]);
    }
    for (size_t i = 0; i < route.rollers.size(); ++i) {
        emitRollerRings(route.rollers[i]);
        if (spanIdx < route.spans.size()) {
            emitSpanRings(route.spans[spanIdx++]);
        }
    }

    if (route.closed && rings.size() >= 2u && norm(rings.back().pos - rings.front().pos) <= distanceTolerance * 10) {
        rings.pop_back();
    }
    if (rings.size() < 2u) return false;

    u32 nextId = 1u;
    const size_t R = rings.size();
    outCage.vertices.reserve(R * 4);
    outCage.segments.reserve(R * 8);
    outCage.sourceCells.reserve(R * 4);
    // 4 corners around the rectangular belt cross-section (CCW):
    // 0: (-backD, -halfW), 1: (+tipD, -halfW), 2: (+tipD, +halfW), 3: (-backD, +halfW)
    const f64 cN[4] = {-backD, tipD, tipD, -backD};
    const f64 cW[4] = {-halfW, -halfW, halfW, halfW};

    std::vector<std::array<u32, 4>> ringVerts(R);
    for (size_t r = 0; r < R; ++r) {
        for (int c = 0; c < 4; ++c) {
            const u32 vid = static_cast<u32>(outCage.vertices.size());
            SplineVertex v{};
            v.id = "v" + std::to_string(nextId++);
            v.pos = rings[r].pos + rings[r].toothDir * cN[c] + rings[r].widthDir * cW[c];
            outCage.vertices.push_back(std::move(v));
            ringVerts[r][c] = vid;
        }
    }

    auto addEdge = [&](u32 a, u32 b) -> u32 {
        const u32 sid = static_cast<u32>(outCage.segments.size());
        SplineSegment s{};
        s.id = "s" + std::to_string(nextId++);
        s.a = a;
        s.b = b;
        outCage.segments.push_back(std::move(s));
        return sid;
    };

    // Ring perimeter edges: ringEdge[r][c] connects corner c -> (c+1)%4
    std::vector<std::array<u32, 4>> ringEdge(R);
    for (size_t r = 0; r < R; ++r) {
        for (int c = 0; c < 4; ++c) {
            ringEdge[r][c] = addEdge(ringVerts[r][c], ringVerts[r][(c + 1) % 4]);
        }
    }

    // Longitudinal edges: railEdge[r][c] connects ring r corner c -> ring (r+1)%R corner c.
    // On closed routes with an odd half-twist (e.g. 180-deg Möbius), pick cyclic corner shift minimizing seam jump.
    int closeShift = 0;
    if (route.closed && R >= 2u) {
        f64 bestCost = std::numeric_limits<f64>::infinity();
        for (int shift = 0; shift < 4; ++shift) {
            f64 cost = 0.0;
            for (int c = 0; c < 4; ++c) {
                const Vec3d d = outCage.vertices[ringVerts[0][(c + shift) % 4]].pos -
                                outCage.vertices[ringVerts[R - 1u][c]].pos;
                const Vec3d normalized = unit(d, std::max({route.pitchLengthMm, halfW, backD, tipD}));
                cost += dot(normalized, normalized);
            }
            if (cost < bestCost) {
                bestCost = cost;
                closeShift = shift;
            }
        }
    }
    const size_t stripCount = route.closed ? R : (R - 1u);
    std::vector<std::array<u32, 4>> railEdge(stripCount);
    for (size_t r = 0; r < stripCount; ++r) {
        const size_t rn = (r + 1u) % R;
        const int shift = (route.closed && r + 1u == R) ? closeShift : 0;
        for (int c = 0; c < 4; ++c) {
            railEdge[r][c] = addEdge(ringVerts[r][c], ringVerts[rn][(c + shift) % 4]);
        }
    }

    // Build 4 quad cells per strip
    for (size_t r = 0; r < stripCount; ++r) {
        const size_t rn = (r + 1u) % R;
        const int shift = (route.closed && r + 1u == R) ? closeShift : 0;
        for (int c = 0; c < 4; ++c) {
            const int cn = (c + 1) % 4;
            SplineCell cell{};
            cell.gridKind = 1u;
            cell.loops.push_back({
                {ringEdge[r][c],                  false},
                {railEdge[r][cn],                 false},
                {ringEdge[rn][(c + shift) % 4],   true},
                {railEdge[r][c],                  true},
            });
            outCage.sourceCells.push_back(std::move(cell));
        }
    }

    // End caps for open belts
    if (!route.closed) {
        SplineCell capStart{};
        capStart.hasPlanar = true;
        capStart.planar = true;
        capStart.loops.push_back({
            {ringEdge[0][3], true},
            {ringEdge[0][2], true},
            {ringEdge[0][1], true},
            {ringEdge[0][0], true},
        });
        outCage.sourceCells.push_back(std::move(capStart));

        SplineCell capEnd{};
        capEnd.hasPlanar = true;
        capEnd.planar = true;
        capEnd.loops.push_back({
            {ringEdge[R - 1u][0], false},
            {ringEdge[R - 1u][1], false},
            {ringEdge[R - 1u][2], false},
            {ringEdge[R - 1u][3], false},
        });
        outCage.sourceCells.push_back(std::move(capEnd));
    }

    outCage.nextId = nextId;
    if (!isValidSplineCageGeometry(outCage)) return false;
    output = std::move(outCage);
    return true;
}

} // namespace frame::belt_routing

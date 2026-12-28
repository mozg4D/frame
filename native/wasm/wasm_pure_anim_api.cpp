#include "frame_wasm_abi.hpp"
#include "core/pure_math.hpp"
#include "scene/animation_eval.hpp"
#include "scene/curves_dependency.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace {

using frame::wasm_abi::readableRange;

bool writableRange(void* ptr, size_t count, size_t width, size_t alignment = 1u) {
    return readableRange(ptr, count, width, alignment);
}

bool toSafeU64(double v, frame::u64& out) {
    if (!std::isfinite(v) || v < 0.0 || v > 9007199254740991.0) return false;
    if (std::floor(v) != v) return false;
    out = static_cast<frame::u64>(v);
    return true;
}

} // namespace

// =============================================================================
// Phase 5c-2: Single-Source Pure Math, Target Orientation, Animation & AuthorData
// =============================================================================

FRAME_WASM_EXPORT int32_t frame_wasm_eval_expr(const char* ptr, uint32_t len, double* outVal) {
    if (!writableRange(outVal, 1u, sizeof(double), alignof(double))) return 0;
    if (len > 0u && !readableRange(ptr, len, 1u, 1u)) return 0;
    const std::string_view sv(ptr ? ptr : "", len);
    frame::f64 val = 0.0;
    if (!frame::parseFiniteExpression(sv, val)) return 0;
    *outVal = val;
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_target_orient(const double* world16,
                                                   const double* pivot16,
                                                   int32_t hasGoal,
                                                   double gx,
                                                   double gy,
                                                   double gz,
                                                   int32_t isCamera,
                                                   double* out16) {
    if (!world16 || !out16) return 0;
    if (!readableRange(world16, 16u, sizeof(double), alignof(double))) return 0;
    if (pivot16 && !readableRange(pivot16, 16u, sizeof(double), alignof(double))) return 0;
    if (!writableRange(out16, 16u, sizeof(double), alignof(double))) return 0;

    frame::Mat4d world = frame::Mat4d::identity();
    std::memcpy(world.m, world16, 16u * sizeof(double));
    frame::Mat4d pivot = frame::Mat4d::identity();
    if (pivot16) std::memcpy(pivot.m, pivot16, 16u * sizeof(double));

    const frame::Mat4d res = frame::orientTargetWorldFrame(
        world, pivot, hasGoal != 0, frame::Vec3d{gx, gy, gz}, isCamera != 0);
    std::memcpy(out16, res.m, 16u * sizeof(double));
    return 1;
}

// Return the second endpoint index, or zero for no hit. Projected samples
// share one bounded browser scratch window with the previous chord endpoint.
FRAME_WASM_EXPORT uint32_t frame_wasm_pick_chord_v1(const double* points, uint32_t count,
        double x, double y, int32_t ortho, double nearDepth, double limit, double* out3) {
    if (count < 2 || !readableRange(points, count, 3 * sizeof(double), alignof(double)) ||
        !writableRange(out3, 3, sizeof(double), alignof(double)) ||
        !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(nearDepth) || !(limit > 0.0)) return 0;
    const auto point = [&](uint32_t i) {
        const double* p = points + 3 * i;
        return frame::Vec3d{p[0], p[1], p[2] - nearDepth};
    };
    auto a = point(0);
    frame::ProjectedChordHit hit{};
    uint32_t result = 0;
    for (uint32_t i = 1; i < count; ++i) {
        const auto b = point(i);
        if (frame::pickProjectedChord({x,y}, a, b, ortho != 0, 8.0, limit, hit)) {
            result = i;
            limit = hit.depth;
        }
        a = b;
    }
    if (result) {
        out3[0] = hit.parameter;
        out3[1] = hit.depth;
        out3[2] = hit.distance;
    }
    return result;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_navigation_winner_v1(double mesh, double curve, double plugin) {
    return static_cast<uint32_t>(frame::navigationWinner(mesh, curve, plugin));
}

FRAME_WASM_EXPORT int32_t frame_wasm_cursor_zoom_v1(int32_t ortho, double x, double y,
                                                   double width, double height, double zoom, double requested,
                                                   double focal, double depth, double* out5) {
    if (!writableRange(out5, 5u, sizeof(double), alignof(double))) return 0;
    frame::CursorZoom step{};
    if (!frame::solveCursorZoom(ortho != 0, {x, y}, {width, height}, zoom, requested, focal, depth, step)) return 0;
    out5[0] = step.pan.x;
    out5[1] = step.pan.y;
    out5[2] = step.cursor.x;
    out5[3] = step.cursor.y;
    out5[4] = step.depth;
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_navigation_plane_v1(const double* ray, int32_t memory,
                                                        double scale, double* out3) {
    if (!readableRange(ray, memory ? 12u : 6u, sizeof(double), alignof(double)) ||
        !writableRange(out3, 3u, sizeof(double), alignof(double))) return 0;
    const auto vec = [&](int i) -> frame::Vec3d { return {ray[i], ray[i+1], ray[i+2]}; };
    const auto previous = memory ? vec(9) : frame::Vec3d{};
    frame::Vec3d hit{};
    if (!frame::navigationPlaneMm(vec(0), vec(3), memory ? vec(6) : frame::Vec3d{},
                                  memory ? &previous : nullptr, scale, hit)) return 0;
    out3[0] = hit.x;
    out3[1] = hit.y;
    out3[2] = hit.z;
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_project_point_v1(const double* world12,
                                                      const double* params21,
                                                      double* out6) {
    if (!params21 || !out6) return 0;
    if (world12 && !readableRange(world12, 12u, sizeof(double), alignof(double))) return 0;
    if (!readableRange(params21, 21u, sizeof(double), alignof(double))) return 0;
    if (!writableRange(out6, 6u, sizeof(double), alignof(double))) return 0;

    if (!std::isfinite(params21[0]) || !std::isfinite(params21[1]) || !std::isfinite(params21[2])) return 0;
    if (world12) {
        for (int i = 0; i < 12; ++i) {
            if (!std::isfinite(world12[i])) return 0;
        }
    }
    const frame::ProjectedPoint res = frame::projectPointMm(
        world12,
        frame::Vec3d{params21[0], params21[1], params21[2]},
        params21[3] != 0.0,
        frame::Vec3d{params21[4], params21[5], params21[6]},
        frame::Vec3d{params21[7], params21[8], params21[9]},
        frame::Vec3d{params21[10], params21[11], params21[12]},
        frame::Vec3d{params21[13], params21[14], params21[15]},
        params21[16],
        params21[17], params21[18], params21[19], params21[20],
        false, 0.0);
    if (!std::isfinite(res.worldMm.x) || !std::isfinite(res.worldMm.y) || !std::isfinite(res.worldMm.z)) return 0;
    out6[0] = res.worldMm.x;
    out6[1] = res.worldMm.y;
    out6[2] = res.worldMm.z;
    out6[3] = res.visible ? res.screen.x : 0.0;
    out6[4] = res.visible ? res.screen.y : 0.0;
    out6[5] = res.visible ? 1.0 : 0.0;
    return 1;
}

FRAME_WASM_EXPORT double frame_wasm_anim_auto_slope(double fPrev,
                                                    double vPrev,
                                                    double fCur,
                                                    double vCur,
                                                    double fNext,
                                                    double vNext) {
    return frame::anim::autoSlopeFritschButland(fPrev, vPrev, fCur, vCur, fNext, vNext);
}

FRAME_WASM_EXPORT int32_t frame_wasm_anim_segment_control(const void* keysPtr,
                                                          uint32_t keyCount,
                                                          uint32_t segIdx,
                                                          double* out8) {
    if (!keysPtr || !out8 || keyCount < 2u || segIdx + 1u >= keyCount) return 0;
    if (!readableRange(keysPtr, keyCount, sizeof(frame::anim::AxisKey), alignof(frame::anim::AxisKey))) return 0;
    if (!writableRange(out8, 8u, sizeof(double), alignof(double))) return 0;
    const auto* keys = reinterpret_cast<const frame::anim::AxisKey*>(keysPtr);
    return frame::anim::segmentControl(keys, keyCount, segIdx, out8) ? 1 : 0;
}

FRAME_WASM_EXPORT double frame_wasm_anim_bezier_time(double x0,
                                                     double x1,
                                                     double x2,
                                                     double x3,
                                                     double targetF) {
    return frame::anim::solveBezierTime(x0, x1, x2, x3, targetF);
}

FRAME_WASM_EXPORT double frame_wasm_anim_eval_cubic(double y0,
                                                    double y1,
                                                    double y2,
                                                    double y3,
                                                    double u) {
    return frame::anim::evalCubicScalar(y0, y1, y2, y3, u);
}

FRAME_WASM_EXPORT int32_t frame_wasm_anim_sample_batch(const void* keysPtr,
                                                       uint32_t keyCount,
                                                       uint32_t kind,
                                                       double minVal,
                                                       double maxVal,
                                                       double baseVal,
                                                       const double* framesPtr,
                                                       uint32_t frameCount,
                                                       double* outPtr) {
    if (keyCount > 0u && !readableRange(keysPtr, keyCount, sizeof(frame::anim::AxisKey), alignof(frame::anim::AxisKey))) {
        return 0;
    }
    if (frameCount > 0u && (!readableRange(framesPtr, frameCount, sizeof(double), alignof(double)) ||
                            !writableRange(outPtr, frameCount, sizeof(double), alignof(double)))) {
        return 0;
    }
    const auto* keys = keyCount > 0u ? reinterpret_cast<const frame::anim::AxisKey*>(keysPtr) : nullptr;
    const auto tk = (kind == 1u) ? frame::anim::TrackKind::Integer
                  : (kind == 2u) ? frame::anim::TrackKind::Discrete
                                 : frame::anim::TrackKind::Number;
    frame::anim::evalTrackAxisBatch(keys, keyCount, tk, minVal, maxVal, baseVal, framesPtr, frameCount, outPtr);
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_curves_value_bounds(const frame::anim::AxisKey* keys,
    uint32_t count, uint32_t keysOnly, double* out) {
    if (keysOnly > 1 || !readableRange(keys, count, sizeof(*keys), alignof(frame::anim::AxisKey)) ||
        !writableRange(out, 2, sizeof(double), alignof(double))) return 0;
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    frame::anim::extendAxisValueBounds(keys, count, keysOnly != 0, lo, hi);
    out[0] = lo <= hi ? lo : -1.;
    out[1] = lo <= hi ? hi : 1.;
    return 1;
}

// One packed plot per dependency view. Flags 0..2 mark discrete tracks,
// 3..5 mark readouts sampled at exact keys only.
FRAME_WASM_EXPORT uint32_t frame_wasm_curves_dependency(const frame::anim::AxisKey* input,
    uint32_t dimensions, uint32_t nx, uint32_t ny, uint32_t nz, uint32_t flags,
    double baseX, double baseY, double baseZ) {
    using namespace frame::anim;
    const uint64_t count = uint64_t(nx) + ny + nz;
    if ((dimensions != 2 && dimensions != 3) || (dimensions == 2 && nz) ||
        (flags & ~(dimensions == 2 ? 0x1bu : 0x3fu)) ||
        !readableRange(input, count, sizeof(AxisKey), alignof(AxisKey))) return 0;
    struct Axis {
        std::span<const AxisKey> keys;
        TrackKind kind;
        double base;
        double evaluate(double f) const {
            constexpr auto inf = std::numeric_limits<double>::infinity();
            return evalTrackAxis(keys.data(), static_cast<uint32_t>(keys.size()), kind, -inf, inf, base, f);
        }
    };
    const uint32_t lengths[] = {nx, ny, nz};
    const double bases[] = {baseX, baseY, baseZ};
    Axis axes[3]{};
    for (uint32_t i = 0; i < dimensions; ++i) {
        axes[i] = {{input, lengths[i]}, (flags & (1u << i)) ? TrackKind::Discrete : TrackKind::Number, bases[i]};
        double previous = -std::numeric_limits<double>::infinity();
        for (const auto& key : axes[i].keys) {
            if (!std::isfinite(key.frame) || key.frame <= previous) return 0;
            previous = key.frame;
        }
        if (lengths[i]) input += lengths[i];
    }
    const auto plot = curvesDependency(axes[0], axes[1], dimensions == 3 ? &axes[2] : nullptr, flags >> 3);

    // Two counts, three [lo,hi,span] bounds, [frame,xyz,unitXYZ] points,
    // then triples of raw point indices. No retained plot or second solve.
    static_assert(sizeof(CurveBound) == 24 && sizeof(CurvePoint) == 56 && sizeof(CurveTriangle) == 12);
    if (plot.points.size() > UINT32_MAX || plot.triangles.size() > UINT32_MAX) return 0;
    const uint64_t len = 80u + 56ull * plot.points.size() + 12ull * plot.triangles.size();
    if (len > UINT32_MAX) return 0;
    std::vector<uint8_t> bytes(static_cast<size_t>(len));
    const uint32_t sizes[] = {static_cast<uint32_t>(plot.points.size()), static_cast<uint32_t>(plot.triangles.size())};
    std::memcpy(bytes.data(), sizes, sizeof(sizes));
    std::memcpy(bytes.data() + 8, plot.bounds.data(), 3 * sizeof(CurveBound));
    if (sizes[0]) std::memcpy(bytes.data() + 80, plot.points.data(), sizes[0] * sizeof(CurvePoint));
    if (sizes[1]) std::memcpy(bytes.data() + 80 + 56 * sizes[0], plot.triangles.data(), sizes[1] * sizeof(CurveTriangle));
    return frame::wasm_abi::storeBytesResult(std::move(bytes));
}

// A transaction carries the current totals followed by (before, after)
// sizes of the affected owner sets. The host publishes only admitted sets.
// On failure even the caller's totals are unchanged.
FRAME_WASM_EXPORT int32_t frame_wasm_author_ledger(uint32_t* words, uint32_t n, uint32_t limits) {
    using Ledger = frame::author_rules::ReservationLedger;
    using frame::wasm_abi::setLastError;
    if (!writableRange(words, n, sizeof(uint32_t), alignof(uint32_t)) ||
        (limits ? (limits != 1 || n != 3) : (n < 4 || (n & 1)))) {
        setLastError("Invalid author ledger packet");
        return 0;
    }
    if (limits) {
        words[0] = Ledger::maxOwners;
        words[1] = Ledger::maxIds;
        words[2] = Ledger::perOwner;
        return 1;
    }
    Ledger plan{words[0], words[1]};
    if (plan.owners > Ledger::maxOwners || plan.ids > Ledger::maxIds ||
        plan.owners > plan.ids || plan.ids > plan.owners * Ledger::perOwner) {
        setLastError("Invalid author ledger totals");
        return 0;
    }
    for (uint32_t i = 2; i < n; i += 2) {
        const auto status = plan.admit(words[i], words[i + 1]);
        if (status != Ledger::Status::Ok) {
            setLastError(Ledger::message(status));
            return 0;
        }
    }
    words[0] = static_cast<uint32_t>(plan.owners);
    words[1] = static_cast<uint32_t>(plan.ids);
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_author_validate_text(uint32_t kind, const char* ptr, uint32_t len) {
    if (len > 0u && !readableRange(ptr, len, 1u, 1u)) return -1;
    const std::string_view sv(ptr ? ptr : "", len);
    using namespace frame::author_rules;
    switch (kind) {
        case 0u: return isForbiddenPropertyKey(sv) ? 1 : 0;
        case 1u: return isValidHex32(sv) ? 1 : 0;
        case 2u: return isValidAuthorRecordId(sv, false) ? 1 : 0;
        case 3u: return isValidAuthorRecordId(sv, true) ? 1 : 0;
        case 4u: return isValidOwnerRef(sv) ? 1 : 0;
        case 5u: return isValidFieldName(sv) ? 1 : 0;
        case 6u: return isValidObjectName(sv) ? 1 : 0;
        default: return -1;
    }
}

FRAME_WASM_EXPORT uint32_t frame_wasm_author_validate_cas(uint32_t mode,
                                                          double a,
                                                          double b,
                                                          double c,
                                                          double d,
                                                          uint32_t e,
                                                          uint32_t f) {
    using namespace frame::author_rules;
    if (mode == 0u) {
        frame::u64 curEp = 0, expEp = 0, curRev = 0, expRev = 0;
        if (!toSafeU64(a, curEp) || !toSafeU64(b, expEp)) return static_cast<uint32_t>(CasStatus::EpochConflict);
        if (!toSafeU64(c, curRev) || !toSafeU64(d, expRev)) return static_cast<uint32_t>(CasStatus::EnvelopeRevConflict);
        return static_cast<uint32_t>(validateCasEnvelope(curEp, expEp, curRev, expRev, e, f));
    }
    if (mode == 1u) {
        const bool isNew = (e & 1u) != 0u;
        const bool isRetired = (e & 2u) != 0u;
        const bool sameContent = (e & 4u) != 0u;
        frame::u64 prevRev = 0, nextRev = 0;
        if (!toSafeU64(a, prevRev) || !toSafeU64(b, nextRev)) {
            return static_cast<uint32_t>(CasStatus::RecordRevStepInvalid);
        }
        return static_cast<uint32_t>(validateCasRecordStep(isNew, isRetired, sameContent, prevRev, nextRev));
    }
    return static_cast<uint32_t>(CasStatus::RecordRevStepInvalid);
}

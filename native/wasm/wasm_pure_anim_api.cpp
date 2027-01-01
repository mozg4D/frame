#include "frame_wasm_abi.hpp"
#include "core/expansion_budget.hpp"
#include "core/pure_math.hpp"
#include "editor/animation_edit.hpp"
#include "editor/view_state.hpp"
#include "editor/physics_edit.hpp"
#include "scene/animation_eval.hpp"
#include "scene/curves_dependency.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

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

FRAME_WASM_EXPORT int32_t frame_wasm_cursor_zoom(int32_t ortho, double x, double y, double width, double height,
                                                 double zoom, double start, uint32_t source, double a, double b,
                                                 double focal, double depth, double* out6) {
    if (!writableRange(out6, 6u, sizeof(double), alignof(double)) ||
        source > static_cast<uint32_t>(frame::ZoomSource::Pinch)) return 0;
    frame::CursorZoom step{};
    if (!frame::solveCursorZoom(ortho != 0, {x, y}, {width, height}, zoom, start,
                                {static_cast<frame::ZoomSource>(source), a, b}, focal, depth, step)) return 0;
    out6[0] = step.pan.x;
    out6[1] = step.pan.y;
    out6[2] = step.cursor.x;
    out6[3] = step.cursor.y;
    out6[4] = step.depth;
    out6[5] = step.scale;
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_uv_view(uint32_t op, double cx, double cy, double scale, double a, double b,
                                             double x, double y, double pixels, double* out3) {
    if (!writableRange(out3, 3u, sizeof(double), alignof(double))) return 0;
    frame::UvView view{{cx, cy}, scale};
    switch (op) {
        case 0: if (!view.fit({a, b}, {x, y})) return 0; break;
        case 1: if (!view.wheel({a, b}, {x, y}, pixels)) return 0; break;
        case 2: if (!view.pan({a, b}, {x, y})) return 0; break;
        default: return 0;
    }
    out3[0] = view.center.x;
    out3[1] = view.center.y;
    out3[2] = view.scale;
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

FRAME_WASM_EXPORT int32_t frame_wasm_anim_curve_handles(const frame::anim::AxisKey* keys,
    uint32_t count, uint32_t index, uint32_t op, int32_t side, uint32_t independent,
    double dx, double dy, double fx, double fy, double* out6) {
    using namespace frame::anim;
    if (op > static_cast<uint32_t>(CurveOp::Soft) || index >= count ||
        !readableRange(keys, count, sizeof(AxisKey), alignof(AxisKey)) ||
        !writableRange(out6, 6, sizeof(double), alignof(double))) return 0;
    CurveHandles h;
    if (!curveHandles(keys, count, index, {static_cast<CurveOp>(op), side, independent != 0, {dx,dy}, fx,fy}, h))
        return 0;
    out6[0] = h.in.time;
    out6[1] = h.in.value;
    out6[2] = h.out.time;
    out6[3] = h.out.value;
    out6[4] = static_cast<double>(h.mode);
    out6[5] = h.automatic ? 1.0 : 0.0;
    return 1;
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

FRAME_WASM_EXPORT int32_t frame_wasm_curves_fit(uint32_t axis, double lo, double hi,
    frame::editor::anim_edit::CurveRange* out) {
    using namespace frame::editor::anim_edit;
    static_assert(sizeof(CurveRange) == 16);
    if (axis > static_cast<uint32_t>(CurveAxis::DepY) ||
        !writableRange(out, 1, sizeof(*out), alignof(CurveRange))) return 0;
    *out = fitCurveRange({lo, hi}, static_cast<CurveAxis>(axis));
    return 1;
}

FRAME_WASM_EXPORT int32_t frame_wasm_curves_motion(uint32_t mode, uint32_t gesture, uint32_t flags,
    double width, double height, double x, double y, double dx, double dy, void* state, uint32_t count) {
    using namespace frame::editor::anim_edit;
    static_assert(sizeof(CurveOrbit) == 40);
    if (mode > 2 || gesture > static_cast<uint32_t>(CurveGesture::Orbit) || flags > 7) return 0;
    const CurveMotion m{static_cast<uint8_t>(mode), static_cast<CurveGesture>(gesture),
        bool(flags & 1), bool(flags & 2), bool(flags & 4), width, height, x, y, dx, dy};
    if (mode == 2) {
        if (count || !writableRange(state, 1, sizeof(CurveOrbit), alignof(CurveOrbit))) return 0;
        return moveCurves(m, {}, static_cast<CurveOrbit*>(state));
    }
    if (!writableRange(state, count, sizeof(CurveRange), alignof(CurveRange))) return 0;
    return moveCurves(m, {static_cast<CurveRange*>(state), count}, nullptr);
}

FRAME_WASM_EXPORT int32_t frame_wasm_curves_grid(uint32_t axis, double lo, double hi, double pixels,
    double* step, frame::editor::anim_edit::CurveTick* ticks, uint32_t capacity) {
    using namespace frame::editor::anim_edit;
    static_assert(sizeof(CurveTick) == 24);
    if (axis > static_cast<uint32_t>(CurveAxis::DepY) ||
        !writableRange(step, 1, sizeof(double), alignof(double)) ||
        !writableRange(ticks, capacity, sizeof(*ticks), alignof(CurveTick))) return -1;
    auto grid = curveGrid({lo, hi}, static_cast<CurveAxis>(axis), pixels);
    if (!(grid.step > 0)) return -1;
    *step = grid.step;
    int32_t n = 0;
    for (CurveTick tick{}; grid.next(tick); ) {
        if (static_cast<uint32_t>(n) >= capacity) return -2; // grow the borrowed target
        ticks[n++] = tick;
    }
    return n;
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
    double baseX, double baseY, double baseZ, double* viewport) {
    using namespace frame::anim;
    using namespace frame::editor::anim_edit;
    if (viewport && (!writableRange(viewport, 7, sizeof(double), alignof(double)) ||
        !(viewport[0] > 0 && viewport[1] > 0 && std::isfinite(viewport[0]) && std::isfinite(viewport[1]))))
        return 0;
    const uint64_t count = uint64_t(nx) + ny + nz;
    if ((dimensions != 2 && dimensions != 3) || (dimensions == 2 && nz) ||
        (flags & ~(dimensions == 2 ? 0x1bu : 0x3fu)) ||
        !readableRange(input, count, sizeof(AxisKey), alignof(AxisKey))) return 0;
    struct Axis {
        std::span<const AxisKey> keys;
        TrackKind kind;
        double base;
        SegmentHull dependencyHull(size_t i) const {
            return segmentHull(keys.data(), static_cast<uint32_t>(keys.size()), static_cast<uint32_t>(i), kind);
        }
        void extendValueBounds(double& lo, double& hi) const {
            extendAxisValueBounds(keys.data(), static_cast<uint32_t>(keys.size()), kind == TrackKind::Discrete, lo, hi);
        }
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
    auto plot = curvesDependency(axes[0], axes[1], dimensions == 3 ? &axes[2] : nullptr, flags >> 3);

    // Inspection returns raw units and topology. For a paint, reuse those
    // point slots for pixels + color, avoiding a second projection pass.
    static_assert(sizeof(CurveBound) == 24 && sizeof(CurvePoint) == 56 && sizeof(CurveTriangle) == 12);
    static_assert(sizeof(CurveSurface::Face) == 16 && sizeof(frame::Vec2d) == 16);
    const auto n = plot.points.size(), m = plot.triangles.size();
    const bool draw3 = viewport && dimensions == 3;
    if (n > UINT32_MAX || m > UINT32_MAX) return 0;
    const uint64_t len = 80u + 56ull * n + (draw3 ? 448ull + 16ull * (m ? m : n) : 12ull * m);
    if (len > UINT32_MAX) return 0;
    std::vector<uint8_t> bytes(static_cast<size_t>(len));
    const uint32_t sizes[] = {static_cast<uint32_t>(n), static_cast<uint32_t>(m)};
    std::memcpy(bytes.data(), sizes, sizeof(sizes));
    std::memcpy(bytes.data() + 8, plot.bounds.data(), 3 * sizeof(CurveBound));
    auto* tail = bytes.data() + 80 + 56 * n;
    if (draw3) {
        CurveOrbit orbit;
        if (viewport[4] != 0.) orbit = {viewport[2], viewport[3], viewport[4], viewport[5], viewport[6]};
        if (!orbit.valid()) return 0;
        const CurveProjector camera(viewport[0], viewport[1], orbit);
        if (!camera.representable()) return 0;
        std::memcpy(viewport + 2, &orbit, sizeof(orbit));
        const auto surface = camera.surface(plot);
        for (size_t i = 0; i < n; ++i) {
            const auto& p = surface.dots[i];
            plot.points[i].unit = {p.pixel.x, p.pixel.y, static_cast<double>(p.rgba)};
        }
        std::memcpy(tail, surface.corners.data(), sizeof(surface.corners));
        std::memcpy(tail + sizeof(surface.corners), surface.grid.data(), sizeof(surface.grid));
        tail += sizeof(surface.corners) + sizeof(surface.grid);
        if (m) std::memcpy(tail, surface.faces.data(), m * sizeof(CurveSurface::Face));
        else if (n) std::memcpy(tail, surface.drops.data(), n * sizeof(frame::Vec2d));
    } else if (viewport) {
        CurvePlane plane{{viewport[2], viewport[3]}, {viewport[4], viewport[5]}, viewport[0], viewport[1]};
        if (!plane.x.valid() || !plane.y.valid()) {
            const auto& x = plot.bounds[0];
            const auto& y = plot.bounds[1];
            plane.x = fitCurveRange({x.lo, x.hi}, CurveAxis::DepX);
            plane.y = fitCurveRange({y.lo, y.hi}, CurveAxis::DepY);
        }
        viewport[2] = plane.x.lo;
        viewport[3] = plane.x.hi;
        viewport[4] = plane.y.lo;
        viewport[5] = plane.y.hi;
        for (auto& p : plot.points) {
            const auto xy = plane.project({p.value[0], p.value[1]});
            p.unit = {xy.x, xy.y, 0};
        }
    } else if (m) std::memcpy(tail, plot.triangles.data(), m * sizeof(CurveTriangle));
    if (n) std::memcpy(bytes.data() + 80, plot.points.data(), n * sizeof(CurvePoint));
    return frame::wasm_abi::storeBytesResult(std::move(bytes));
}

// A transaction carries the current totals followed by (before, after)
// sizes of the affected owner sets. The host publishes only admitted sets.
// On failure even the caller's totals are unchanged.
FRAME_WASM_EXPORT int32_t frame_wasm_author_ledger(uint32_t* words, uint32_t n) {
    using Ledger = frame::author_rules::ReservationLedger;
    using frame::wasm_abi::setLastError;
    if (!writableRange(words, n, sizeof(uint32_t), alignof(uint32_t)) ||
        n < 4 || (n & 1)) {
        setLastError("Invalid author ledger packet");
        return 0;
    }
    Ledger plan{words[0], words[1]};
    if (plan.owners > plan.ids || (!plan.owners && plan.ids)) {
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

// =============================================================================
// Stage U6a: Portable Animation, Timeline, Curves & Physics Zero-JSON Binary ABI
// =============================================================================

namespace {

struct U6aReader {
    const uint8_t* p = nullptr;
    size_t len = 0u;
    size_t pos = 0u;
    bool can(size_t n) const noexcept { return n <= len - pos; }
    bool canCount(uint32_t n, size_t stride) const noexcept {
        return stride > 0u && static_cast<size_t>(n) <= (len - pos) / stride;
    }
    bool tag(const char t[4]) noexcept {
        if (!can(4u) || std::memcmp(p + pos, t, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
    bool u8v(uint8_t& v) noexcept { if (!can(1u)) return false; v = p[pos++]; return true; }
    bool u32v(uint32_t& v) noexcept { if (!can(4u)) return false; std::memcpy(&v, p + pos, 4u); pos += 4u; return true; }
    bool u64v(uint64_t& v) noexcept { if (!can(8u)) return false; std::memcpy(&v, p + pos, 8u); pos += 8u; return true; }
    bool f64v(double& v) noexcept { if (!can(8u)) return false; std::memcpy(&v, p + pos, 8u); pos += 8u; return true; }
    bool bytes(void* dst, size_t n) noexcept {
        if (!can(n)) return false;
        if (n) std::memcpy(dst, p + pos, n);
        pos += n;
        return true;
    }
    bool str(std::string& out) {
        uint32_t n = 0u;
        if (!u32v(n) || !can(n)) return false;
        out.assign(reinterpret_cast<const char*>(p + pos), n);
        pos += n;
        return true;
    }
    bool mat12(frame::Mat4d& out) noexcept {
        out = frame::Mat4d::identity();
        if (!can(96u)) return false;
        double m[12]{};
        std::memcpy(m, p + pos, 96u);
        pos += 96u;
        // 12-float col-major affine [c0(3), c1(3), c2(3), t(3)]
        out.m[0] = m[0]; out.m[1] = m[1]; out.m[2]  = m[2];  out.m[3]  = 0.0;
        out.m[4] = m[3]; out.m[5] = m[4]; out.m[6]  = m[5];  out.m[7]  = 0.0;
        out.m[8] = m[6]; out.m[9] = m[7]; out.m[10] = m[8];  out.m[11] = 0.0;
        out.m[12]= m[9]; out.m[13]= m[10];out.m[14] = m[11]; out.m[15] = 1.0;
        return true;
    }
};

struct U6aWriter {
    std::vector<uint8_t> buf;
    void tag(const char t[4]) { buf.insert(buf.end(), t, t + 4u); }
    void u8v(uint8_t v) { buf.push_back(v); }
    void u32v(uint32_t v) { uint8_t b[4]; std::memcpy(b, &v, 4u); buf.insert(buf.end(), b, b + 4u); }
    void i32v(int32_t v) { uint8_t b[4]; std::memcpy(b, &v, 4u); buf.insert(buf.end(), b, b + 4u); }
    void u64v(uint64_t v) { uint8_t b[8]; std::memcpy(b, &v, 8u); buf.insert(buf.end(), b, b + 8u); }
    void f64v(double v) { uint8_t b[8]; std::memcpy(b, &v, 8u); buf.insert(buf.end(), b, b + 8u); }
    void raw(const void* src, size_t n) {
        if (!n) return;
        const auto* b = static_cast<const uint8_t*>(src);
        buf.insert(buf.end(), b, b + n);
    }
    void str(std::string_view s) {
        u32v(static_cast<uint32_t>(s.size()));
        raw(s.data(), s.size());
    }
    void pad8() { while (buf.size() & 7u) buf.push_back(0u); }
};

bool readPhysicsConfigMm(U6aReader& r, frame::editor::physics_edit::PhysicsConfigMm& cfg) {
    uint8_t fl = 0u;
    if (!r.u32v(cfg.version) || !r.u8v(fl) ||
        !r.f64v(cfg.defaultMass) ||
        !r.f64v(cfg.gravityMm.x) || !r.f64v(cfg.gravityMm.y) || !r.f64v(cfg.gravityMm.z) ||
        !r.f64v(cfg.damping) || !r.f64v(cfg.stiffness) ||
        !r.f64v(cfg.bendStiffness) || !r.f64v(cfg.followStiffness) ||
        !r.u32v(cfg.substeps) || !r.f64v(cfg.groundYMm)) {
        return false;
    }
    cfg.enabled = (fl & 1u) != 0u;
    cfg.hasGroundY = (fl & 2u) != 0u;
    uint32_t colCnt = 0u;
    if (!r.u32v(colCnt) || !r.canCount(colCnt, 57u)) return false;
    cfg.colliders.resize(colCnt);
    for (uint32_t i = 0u; i < colCnt; ++i) {
        uint8_t kind = 0u;
        if (!r.u8v(kind) ||
            !r.f64v(cfg.colliders[i].aMm.x) || !r.f64v(cfg.colliders[i].aMm.y) || !r.f64v(cfg.colliders[i].aMm.z) ||
            !r.f64v(cfg.colliders[i].bMm.x) || !r.f64v(cfg.colliders[i].bMm.y) || !r.f64v(cfg.colliders[i].bMm.z) ||
            !r.f64v(cfg.colliders[i].radiusMm)) return false;
        cfg.colliders[i].kind = (kind == 1u) ? frame::PhysicsCollider::Kind::Capsule
                              : (kind == 0u ? frame::PhysicsCollider::Kind::Sphere
                                            : static_cast<frame::PhysicsCollider::Kind>(kind));
    }
    uint32_t massCnt = 0u;
    if (!r.u32v(massCnt) || !r.canCount(massCnt, 12u)) return false;
    cfg.masses.resize(massCnt);
    for (uint32_t i = 0u; i < massCnt; ++i) {
        if (!r.str(cfg.masses[i].first) || !r.f64v(cfg.masses[i].second)) return false;
    }
    return true;
}

void writePhysicsConfigMm(U6aWriter& w, const frame::editor::physics_edit::PhysicsConfigMm& cfg) {
    w.u32v(cfg.version);
    w.u8v((cfg.enabled ? 1u : 0u) | (cfg.hasGroundY ? 2u : 0u));
    w.f64v(cfg.defaultMass);
    w.f64v(cfg.gravityMm.x); w.f64v(cfg.gravityMm.y); w.f64v(cfg.gravityMm.z);
    w.f64v(cfg.damping); w.f64v(cfg.stiffness);
    w.f64v(cfg.bendStiffness); w.f64v(cfg.followStiffness);
    w.u32v(cfg.substeps);
    w.f64v(cfg.groundYMm);
    w.u32v(static_cast<uint32_t>(cfg.colliders.size()));
    for (const auto& c : cfg.colliders) {
        w.u8v(static_cast<uint8_t>(c.kind));
        w.f64v(c.aMm.x); w.f64v(c.aMm.y); w.f64v(c.aMm.z);
        w.f64v(c.bMm.x); w.f64v(c.bMm.y); w.f64v(c.bMm.z);
        w.f64v(c.radiusMm);
    }
    w.u32v(static_cast<uint32_t>(cfg.masses.size()));
    for (const auto& [k, m] : cfg.masses) {
        w.str(k);
        w.f64v(m);
    }
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_anim_timeline_v1(uint32_t op,
                                                       double* state12,
                                                       double arg0,
                                                       double arg1,
                                                       uint32_t flags) {
    using namespace frame::editor::anim_edit;
    if (!writableRange(state12, 12u, sizeof(double), alignof(double))) {
        frame::wasm_abi::setLastError("anim_timeline_v1 state12 out of bounds");
        return static_cast<uint32_t>(Status::InvalidArgument);
    }
    if (!std::isfinite(state12[5]) || state12[5] < 0.0 || state12[5] > 4294967295.0 ||
        !std::isfinite(state12[9]) || state12[9] < 0.0 || state12[9] > 4294967295.0) {
        frame::wasm_abi::setLastError("anim_timeline_v1 state12 flags out of range");
        return static_cast<uint32_t>(Status::InvalidArgument);
    }
    TimelineClock c{};
    c.fps          = state12[0];
    c.startFrame   = state12[1];
    c.endFrame     = state12[2];
    c.currentFrame = state12[3];
    c.accumSec     = state12[4];
    c.flags        = static_cast<uint32_t>(state12[5]);
    c.savedFrame   = state12[6];
    c.savedStart   = state12[7];
    c.savedEnd     = state12[8];
    c.savedLoop    = static_cast<uint32_t>(state12[9]);

    PhysicsClockAction phys = PhysicsClockAction::None;
    Status st = Status::Ok;
    std::string err;

    switch (op) {
    case 0u: { // Seek (arg0 = targetFrame, arg1 = fromFrame when flags&1), flags&2 = UI scrub
        if (flags & 2u) {
            st = planScrub(c, arg0, true, phys);
            if (st != Status::Ok) err = "Invalid timeline scrub";
            break;
        }
        const std::optional<double> fromF = (flags & 1u) ? std::optional<double>(arg1) : std::nullopt;
        st = planSeek(c, arg0, fromF, phys, &err);
        break;
    }
    case 1u: { // AdvancePlayback (arg0 = dtSec)
        const bool stepped = advancePlaybackStep(c, arg0, phys);
        st = stepped ? Status::Ok : Status::NoOp;
        break;
    }
    case 2u: { // Play
        applyTimelineTransport(c, TransportOp::Play);
        st = Status::Ok;
        break;
    }
    case 3u: { // Pause
        applyTimelineTransport(c, TransportOp::Pause);
        st = Status::Ok;
        break;
    }
    case 4u: { // SetLoop (flags&1 = enabled)
        applyTimelineTransport(c, TransportOp::SetLoop, (flags & 1u) != 0u);
        st = Status::Ok;
        break;
    }
    case 5u: { // EnterMorphEdit
        st = enterMorphEditClock(c, &err);
        break;
    }
    case 6u: { // ExitMorphEdit
        st = exitMorphEditClock(c, &err);
        break;
    }
    case 7u: { // Evaluate the current frame or integrate a video sample without moving the clock.
        if (!std::isfinite(arg0)) {
            err = "Invalid evaluation frame";
            st = Status::InvalidArgument;
            break;
        }
        phys = physicsAtFrame(arg0, (flags & 1u) != 0u, (c.flags & kClockMorphEdit) != 0u);
        break;
    }
    default:
        err = "Unknown timeline op";
        st = Status::InvalidArgument;
        break;
    }

    if (!err.empty()) frame::wasm_abi::setLastError(err);
    state12[0]  = c.fps;
    state12[1]  = c.startFrame;
    state12[2]  = c.endFrame;
    state12[3]  = c.currentFrame;
    state12[4]  = c.accumSec;
    state12[5]  = static_cast<double>(c.flags);
    state12[6]  = c.savedFrame;
    state12[7]  = c.savedStart;
    state12[8]  = c.savedEnd;
    state12[9]  = static_cast<double>(c.savedLoop);
    state12[10] = static_cast<double>(static_cast<uint32_t>(phys));
    state12[11] = 0.0;
    return static_cast<uint32_t>(st);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_anim_apply_psr_v1(const double* local12,
                                                        uint32_t psrMask,
                                                        const double* psr9,
                                                        double* out12) {
    using namespace frame::editor::anim_edit;
    if (!readableRange(local12, 12u, sizeof(double), alignof(double)) ||
        !readableRange(psr9, 9u, sizeof(double), alignof(double)) ||
        !writableRange(out12, 12u, sizeof(double), alignof(double))) {
        frame::wasm_abi::setLastError("anim_apply_psr_v1 buffer out of bounds");
        return 0u;
    }
    frame::Mat4d loc = frame::Mat4d::identity();
    loc.m[0] = local12[0]; loc.m[1] = local12[1]; loc.m[2]  = local12[2];
    loc.m[4] = local12[3]; loc.m[5] = local12[4]; loc.m[6]  = local12[5];
    loc.m[8] = local12[6]; loc.m[9] = local12[7]; loc.m[10] = local12[8];
    loc.m[12]= local12[9]; loc.m[13]= local12[10];loc.m[14] = local12[11];

    frame::Mat4d res{};
    std::string err;
    const Status st = applyPsrToLocalMm(
        loc, static_cast<uint16_t>(psrMask & 0x1FFu),
        {psr9[0], psr9[1], psr9[2]},
        {psr9[3], psr9[4], psr9[5]},
        {psr9[6], psr9[7], psr9[8]},
        res, &err);
    if (st != Status::Ok) {
        frame::wasm_abi::setLastError(err.empty() ? "Invalid animated PSR transform" : err);
        return 0u;
    }
    out12[0] = res.m[0]; out12[1] = res.m[1]; out12[2]  = res.m[2];
    out12[3] = res.m[4]; out12[4] = res.m[5]; out12[5]  = res.m[6];
    out12[6] = res.m[8]; out12[7] = res.m[9]; out12[8]  = res.m[10];
    out12[9] = res.m[12];out12[10]= res.m[13];out12[11] = res.m[14];
    return 1u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_anim_plan_key_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::anim_edit;
    if (!ptr || bytes < 96u || !readableRange(ptr, bytes, 1u, 1u)) {
        frame::wasm_abi::setLastError("Malformed ANKP packet");
        return 0u;
    }
    U6aReader r{ptr, bytes, 0u};
    uint32_t opKind = 0u, flags = 0u, axisMask = 0u, keyCounts[3]{};
    uint8_t dims = 0u, tk = 0u, interp = 0u, sideOrCmd = 0u;
    uint64_t reserved = 0u;
    KeyEditRequest req{};
    if (!r.tag("ANKP") || !r.u32v(opKind) || !r.u32v(flags) ||
        !r.u8v(dims) || !r.u8v(tk) || !r.u8v(interp) || !r.u8v(sideOrCmd) ||
        !r.f64v(req.frame) || !r.f64v(req.endFrame) ||
        !r.f64v(req.minVal) || !r.f64v(req.maxVal) ||
        !r.f64v(req.values[0]) || !r.f64v(req.values[1]) || !r.f64v(req.values[2]) ||
        !r.u32v(axisMask) ||
        !r.u32v(keyCounts[0]) || !r.u32v(keyCounts[1]) || !r.u32v(keyCounts[2]) ||
        !r.u64v(reserved) || opKind > 5u) {
        frame::wasm_abi::setLastError("Malformed ANKP header");
        return 0u;
    }
    req.op                = static_cast<KeyOp>(opKind);
    req.dims              = dims;
    req.trackKind         = (tk <= 2u) ? static_cast<frame::anim::TrackKind>(tk) : frame::anim::TrackKind::Number;
    req.interp            = (interp <= 2u) ? static_cast<frame::anim::KeyMode>(interp) : frame::anim::KeyMode::Hard;
    req.hasExplicitInterp = (flags & 1u) != 0u;
    req.isPsr             = (flags & 2u) != 0u;
    req.isMorphPoseTrack  = (flags & 4u) != 0u;
    req.checkPsrWorld     = (flags & 8u) != 0u;
    req.morphEditActive   = (flags & 16u) != 0u;
    req.hasRangeBounds    = (flags & 32u) != 0u;
    req.independent       = (flags & 64u) != 0u;
    req.psrGroup          = static_cast<uint8_t>((flags >> 8) & 3u);
    req.isOut             = (sideOrCmd & 1u) != 0u;
    req.tangentCmd        = sideOrCmd;
    req.axisMask          = axisMask;
    if (flags & 128u) {
        req.hasBaseVals = true;
        if (!r.f64v(req.baseVals[0]) || !r.f64v(req.baseVals[1]) || !r.f64v(req.baseVals[2])) {
            frame::wasm_abi::setLastError("Truncated ANKP baseVals");
            return 0u;
        }
    }
    if (req.checkPsrWorld) {
        if (!r.mat12(req.localMm) || !r.mat12(req.parentWorldMm)) {
            frame::wasm_abi::setLastError("Truncated ANKP PSR frames");
            return 0u;
        }
    }
    const uint64_t totalKeys = static_cast<uint64_t>(keyCounts[0]) + keyCounts[1] + keyCounts[2];
    if (totalKeys > (r.len - r.pos) / sizeof(frame::anim::AxisKey)) {
        frame::wasm_abi::setLastError("Truncated ANKP AxisKeys");
        return 0u;
    }
    std::vector<frame::anim::AxisKey> axes[3];
    for (int a = 0; a < 3; ++a) {
        axes[a].resize(keyCounts[a]);
        if (keyCounts[a] && !r.bytes(axes[a].data(), keyCounts[a] * sizeof(frame::anim::AxisKey))) {
            frame::wasm_abi::setLastError("Truncated ANKP AxisKeys");
            return 0u;
        }
        if (!validAxisKeys(axes[a])) {
            frame::wasm_abi::setLastError("Unsorted or invalid ANKP AxisKeys");
            return 0u;
        }
    }
    if (r.pos != r.len) {
        frame::wasm_abi::setLastError("Trailing ANKP bytes");
        return 0u;
    }

    KeyEditResult res{};
    std::string err;
    const Status st = planKeyEdit(req, axes, res, &err);

    U6aWriter w;
    w.tag("ANKO");
    w.u32v(static_cast<uint32_t>(st));
    w.u32v(static_cast<uint32_t>(axes[0].size()));
    w.u32v(static_cast<uint32_t>(axes[1].size()));
    w.u32v(static_cast<uint32_t>(axes[2].size()));
    w.u32v(res.changedMask);
    w.f64v(res.nextEndFrame);
    w.str(err);
    w.pad8();
    for (int a = 0; a < 3; ++a) {
        if (!axes[a].empty()) w.raw(axes[a].data(), axes[a].size() * sizeof(frame::anim::AxisKey));
    }
    return frame::wasm_abi::storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_anim_timed_graph_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::anim_edit;
    if (!ptr || bytes < 64u || !readableRange(ptr, bytes, 1u, 1u)) {
        frame::wasm_abi::setLastError("Malformed ANTG packet");
        return 0u;
    }
    U6aReader r{ptr, bytes, 0u};
    uint32_t mode = 0u, nodeCount = 0u, reqCount = 0u, trackCount = 0u, sampleCount = 0u, flags = 0u, cameraSlot = 0u;
    double timeSecOrFrame = 0.0, fps = 60.0, startFrame = 0.0, endFrame = 120.0;
    if (!r.tag("ANTG") || !r.u32v(mode) || !r.u32v(nodeCount) || !r.u32v(reqCount) ||
        !r.u32v(trackCount) || !r.u32v(sampleCount) || !r.u32v(flags) || !r.u32v(cameraSlot) ||
        !r.f64v(timeSecOrFrame) || !r.f64v(fps) || !r.f64v(startFrame) || !r.f64v(endFrame) ||
        mode > static_cast<uint32_t>(TimedGraphMode::MotionPath)) {
        frame::wasm_abi::setLastError("Malformed ANTG header");
        return 0u;
    }
    const bool compactNodes = (flags & 4u) != 0u;
    if (compactNodes && mode != 2u) {
        frame::wasm_abi::setLastError("Compact ANTG nodes require cameraLock mode");
        return 0u;
    }
    const bool projectTicks = (flags & 8u) != 0u;
    frame::editor::view::OrbitProjection view{};
    if (projectTicks) {
        double v[16];
        for (double& value : v) {
            if (!r.f64v(value) || !std::isfinite(value)) {
                frame::wasm_abi::setLastError("Malformed motion viewport");
                return 0u;
            }
        }
        if (mode != static_cast<uint32_t>(TimedGraphMode::MotionPath) ||
            v[0] < 0 || v[0] > 3 || std::trunc(v[0]) != v[0] ||
            !(v[9] > 0 && v[13] > 0 && v[14] > 0 && v[15] > 0)) {
            frame::wasm_abi::setLastError("Invalid motion viewport");
            return 0u;
        }
        const auto kind = static_cast<uint8_t>(v[0]);
        view = {frame::editor::view::computeViewBasis(kind, v[1], v[2], kind ? 0.0 : v[3]),
                {v[6], v[7], v[8]}, v[4], v[5], 1.0 / v[9], v[14], v[15], kind != 0,
                {v[10], v[11], v[12]}, v[13]};
    }
    const size_t nodeStride = compactNodes ? 16u : 208u;
    if (!r.canCount(nodeCount, nodeStride)) { frame::wasm_abi::setLastError("Truncated ANTG nodes"); return 0u; }
    std::vector<TimedGraphNode> nodes(nodeCount);
    for (uint32_t i = 0u; i < nodeCount; ++i) {
        if (!r.u32v(nodes[i].parent) || !r.u32v(nodes[i].targetSlot) ||
            !r.u32v(nodes[i].flags) || !r.u32v(nodes[i].reserved)) {
            frame::wasm_abi::setLastError("Truncated ANTG node");
            return 0u;
        }
        if (!compactNodes && (!r.mat12(nodes[i].localMm) || !r.mat12(nodes[i].pivotMm))) {
            frame::wasm_abi::setLastError("Truncated ANTG node");
            return 0u;
        }
    }
    if (!r.canCount(reqCount, 4u)) { frame::wasm_abi::setLastError("Truncated ANTG reqSlots"); return 0u; }
    std::vector<uint32_t> reqSlots(reqCount);
    for (uint32_t i = 0u; i < reqCount; ++i) {
        if (!r.u32v(reqSlots[i])) { frame::wasm_abi::setLastError("Truncated ANTG reqSlot"); return 0u; }
    }
    if (reqCount & 1u) {
        uint32_t pad = 0u;
        if (!r.u32v(pad)) { frame::wasm_abi::setLastError("Truncated ANTG reqSlot pad"); return 0u; }
    }
    std::vector<frame::anim::AxisKey> trackKeyStorage;
    std::vector<TimedGraphAxisTrack> tracks;
    if (!readTimedTracks({r.p + r.pos, r.len - r.pos}, trackCount, nodeCount, tracks, trackKeyStorage)) {
        frame::wasm_abi::setLastError("Invalid ANTG tracks");
        return 0u;
    }

    TimedGraphRequest req{};
    req.mode            = static_cast<TimedGraphMode>(mode);
    req.tickView        = projectTicks ? &view : nullptr;
    if (flags & 16u) {
        if (req.mode != TimedGraphMode::MotionPath || projectTicks || sampleCount || !std::isfinite(timeSecOrFrame)) {
            frame::wasm_abi::setLastError("Invalid motion control frame");
            return 0u;
        }
        req.markerFrames = std::span(&timeSecOrFrame, 1);
    }
    req.morphEditActive = (flags & 1u) != 0u;
    req.hasSampleFrame  = (flags & 2u) != 0u;
    req.timeSecOrFrame  = timeSecOrFrame;
    req.fps             = fps;
    req.startFrame      = startFrame;
    req.endFrame        = endFrame;
    req.sampleCount     = sampleCount;
    req.cameraSlot      = cameraSlot;
    req.nodes           = nodes;
    req.requestedSlots  = reqSlots;
    req.tracks          = tracks;

    TimedGraphResult res{};
    std::string err;
    const Status st = evaluateTimedGraph(req, res, &err);

    U6aWriter w;
    w.tag("ANTO");
    w.u32v(static_cast<uint32_t>(st));
    w.str(err);
    w.pad8();
    if (st == Status::Ok) {
        if (req.mode == TimedGraphMode::SampleTransforms) {
            w.f64v(res.evaluatedFrame);
            w.u32v(static_cast<uint32_t>(res.worldsMm.size()));
            w.u32v(0u);
            for (const auto& m : res.worldsMm) w.raw(m.m, 16u * sizeof(double));
        } else if (req.mode == TimedGraphMode::AuthorFrame) {
            if (!res.pose) { frame::wasm_abi::setLastError("Missing authoring pose"); return 0u; }
            w.raw(res.pose->local.m, 16u * sizeof(double));
            w.raw(res.pose->parent.m, 16u * sizeof(double));
        } else if (req.mode == TimedGraphMode::Trajectory || req.mode == TimedGraphMode::MotionPath) {
            static_assert(sizeof(frame::Vec3d) == 3 * sizeof(double));
            static_assert(sizeof(TrajectoryKeySample) == 13 * sizeof(double));
            w.u32v(res.hasSample ? 1u : 0u);
            w.u32v(static_cast<uint32_t>(res.trajectorySamples.size()));
            w.u32v(static_cast<uint32_t>(res.trajectoryKeys.size()));
            w.u32v(static_cast<uint32_t>(res.ticks.size()));
            w.raw(&res.sampleLocal, sizeof(frame::Vec3d));
            w.raw(&res.sampleWorld, sizeof(frame::Vec3d));
            w.raw(res.trajectorySamples.data(), res.trajectorySamples.size() * sizeof(frame::Vec3d));
            for (size_t i = 0; i < res.trajectoryKeys.size(); ++i) {
                w.raw(&res.trajectoryKeys[i], sizeof(TrajectoryKeySample));
                if (req.mode == TimedGraphMode::MotionPath) {
                    const auto ends = res.worldHandles(i);
                    w.raw(&ends.in, sizeof(frame::Vec3d));
                    w.raw(&ends.out, sizeof(frame::Vec3d));
                    if (!projectTicks) w.raw(res.keyParents[i].m, 16u * sizeof(double));
                }
            }
            w.raw(res.ticks.data(), res.ticks.size() * sizeof(frame::Vec3d));
        } else {
            w.u32v(res.cameraOwned ? 1u : 0u);
            w.u32v(static_cast<uint32_t>(res.cameraDriverSlots.size()));
            for (uint32_t sl : res.cameraDriverSlots) w.u32v(sl);
        }
    }
    return frame::wasm_abi::storeBytesResult(std::move(w.buf));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_curves_view_v1(uint32_t* state8,
                                                     uint32_t openChannels,
                                                     uint32_t reqMask,
                                                     const uint32_t* reqAxes,
                                                     uint32_t reqAxesCount) {
    using namespace frame::editor::anim_edit;
    if (!writableRange(state8, 8u, sizeof(uint32_t), alignof(uint32_t))) {
        frame::wasm_abi::setLastError("curves_view_v1 state8 out of bounds");
        return static_cast<uint32_t>(Status::InvalidArgument);
    }
    if (reqAxesCount > 0u && !readableRange(reqAxes, reqAxesCount, sizeof(uint32_t), alignof(uint32_t))) {
        frame::wasm_abi::setLastError("curves_view_v1 reqAxes out of bounds");
        return static_cast<uint32_t>(Status::InvalidArgument);
    }
    CurvesViewState st{};
    st.open         = state8[0] != 0u;
    st.mode         = static_cast<uint8_t>(state8[1] & 3u);
    st.axes         = {state8[2], state8[3], state8[4]};
    st.depAxisCount = std::min(state8[5], 3u);
    st.fit          = state8[6] != 0u;

    CurvesViewRequest req{};
    req.hasOpen = (reqMask & 1u) != 0u;
    req.open    = (reqMask & 2u) != 0u;
    req.hasMode = (reqMask & 4u) != 0u;
    req.mode    = static_cast<uint8_t>((reqMask >> 3) & 3u);
    req.hasAxes = (reqMask & 32u) != 0u;
    if (req.hasAxes && reqAxesCount > 0u) req.axes = {reqAxes, reqAxesCount};
    req.fit     = (reqMask & 64u) != 0u;
    if (const auto axis = reqMask >> 7) req.cycleAxis = axis - 1u;

    std::string err;
    const Status rc = planCurvesView(st, openChannels, req, &err);
    if (!err.empty()) frame::wasm_abi::setLastError(err);
    state8[0] = st.open ? 1u : 0u;
    state8[1] = st.mode;
    state8[2] = st.axes[0];
    state8[3] = st.axes[1];
    state8[4] = st.axes[2];
    state8[5] = st.depAxisCount;
    state8[6] = st.fit ? 1u : 0u;
    state8[7] = (rc == Status::Ok) ? 1u : 0u;
    return static_cast<uint32_t>(rc);
}

namespace {

struct CagePhysics {
    frame::SplinePhysicsTag tag;
    frame::PhysicsSolve trial;
    std::vector<double> committed;
    bool configured = false;
    frame::XpbdStatus state = frame::XpbdStatus::Invalid;
    struct {
        double step, kinetic, displacement;
        const float* values;
    } result{};
};

std::unordered_map<uint32_t, CagePhysics> physicsCages;
uint32_t nextCage = 0;

uint32_t physicsError(const char* detail) {
    frame::wasm_abi::setLastError(detail);
    return 0;
}

CagePhysics* lookupCage(uint32_t handle) {
    const auto entry = physicsCages.find(handle);
    return entry == physicsCages.end() ? nullptr : &entry->second;
}

} // namespace

// Only immutable rest data crosses the boundary at cage creation. The graph,
// velocities and speculative output stay inside the core until release.
FRAME_WASM_EXPORT uint32_t frame_wasm_physics_create(const frame::Vec3d* rest, uint32_t n,
    const std::array<uint32_t, 2>* endpoints, uint32_t m, const double* handles) {
    using Edge = std::array<uint32_t, 2>;
    static_assert(sizeof(Edge) == 8 && sizeof(frame::Vec3d) == 24);
    if (!readableRange(rest, n, sizeof(frame::Vec3d), alignof(frame::Vec3d)) ||
        !readableRange(endpoints, m, sizeof(Edge), alignof(Edge)) ||
        !readableRange(handles, m, 6 * sizeof(double), alignof(double)))
        return physicsError("Invalid physics cage layout");
    auto budget = frame::ExpansionBudget::forRequest(uint64_t(n) * 24 + uint64_t(m) * 56);
    std::vector<Edge> edges;
    std::vector<double> controls;
    CagePhysics instance;
    if (!budget.reserve(edges, m) || !budget.reserve(controls, uint64_t(m) * 6) ||
        !budget.reserve(instance.committed, uint64_t(n) * 3))
        return physicsError("Cannot allocate physics cage");
    if (m) {
        edges.assign(endpoints, endpoints + m);
        controls.assign(handles, handles + 6 * m);
    }
    if (!instance.tag.initialize({rest, n}, std::move(edges), std::move(controls)))
        return physicsError("Invalid physics topology");
    instance.committed = instance.tag.restPos;
    do { ++nextCage; } while (!nextCage || physicsCages.contains(nextCage));
    physicsCages.emplace(nextCage, std::move(instance));
    return nextCage;
}

// mode 0 advances a synchronous frame, 1 starts cooperative work, 2 resumes it.
FRAME_WASM_EXPORT uint32_t frame_wasm_physics_run(uint32_t handle, uint32_t mode, double dt,
                                                  double steps, const double* targets) {
    using frame::XpbdStatus;
    auto* p = lookupCage(handle);
    if (!p || !p->configured || mode > 2) return physicsError("Inactive physics cage");
    auto& job = p->trial;
    if (mode == 2) {
        if (p->state != XpbdStatus::Pending) return physicsError("No pending physics job");
    } else {
        if (p->state != XpbdStatus::Invalid) return physicsError("Physics cage is busy");
        if (targets && !readableRange(targets, p->committed.size(), sizeof(double), alignof(double)))
            return physicsError("Missing physics goals");
        if (!job.begin(p->tag, dt, steps, true)) return physicsError("Invalid physics request");
        job.position = p->committed;
        if (targets) {
            job.targets.assign(targets, targets + job.position.size());
            job.followDisplay = true;
        }
    }
    do {
        p->state = job.advance(p->tag, mode != 0);
    } while (!mode && p->state == XpbdStatus::Pending);
    if (p->state == XpbdStatus::Invalid) return physicsError("Invalid numeric physics state");
    return static_cast<uint32_t>(p->state);
}

// The display pointer is borrowed until the next operation on this cage.
// Cancel discards the speculative result without changing the integrator state.
FRAME_WASM_EXPORT uint32_t frame_wasm_physics_end(uint32_t handle, uint32_t action) {
    using frame::XpbdStatus;
    if (action == 3) return static_cast<uint32_t>(physicsCages.erase(handle));
    auto* p = lookupCage(handle);
    if (!p) return physicsError("Unknown physics cage");
    auto& tag = p->tag;
    auto& trial = p->trial;
    switch (action) {
    case 0:
        p->state = XpbdStatus::Invalid;
        return 1;
    case 1:
        if (p->state != XpbdStatus::Stationary && p->state != XpbdStatus::Done)
            return physicsError("Incomplete physics step");
        trial.commit(tag);
        p->committed.swap(trial.position);
        break;
    case 2: {
        const uint64_t size = uint64_t(tag.restPos.size()) + tag.restHandles.size();
        auto budget = frame::ExpansionBudget::forRequest(size * sizeof(float));
        if (!budget.reserve(trial.display, size)) return physicsError("Cannot restore physics cage");
        trial.display.resize(static_cast<size_t>(size));
        auto out = std::copy(tag.restPos.begin(), tag.restPos.end(), trial.display.begin());
        std::copy(tag.restHandles.begin(), tag.restHandles.end(), out);
        p->committed = tag.restPos;
        tag.resetMotion();
        break;
    }
    default:
        return physicsError("Unknown physics operation");
    }
    p->state = XpbdStatus::Invalid;
    p->result = {static_cast<double>(tag.simStep), tag.lastKinetic, tag.lastMaxDisp, trial.display.data()};
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&p->result));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_physics_plan_v1(const uint8_t* ptr, uint32_t bytes) {
    using namespace frame::editor::physics_edit;
    if (!ptr || bytes < 12u || !readableRange(ptr, bytes, 1u, 1u)) {
        frame::wasm_abi::setLastError("Malformed PHPL packet");
        return 0u;
    }
    U6aReader r{ptr, bytes, 0u};
    uint32_t op = 0u, flags = 0u;
    if (!r.tag("PHPL") || !r.u32v(op) || !r.u32v(flags)) {
        frame::wasm_abi::setLastError("Malformed PHPL header");
        return 0u;
    }

    U6aWriter w;
    w.tag("PHPX");
    std::string err;

    if (op == 0u) { // Configure
        std::optional<PhysicsConfigMm> before;
        if (flags & 1u) {
            PhysicsConfigMm b{};
            if (!readPhysicsConfigMm(r, b)) { frame::wasm_abi::setLastError("Truncated PHPL before config"); return 0u; }
            before = std::move(b);
        }
        const bool hasCage = (flags & 2u) != 0u;
        uint32_t patchMask = 0u;
        if (!r.u32v(patchMask)) { frame::wasm_abi::setLastError("Truncated PHPL patchMask"); return 0u; }
        PhysicsConfigurePatch patch{};
        patch.remove         = (patchMask & (1u << 0)) != 0u;
        patch.hasEnabled     = (patchMask & (1u << 1)) != 0u;
        patch.enabled        = (patchMask & (1u << 2)) != 0u;
        patch.hasDefaultMass = (patchMask & (1u << 3)) != 0u;
        patch.hasGravity     = (patchMask & (1u << 4)) != 0u;
        patch.hasDamping     = (patchMask & (1u << 5)) != 0u;
        patch.hasStiffness   = (patchMask & (1u << 6)) != 0u;
        patch.hasBendStiff   = (patchMask & (1u << 7)) != 0u;
        patch.hasFollowStiff = (patchMask & (1u << 8)) != 0u;
        patch.hasSubsteps    = (patchMask & (1u << 9)) != 0u;
        patch.hasGroundY     = (patchMask & (1u << 10)) != 0u;
        patch.groundYIsNull  = (patchMask & (1u << 11)) != 0u;
        patch.hasColliders   = (patchMask & (1u << 12)) != 0u;
        if (patch.hasDefaultMass && !r.f64v(patch.defaultMass)) { frame::wasm_abi::setLastError("Truncated PHPL defaultMass"); return 0u; }
        if (patch.hasGravity && (!r.f64v(patch.gravityMm.x) || !r.f64v(patch.gravityMm.y) || !r.f64v(patch.gravityMm.z))) { frame::wasm_abi::setLastError("Truncated PHPL gravity"); return 0u; }
        if (patch.hasDamping && !r.f64v(patch.damping)) { frame::wasm_abi::setLastError("Truncated PHPL damping"); return 0u; }
        if (patch.hasStiffness && !r.f64v(patch.stiffness)) { frame::wasm_abi::setLastError("Truncated PHPL stiffness"); return 0u; }
        if (patch.hasBendStiff && !r.f64v(patch.bendStiffness)) { frame::wasm_abi::setLastError("Truncated PHPL bendStiffness"); return 0u; }
        if (patch.hasFollowStiff && !r.f64v(patch.followStiffness)) { frame::wasm_abi::setLastError("Truncated PHPL followStiffness"); return 0u; }
        if (patch.hasSubsteps && !r.f64v(patch.substepsRaw)) { frame::wasm_abi::setLastError("Truncated PHPL substeps"); return 0u; }
        if (patch.hasGroundY && !patch.groundYIsNull && !r.f64v(patch.groundYMm)) { frame::wasm_abi::setLastError("Truncated PHPL groundY"); return 0u; }
        if (patch.hasColliders) {
            uint32_t colCnt = 0u;
            if (!r.u32v(colCnt) || !r.canCount(colCnt, 57u)) { frame::wasm_abi::setLastError("Truncated PHPL colliders"); return 0u; }
            patch.colliders.resize(colCnt);
            for (uint32_t i = 0u; i < colCnt; ++i) {
                uint8_t kind = 0u;
                if (!r.u8v(kind) ||
                    !r.f64v(patch.colliders[i].aMm.x) || !r.f64v(patch.colliders[i].aMm.y) || !r.f64v(patch.colliders[i].aMm.z) ||
                    !r.f64v(patch.colliders[i].bMm.x) || !r.f64v(patch.colliders[i].bMm.y) || !r.f64v(patch.colliders[i].bMm.z) ||
                    !r.f64v(patch.colliders[i].radiusMm)) { frame::wasm_abi::setLastError("Truncated PHPL collider"); return 0u; }
                patch.colliders[i].kind = (kind == 1u) ? frame::PhysicsCollider::Kind::Capsule
                                        : (kind == 0u ? frame::PhysicsCollider::Kind::Sphere
                                                      : static_cast<frame::PhysicsCollider::Kind>(kind));
            }
        }
        if (r.pos != r.len) { frame::wasm_abi::setLastError("Trailing PHPL configure bytes"); return 0u; }
        PhysicsConfigPlan plan{};
        const Status st = planPhysicsConfigure(before, hasCage, patch, plan, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.u8v(plan.removed ? 1u : 0u);
        w.str(err);
        if (st == Status::Ok && !plan.removed) writePhysicsConfigMm(w, plan.next);
        return frame::wasm_abi::storeBytesResult(std::move(w.buf));
    }

    if (op == 1u) { // SetMasses
        std::optional<PhysicsConfigMm> before;
        if (flags & 1u) {
            PhysicsConfigMm b{};
            if (!readPhysicsConfigMm(r, b)) { frame::wasm_abi::setLastError("Truncated PHPL setMasses before"); return 0u; }
            before = std::move(b);
        }
        uint32_t vc = 0u;
        if (!r.u32v(vc) || !r.canCount(vc, 4u)) { frame::wasm_abi::setLastError("Truncated PHPL cageVerts"); return 0u; }
        std::vector<std::string> cageVerts(vc);
        std::vector<std::string_view> cageViews;
        cageViews.reserve(vc);
        for (uint32_t i = 0u; i < vc; ++i) {
            if (!r.str(cageVerts[i])) { frame::wasm_abi::setLastError("Truncated PHPL cageVert"); return 0u; }
            cageViews.push_back(cageVerts[i]);
        }
        PhysicsMassPatch patch{};
        patch.replace        = (flags & 2u) != 0u;
        patch.hasDefaultMass = (flags & 4u) != 0u;
        if (patch.hasDefaultMass && !r.f64v(patch.defaultMass)) { frame::wasm_abi::setLastError("Truncated PHPL defaultMass"); return 0u; }
        uint32_t mc = 0u;
        if (!r.u32v(mc) || !r.canCount(mc, 12u)) { frame::wasm_abi::setLastError("Truncated PHPL masses"); return 0u; }
        patch.masses.resize(mc);
        for (uint32_t i = 0u; i < mc; ++i) {
            if (!r.str(patch.masses[i].first) || !r.f64v(patch.masses[i].second)) { frame::wasm_abi::setLastError("Truncated PHPL mass entry"); return 0u; }
        }
        if (r.pos != r.len) { frame::wasm_abi::setLastError("Trailing PHPL masses bytes"); return 0u; }
        PhysicsConfigPlan plan{};
        const Status st = planPhysicsSetMasses(before, cageViews, patch, plan, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.u32v(plan.dynamicCount);
        w.u32v(plan.pinnedCount);
        w.str(err);
        if (st == Status::Ok) writePhysicsConfigMm(w, plan.next);
        return frame::wasm_abi::storeBytesResult(std::move(w.buf));
    }

    if (op == 2u) { // PlanStep
        uint64_t curStep = 0u;
        double reqSteps = 1.0, dt = 1.0 / 60.0;
        if (!r.u64v(curStep) || !r.f64v(reqSteps) || !r.f64v(dt) || r.pos != r.len) {
            frame::wasm_abi::setLastError("Malformed PHPL step payload");
            return 0u;
        }
        PhysicsStepPlan plan{};
        const Status st = planPhysicsStep(curStep, (flags & 1u) != 0u, reqSteps, dt, plan, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.u64v(plan.steps);
        w.f64v(plan.dt);
        w.str(err);
        return frame::wasm_abi::storeBytesResult(std::move(w.buf));
    }

    if (op == 3u) { // ValidateConfig
        PhysicsConfigMm cfg{};
        if (!readPhysicsConfigMm(r, cfg) || r.pos != r.len) {
            frame::wasm_abi::setLastError("Malformed PHPL validate payload");
            return 0u;
        }
        const Status st = validatePhysicsConfig(cfg, &err);
        w.u32v(static_cast<uint32_t>(st));
        w.str(err);
        return frame::wasm_abi::storeBytesResult(std::move(w.buf));
    }

    if (op == 4u) { // Ordered cage masses and counts
        PhysicsConfigMm cfg;
        if ((flags & 1u) && !readPhysicsConfigMm(r, cfg)) {
            frame::wasm_abi::setLastError("Truncated PHPL counts config");
            return 0u;
        }
        uint32_t vc = 0u, handle = 0;
        if (((flags & 2u) && (!r.u32v(handle) || !handle)) || !r.u32v(vc) || !r.canCount(vc, 4u)) {
            frame::wasm_abi::setLastError("Truncated PHPL counts vertIds");
            return 0u;
        }
        std::vector<std::string> vertStrings(vc);
        std::vector<std::string_view> vids;
        vids.reserve(vc);
        for (uint32_t i = 0u; i < vc; ++i) {
            if (!r.str(vertStrings[i])) {
                frame::wasm_abi::setLastError("Truncated PHPL counts vertId");
                return 0u;
            }
            vids.push_back(vertStrings[i]);
        }
        if (r.pos != r.len) {
            frame::wasm_abi::setLastError("Trailing PHPL counts bytes");
            return 0u;
        }
        auto* p = handle ? lookupCage(handle) : nullptr;
        if (handle && (!p || p->state != frame::XpbdStatus::Invalid || vc != p->tag.particleCount() ||
                       validatePhysicsConfig(cfg) != Status::Ok))
            return physicsError("Invalid physics binding");
        const auto sum = summarizePhysicsCounts(cfg, vids, p ? &p->tag.vertexMasses : nullptr);
        if (p) {
            applyConfiguration(p->tag, std::move(cfg), 1.);
            p->configured = true;
        }
        w.u32v(0u);
        w.u32v(sum.vertexCount);
        w.u32v(sum.dynamicVertices);
        w.u32v(sum.pinnedVertices);
        return frame::wasm_abi::storeBytesResult(std::move(w.buf));
    }

    frame::wasm_abi::setLastError("Invalid PHPL op");
    return 0u;
}

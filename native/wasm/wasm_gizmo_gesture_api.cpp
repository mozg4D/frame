#include "frame_wasm_abi.hpp"

#include "editor/gesture_session.hpp"
#include "editor/navigation_index.hpp"
#include "editor/gizmo_math.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace {

using namespace frame;
using namespace frame::wasm_abi;
using namespace frame::editor;
using namespace frame::editor::gizmo_math;

struct BinReader {
    const u8* data = nullptr;
    size_t    size = 0;
    size_t    pos  = 0;

    bool has(size_t n) const noexcept { return n <= size && pos <= size - n; }
    bool expectTag(const char tag[4]) noexcept {
        if (!has(4u)) return false;
        const bool ok = std::memcmp(data + pos, tag, 4u) == 0;
        pos += 4u;
        return ok;
    }
    bool u8v(u8& out) noexcept { if (!has(1u)) return false; out = data[pos++]; return true; }
    bool i32v(i32& out) noexcept { if (!has(4u)) return false; std::memcpy(&out, data + pos, 4u); pos += 4u; return true; }
    bool f32v(f32& out) noexcept { if (!has(4u)) return false; std::memcpy(&out, data + pos, 4u); pos += 4u; return true; }
    bool f64v(f64& out) noexcept { if (!has(8u)) return false; std::memcpy(&out, data + pos, 8u); pos += 8u; return true; }
    bool vec3(Vec3d& out) noexcept { return f64v(out.x) && f64v(out.y) && f64v(out.z); }
};

struct BinWriter {
    std::vector<u8> buf;
    void tag(const char t[4]) { buf.insert(buf.end(), t, t + 4u); }
    void u8v(u8 v) { buf.push_back(v); }
    void u32v(u32 v) {
        const size_t at = buf.size();
        buf.resize(at + 4u);
        std::memcpy(buf.data() + at, &v, 4u);
    }
    void i32v(i32 v) {
        const size_t at = buf.size();
        buf.resize(at + 4u);
        std::memcpy(buf.data() + at, &v, 4u);
    }
    void f32v(f32 v) {
        const size_t at = buf.size();
        buf.resize(at + 4u);
        std::memcpy(buf.data() + at, &v, 4u);
    }
    void f64v(f64 v) {
        const size_t at = buf.size();
        buf.resize(at + 8u);
        std::memcpy(buf.data() + at, &v, 8u);
    }
    void str(std::string_view s) {
        u32v(static_cast<u32>(s.size()));
        if (!s.empty()) buf.insert(buf.end(), s.begin(), s.end());
    }
    void mat4(const Mat4d& m) {
        for (int i = 0; i < 16; ++i) f64v(m.m[i]);
    }
};

} // namespace

// Zero-alloc in-place 6-plane homogeneous marquee segment clipper (32 f64 = 256 bytes at ioPtr).
FRAME_WASM_EXPORT uint32_t frame_wasm_marquee_clip_6p_v1(uint32_t ioPtr) {
    const auto* d = reinterpret_cast<const f64*>(static_cast<uintptr_t>(ioPtr));
    if (!readableRange(d, 32u, sizeof(f64))) return 0u;
    const std::array<f64, 4> a{d[0], d[1], d[2], d[3]};
    const std::array<f64, 4> b{d[4], d[5], d[6], d[7]};
    std::array<std::array<f64, 4>, 6> planes{};
    for (int p = 0; p < 6; ++p) {
        const int base = 8 + p * 4;
        planes[static_cast<size_t>(p)] = {d[base + 0], d[base + 1], d[base + 2], d[base + 3]};
    }
    return clipSegmentTo6Planes(a, b, planes) ? 1u : 0u;
}

// Two boxes survive a page boundary (the display and any unfinished segment).
// Each padded [count, xyz...] row compacts in place to six doubles. A negative
// count carries the last row over to the next page, even for very long curves.
FRAME_WASM_EXPORT u32 frame_wasm_spline_bounds_v1(f64* page, u32 words, u32 append) {
    view::SplineSampleBounds state;
    static_assert(sizeof(state) == 12*sizeof(f64));
    if (append > 1 || words < 12 || !readableRange(page, words, sizeof(f64), alignof(f64)))
        return UINT32_MAX;
    const auto stride = [](u32 n) { return std::max(6u, 1u + n*3u); };
    for (u32 i = 12; i < words;) {
        const f64 n = std::abs(page[i]);
        if (!(n <= (words-i-1)/3 && n == std::trunc(n))) return UINT32_MAX;
        const u32 step = stride(static_cast<u32>(n));
        if (step > words-i || (page[i] < 0 && step != words-i)) return UINT32_MAX;
        i += step;
    }
    if (append) std::memcpy(&state, page, sizeof(state));
    u32 count = 0;
    for (u32 i = 12; i < words;) {
        const f64 length = page[i];
        const u32 n = static_cast<u32>(std::abs(length));
        const f64* p = page+i+1;
        for (u32 j = 0; j < n; ++j, p += 3) state.include({p[0],p[1],p[2]});
        if (length < 0) break;
        const auto row = state.finishSegment();
        std::memcpy(page+12+6*count++, &row, sizeof(row));
        i += stride(n);
    }
    std::memcpy(page, &state, sizeof(state));
    return count;
}

// A relocation-safe view of one contiguous allocation. The caller writes
// the input boxes at the front and consumes the ordered row IDs at the end.
// All internal references are indices. No allocation spans a document lifetime.
FRAME_WASM_EXPORT u32 frame_wasm_navigation_index_v1(view::SpatialBox* boxes, u32 n, u32 op,
                                                      f64* arg, u32 changed) {
    using Tree = view::NavigationIndex;
    using Box = view::SpatialBox;
    using Projection = view::SplineProjection;
    using Volume = view::ViewVolume;
    static_assert(sizeof(Box) == 6*sizeof(f64) && sizeof(Projection) == 24*sizeof(f64));
    const auto read = [&](auto& value) {
        if (!readableRange(arg, sizeof(value), 1, alignof(f64))) return false;
        std::memcpy(static_cast<void*>(&value), arg, sizeof(value));
        return true;
    };
    if (op == 6) {
        Projection p;
        if (!read(p) || !readableRange(boxes, 1, sizeof(Box), alignof(Box))) return UINT32_MAX;
        const auto r = p.project(*boxes);
        arg[0] = r.lo.x; arg[1] = r.lo.y; arg[2] = r.hi.x; arg[3] = r.hi.y;
        return static_cast<u32>(r.state) | (p.hit(r) ? 4u : 0u);
    }
    const auto nodeCount = spatial::medianNodeCount(n);
    const u32 words = n/32 + !!(n%32);
    const u64 bytes = u64(n)*(sizeof(Box) + 3*sizeof(u32)) + u64(nodeCount)*sizeof(Tree::Node) + u64(words)*sizeof(u32);
    if (!op) return bytes < UINT32_MAX ? static_cast<u32>(bytes) : 0u;
    if (!n || bytes >= UINT32_MAX || !readableRange(boxes,bytes,1,alignof(Box))) return UINT32_MAX;
    auto* nodes = reinterpret_cast<Tree::Node*>(boxes + n);
    auto* ids = reinterpret_cast<u32*>(nodes + nodeCount);
    Tree index{{boxes,n},{nodes,nodeCount},{ids,n},{ids+n,n},{ids+2*n,words}};
    std::span<u32> out{ids + 2*n + words,n};
    switch (op) {
    case 1:
        index.build();
        return 0;
    case 2:
        if (changed > n) return UINT32_MAX;
        for (u32 id : out.first(changed)) if (id >= n) return UINT32_MAX;
        index.refit(out.first(changed));
        return 0;
    case 3: {
        Volume clip;
        if (!read(clip)) return UINT32_MAX;
        return index.query<true>(out,[&](const Box& b) { return clip.classify(b.lo,b.hi); });
    }
    case 4: {
        view::PickRay ray;
        if (!read(ray)) return UINT32_MAX;
        return index.query<false>(out,[&](const Box& b) {
            return ray.intersects(b) ? Volume::Partial : Volume::Outside;
        });
    }
    case 5: {
        Projection p;
        if (!read(p)) return UINT32_MAX;
        return index.query<false>(out,[&](const Box& b) {
            return p.hit(p.project(b)) ? Volume::Partial : Volume::Outside;
        });
    }
    default:
        return UINT32_MAX;
    }
}

static bool readCameraBox(const f64* in, BoundsFlashView& camera) noexcept {
    if (!(in[0] >= 0 && in[0] <= 3 && in[0] == std::trunc(in[0])) ||
        !(in[9] > 0 && in[13] > 0 && in[14] > 0 && in[15] > 0 && in[16] < in[17])) return false;
    const auto kind = static_cast<u8>(in[0]);
    camera = {
        {view::computeViewBasis(kind, in[1], in[2], in[3]), {in[6], in[7], in[8]}, in[4], in[5],
         1.0 / in[9], in[14], in[15], kind != 0, {in[10], in[11], in[12]}, in[13]},
        in[16], in[17]};
    return true;
}

// Keep a compiled camera across a synchronous traversal. A mixed set of
// buffers, paged parts and instances supplies boxes as the GPU host binds them.
FRAME_WASM_EXPORT uint32_t frame_wasm_view_volume_v1(uint32_t ptr, uint32_t op,
        f64 x0, f64 y0, f64 z0, f64 x1, f64 y1, f64 z1) {
    auto* p = reinterpret_cast<f64*>(static_cast<uintptr_t>(ptr));
    if (!readableRange(p, 31u, sizeof(f64), alignof(f64))) return 0u;
    static_assert(sizeof(view::ViewVolume) == 28 * sizeof(f64));
    if (!op) {
        BoundsFlashView viewBox;
        if (!readCameraBox(p, viewBox)) return 0u;
        const auto& volume = viewBox.volume;
        std::memcpy(p, &volume, sizeof(volume));
        const auto& forward = viewBox.projection.basis.forward;
        p[28] = -forward.x; p[29] = -forward.y; p[30] = -forward.z;
        return 1u;
    }
    if (op > 2) return 0u;
    const auto& volume = *reinterpret_cast<const view::ViewVolume*>(p);
    return volume.classify({x0,y0,z0}, {x1,y1,z1}, op == 2);
}

// One camera record, an optional local frame, and a contiguous array of
// six-double boxes. Visible segments follow the input in authored order.
FRAME_WASM_EXPORT uint32_t frame_wasm_bounds_flash_batch_v1(uint32_t ptr, uint32_t count, uint32_t framed) {
    auto* in = reinterpret_cast<f64*>(static_cast<uintptr_t>(ptr));
    const u32 head = framed ? 34u : 18u;
    if (framed > 1 || !readableRange(in, head + 54ull * count, sizeof(f64), alignof(f64))) return UINT32_MAX;
    BoundsFlashView camera;
    if (!readCameraBox(in, camera)) return UINT32_MAX;
    Mat4d frame{};
    if (framed) std::memcpy(frame.m, in + 18, 16 * sizeof(f64));
    const auto* box = in + head;
    f64* output = in + head + 6u * count;
    static_assert(sizeof(BoundsFlashSegment) == 4u * sizeof(f64));
    BoundsFlashEdges edges;
    u32 written = 0;
    for (u32 i = 0; i < count; ++i, box += 6) {
        const auto n = clipProjectedBoundsFlash(camera, {box[0], box[1], box[2]},
            {box[3], box[4], box[5]}, edges, framed ? &frame : nullptr);
        std::memcpy(output + 4u * written, edges.data(), n * sizeof(BoundsFlashSegment));
        written += n;
    }
    return written;
}

// Zero-alloc in-place native helper wireframe builder (Camera 44px / Target 7px / Light 62px).
// Input  [ioPtr + 0..159]   : 20 f64 [kind, world[16], wpp, resX, resY]
// Output [ioPtr + 160..311] : u32 pointCount, u32 edgeCount, f32 radiusPx, u32 pad, points[5][3] (f64), edges[8][2] (u8)
FRAME_WASM_EXPORT uint32_t frame_wasm_native_helper_v1(uint32_t ioPtr) {
    auto* base = reinterpret_cast<u8*>(static_cast<uintptr_t>(ioPtr));
    if (!readableRange(base, 312u, 1u)) return 0u;
    const auto* in = reinterpret_cast<const f64*>(base);
    const auto kind = static_cast<NativeHelperKind>(static_cast<u8>(in[0]));
    Mat4d world{};
    for (int i = 0; i < 16; ++i) world.m[i] = in[1 + i];
    const f64 wpp  = in[17];
    const f64 resX = in[18];
    const f64 resY = in[19];

    const auto wf = buildNativeHelperWireframe(kind, world, wpp, resX, resY);
    std::memcpy(base + 160u, &wf.pointCount, 4u);
    std::memcpy(base + 164u, &wf.edgeCount, 4u);
    std::memcpy(base + 168u, &wf.radiusPx, 4u);
    const u32 pad = 0u;
    std::memcpy(base + 172u, &pad, 4u);
    auto* pts = reinterpret_cast<f64*>(base + 176u);
    for (u32 i = 0; i < wf.pointCount && i < 5u; ++i) {
        pts[i * 3u + 0u] = wf.points[i].x;
        pts[i * 3u + 1u] = wf.points[i].y;
        pts[i * 3u + 2u] = wf.points[i].z;
    }
    auto* edges = base + 296u;
    for (u32 i = 0; i < wf.edgeCount && i < 8u; ++i) {
        edges[i * 2u + 0u] = wf.edges[i][0];
        edges[i * 2u + 1u] = wf.edges[i][1];
    }
    return wf.pointCount;
}

// Batched zero-JSON Gizmo Math contract ("GZM1" -> "GZMO").
FRAME_WASM_EXPORT uint32_t frame_wasm_gizmo_math_v1(uint32_t ptr, uint32_t len) {
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (!raw || len < 5u || !readableRange(raw, len, 1u)) {
        setLastError("frame_wasm_gizmo_math_v1: invalid input");
        return 0u;
    }
    BinReader r{raw, len, 0u};
    u8 op = 0u;
    if (!r.expectTag("GZM1") || !r.u8v(op)) {
        setLastError("frame_wasm_gizmo_math_v1: bad header");
        return 0u;
    }
    BinWriter w;
    w.tag("GZMO");

    switch (op) {
    case 0u: { // Canonical 3D + CURVE_GIZMO 2D tables
        const auto s3 = canonical3DGizmoSpecs();
        w.u32v(static_cast<u32>(s3.size()));
        for (const auto& sp : s3) {
            w.u8v(static_cast<u8>(sp.part));
            w.u32v(sp.hexRgb);
            w.f32v(sp.idleAlpha);
            w.u32v(sp.posCount);
            for (u32 i = 0; i < sp.posCount * 3u; ++i) w.f32v(sp.pos[i]);
            w.u32v(sp.idxCount);
            for (u32 i = 0; i < sp.idxCount; ++i) w.u8v(sp.idx[i]);
        }
        const auto c2 = canonicalCurveGizmo2DSpecs();
        w.u32v(static_cast<u32>(c2.size()));
        for (const auto& cp : c2) {
            w.str(cp.name);
            w.u32v(cp.pointCount);
            for (u32 i = 0; i < cp.pointCount * 2u; ++i) w.f64v(cp.xyPairs[i]);
        }
        // Append the exact flat geometry once. ViewKind ordinal 0 is the 3D table above.
        for (const auto plane : {GizmoFlatPlane::XZ, GizmoFlatPlane::XY, GizmoFlatPlane::YZ}) {
            const auto specs = canonicalFlatGizmoSpecs(plane);
            w.u32v(static_cast<u32>(specs.size()));
            for (const auto& spec : specs) {
                w.u8v(static_cast<u8>(spec.mesh.part));
                w.u32v(spec.curve.pointCount);
                for (u32 i = 0; i < spec.curve.pointCount; ++i) {
                    const auto p = spec.point(plane, i);
                    w.f32v(static_cast<f32>(p.x));
                    w.f32v(static_cast<f32>(p.y));
                    w.f32v(static_cast<f32>(p.z));
                }
            }
        }
        w.f64v(kGizmoArmDip);
        w.f64v(kGizmo3DExtent);
        w.f64v(kGizmoFlatExtent);
        return storeBytesResult(std::move(w.buf));
    }
    case 1u: { // Quant / Snap / Radial rotate step
        u8 sub = 0u;
        f64 a = 0.0, b = 0.0, c = 0.0;
        if (!r.u8v(sub) || !r.f64v(a) || !r.f64v(b) || !r.f64v(c)) {
            setLastError("frame_wasm_gizmo_math_v1: truncated op 1");
            return 0u;
        }
        f64 outVal = 0.0;
        if (sub == 0u)      outVal = computeSnapGuideStep(a);
        else if (sub == 1u) outVal = computeOrthoGridMinorStep(a);
        else if (sub == 2u) outVal = computePerspQuantStep(a, b, c);
        else if (sub == 3u) outVal = computeRadialRotateStepDeg(static_cast<f32>(a), static_cast<f32>(b));
        w.f64v(outVal);
        return storeBytesResult(std::move(w.buf));
    }
    case 3u: { // Skew delta (D10)
        Vec3d pivot{}, axis{}, other{}, startHit{}, curHit{};
        f64 extent = 0.0;
        u8 quant = 0u;
        if (!r.vec3(pivot) || !r.vec3(axis) || !r.vec3(other) || !r.vec3(startHit) || !r.vec3(curHit) ||
            !r.f64v(extent) || !r.u8v(quant)) {
            setLastError("frame_wasm_gizmo_math_v1: truncated op 3");
            return 0u;
        }
        const auto sk = evalSkewDelta(pivot, axis, other, startHit, curHit, extent, quant != 0u);
        w.u8v(sk.valid ? 1u : 0u);
        w.f64v(sk.amount);
        w.mat4(sk.worldDelta);
        return storeBytesResult(std::move(w.buf));
    }
    case 4u: { // Axis or Uniform Scale delta (D11/D12)
        u8 uniform = 0u, quant = 0u, snap = 0u, hasInit = 0u;
        Vec3d pivot{}, axis{}, startHit{}, curHit{};
        f64 extent = 0.0, rate = 2.0, minSize = 1e-6, qStep = 0.0;
        f64 scaleRaw = 0.0, scaleLast = 0.0;
        f64 sx = 0.0, sy = 0.0, mx = 0.0, my = 0.0, wpp = 1.0;
        if (!r.u8v(uniform) || !r.u8v(quant) || !r.u8v(snap) || !r.u8v(hasInit) ||
            !r.vec3(pivot) || !r.vec3(axis) || !r.vec3(startHit) || !r.vec3(curHit) ||
            !r.f64v(extent) || !r.f64v(rate) || !r.f64v(minSize) || !r.f64v(qStep) ||
            !r.f64v(scaleRaw) || !r.f64v(scaleLast) ||
            !r.f64v(sx) || !r.f64v(sy) || !r.f64v(mx) || !r.f64v(my) || !r.f64v(wpp)) {
            setLastError("frame_wasm_gizmo_math_v1: truncated op 4");
            return 0u;
        }
        ScaleTrackState st{scaleRaw, scaleLast, hasInit != 0u};
        const ScaleResult sc = uniform
            ? evalUniformScaleDelta(pivot, static_cast<f32>(sx), static_cast<f32>(sy),
                                    static_cast<f32>(mx), static_cast<f32>(my),
                                    wpp, extent, minSize, quant != 0u, snap != 0u, qStep, st)
            : evalAxisScaleDelta(pivot, axis, startHit, curHit, extent, rate, minSize,
                                 quant != 0u, snap != 0u, qStep, st);
        w.u8v(sc.valid ? 1u : 0u);
        w.f64v(sc.factor);
        w.f64v(st.scaleRaw);
        w.f64v(st.scaleLast);
        w.mat4(sc.worldDelta);
        return storeBytesResult(std::move(w.buf));
    }
    case 5u: { // Arrow key nudge delta
        u8 gop = 0u;
        ArrowNudgeInput in{};
        if (!r.u8v(gop) || !r.vec3(in.pivot) || !r.vec3(in.axis) ||
            !r.f64v(in.sign) || !r.f64v(in.step) || !r.f64v(in.maxExtent) || !r.f64v(in.minScale)) {
            setLastError("frame_wasm_gizmo_math_v1: truncated op 5");
            return 0u;
        }
        in.op = (gop == 1u) ? GizmoOp::Rotate : ((gop == 2u) ? GizmoOp::Scale : GizmoOp::Move);
        const auto res = computeArrowKeyDelta(in);
        w.u8v(res.valid ? 1u : 0u);
        w.f64v(res.scaleFactor);
        w.mat4(res.worldDelta);
        return storeBytesResult(std::move(w.buf));
    }
    case 6u: { // Rotate angle eval + unwrap + radial quant
        RotateTrackState st{};
        u8 useEllipse = 0u, hasLast = 0u, quant = 0u;
        f64 mx = 0.0, my = 0.0, uiScale = 1.0, px = 0.0, py = 0.0;
        f64 atx = 0.0, aty = 0.0, smx = 0.0, smy = 0.0;
        if (!r.u8v(useEllipse) || !r.u8v(hasLast) || !r.u8v(quant) ||
            !r.f64v(atx) || !r.f64v(aty) || !r.f64v(st.du.x) || !r.f64v(st.du.y) ||
            !r.f64v(st.dv.x) || !r.f64v(st.dv.y) || !r.f64v(st.det) || !r.f64v(st.startAngle) ||
            !r.f64v(st.lastRawAngle) || !r.i32v(st.turns) || !r.f64v(st.tangent.x) || !r.f64v(st.tangent.y) ||
            !r.f64v(smx) || !r.f64v(smy) || !r.f64v(mx) || !r.f64v(my) ||
            !r.f64v(uiScale) || !r.f64v(px) || !r.f64v(py)) {
            setLastError("frame_wasm_gizmo_math_v1: truncated op 6");
            return 0u;
        }
        st.useEllipse   = (useEllipse != 0u);
        st.hasLastAngle = (hasLast != 0u);
        st.atPx         = {static_cast<f32>(atx), static_cast<f32>(aty)};
        st.startMousePx = {static_cast<f32>(smx), static_cast<f32>(smy)};
        const f64 angle = evalRotateAngleRad(
            st, static_cast<f32>(mx), static_cast<f32>(my), static_cast<f32>(uiScale),
            quant != 0u, Vec2f{static_cast<f32>(px), static_cast<f32>(py)});
        w.f64v(angle);
        w.f64v(st.lastRawAngle);
        w.i32v(st.turns);
        w.u8v(st.hasLastAngle ? 1u : 0u);
        return storeBytesResult(std::move(w.buf));
    }
    default:
        setLastError("frame_wasm_gizmo_math_v1: unknown op");
        return 0u;
    }
}

// Batched zero-JSON Gesture Policy contract ("GSP1" -> "GSPO").
FRAME_WASM_EXPORT uint32_t frame_wasm_gesture_policy_v1(uint32_t ptr, uint32_t len) {
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (!raw || len < 5u || !readableRange(raw, len, 1u)) {
        setLastError("frame_wasm_gesture_policy_v1: invalid input");
        return 0u;
    }
    BinReader r{raw, len, 0u};
    u8 op = 0u;
    if (!r.expectTag("GSP1") || !r.u8v(op)) {
        setLastError("frame_wasm_gesture_policy_v1: bad header");
        return 0u;
    }
    BinWriter w;
    w.tag("GSPO");

    switch (op) {
    case 0u: { // PivotKeyState step (D15)
        u8 ev = 0u, pivotEditU = 0u, draggingU = 0u;
        u8 held = 0u, before = 0u, gestureRan = 0u, pending = 0u;
        f64 nowSec = 0.0;
        if (!r.u8v(ev) || !r.u8v(pivotEditU) || !r.u8v(draggingU) ||
            !r.u8v(held) || !r.u8v(before) || !r.u8v(gestureRan) || !r.u8v(pending) || !r.f64v(nowSec)) {
            setLastError("frame_wasm_gesture_policy_v1: truncated op 0");
            return 0u;
        }
        bool pivotEdit = (pivotEditU != 0u);
        gesture::PivotKeyState st{held != 0u, before != 0u, gestureRan != 0u, pending != 0u, nowSec};
        bool changed = false;
        if (ev == 0u)      changed = st.onKeyDown(pivotEdit, nowSec);
        else if (ev == 1u) changed = st.onKeyUp(pivotEdit, draggingU != 0u, nowSec);
        else if (ev == 2u) { st.markGesture(); changed = st.held; }
        else if (ev == 3u) changed = st.onDragFinish(pivotEdit);
        else if (ev == 4u) changed = st.onFocusLost(pivotEdit);
        w.u8v(changed ? 1u : 0u);
        w.u8v(pivotEdit ? 1u : 0u);
        w.u8v(st.held ? 1u : 0u);
        w.u8v(st.stateBeforeKey ? 1u : 0u);
        w.u8v(st.gestureRan ? 1u : 0u);
        w.u8v(st.pendingRelease ? 1u : 0u);
        return storeBytesResult(std::move(w.buf));
    }
    case static_cast<u8>(gesture::ThresholdUse::Gizmo):
    case static_cast<u8>(gesture::ThresholdUse::Control):
    case static_cast<u8>(gesture::ThresholdUse::Click): {
        u8 scopeU = 0u, isSpline = 0u, editPivot = 0u, ctrl = 0u, shift = 0u, dev = 0u;
        f32 uiScale = 1.0f;
        if (!r.u8v(scopeU) || !r.u8v(isSpline) || !r.u8v(editPivot) || !r.u8v(ctrl) ||
            !r.u8v(shift) || !r.u8v(dev) || !r.f32v(uiScale)) {
            setLastError("frame_wasm_gesture_policy_v1: truncated pointer threshold");
            return 0u;
        }
        gesture::DragThresholdInput in{};
        in.use = static_cast<gesture::ThresholdUse>(op);
        in.scope     = (scopeU == 1u) ? comp_sel::Scope::Components : comp_sel::Scope::Objects;
        in.isSpline  = (isSpline != 0u);
        in.editPivot = (editPivot != 0u);
        in.ctrl      = (ctrl != 0u);
        in.shift     = (shift != 0u);
        in.device    = (dev == 1u) ? gesture::PointerDevice::Touch
                     : ((dev == 2u) ? gesture::PointerDevice::Pen : gesture::PointerDevice::Mouse);
        in.uiScale   = uiScale;
        w.f32v(gesture::computeDragThresholdPx(in));
        return storeBytesResult(std::move(w.buf));
    }
    default:
        setLastError("frame_wasm_gesture_policy_v1: unknown op");
        return 0u;
    }
}

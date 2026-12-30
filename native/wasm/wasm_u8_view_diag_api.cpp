#include "frame_wasm_abi.hpp"

#include "editor/render_diagnostics.hpp"
#include "editor/view_state.hpp"
#include "render/sample_count.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace {

using namespace frame;
using frame::wasm_abi::readableRange;
using frame::wasm_abi::setLastError;
using frame::wasm_abi::storeBytesResult;

struct ByteReader {
    const uint8_t* ptr = nullptr;
    size_t         len = 0u;
    size_t         pos = 0u;

    bool rem(size_t n) const noexcept { return n <= len - pos; }
    bool readU8(u8& out) noexcept {
        if (!rem(1u)) return false;
        out = ptr[pos++];
        return true;
    }
    bool readU32(u32& out) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&out, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool readI64(i64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool readF64(f64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool readTag(const char expected[4]) noexcept {
        if (!rem(4u)) return false;
        if (std::memcmp(ptr + pos, expected, 4u) != 0) return false;
        pos += 4u;
        return true;
    }
    bool readStr(std::string_view& out) noexcept {
        u32 n = 0u;
        if (!readU32(n) || !rem(n)) return false;
        out = std::string_view(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
};

struct ByteWriter {
    std::vector<uint8_t> out;

    void tag(const char t[4]) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, t, 4u);
    }
    void u8v(u8 v) { out.push_back(v); }
    void u32v(u32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    }
    void f32v(f32 v) {
        const size_t at = out.size();
        out.resize(at + 4u);
        std::memcpy(out.data() + at, &v, 4u);
    }
    void f64v(f64 v) {
        const size_t at = out.size();
        out.resize(at + 8u);
        std::memcpy(out.data() + at, &v, 8u);
    }
    void str(std::string_view s) {
        u32v(static_cast<u32>(s.size()));
        if (!s.empty()) {
            const size_t at = out.size();
            out.resize(at + s.size());
            std::memcpy(out.data() + at, s.data(), s.size());
        }
    }
};

editor::view::FloatingOriginState gFloatingOrigin{};
editor::view::ViewWindowRegistry  gViewWindows{};

} // namespace

// =============================================================================
// 1. Canonical 9-mode shading parse, bijective hash<->saved & flags/transitions
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_view_shading_v1(uint32_t op,
                                                      uint32_t val,
                                                      const uint8_t* ptr,
                                                      uint32_t len) {
    setLastError({});
    using namespace editor::view;
    if (op == 0u || op == 1u) {
        if (!ptr || len == 0u || len > 64u || !readableRange(ptr, len, 1u)) return 0xFFFFFFFFu;
        const std::string_view tok(reinterpret_cast<const char*>(ptr), len);
        ShadingHashCode h{};
        u8 saved = 0u;
        if (!parseShadingMode(tok, op == 1u, h, saved)) return 0xFFFFFFFFu;
        return static_cast<u32>(h);
    }
    if (op == 2u) {
        if (val >= kShadingCount) return 0xFFFFFFFFu;
        return shadingHashToSaved(static_cast<u8>(val));
    }
    if (op == 3u) {
        if (val >= kShadingCount) return 0xFFFFFFFFu;
        return shadingSavedToHash(static_cast<u8>(val));
    }
    if (op == 4u) {
        const u8 hashOrd = static_cast<u8>(val & 0xFFu);
        const u8 webKind = static_cast<u8>((val >> 8u) & 3u);
        if (hashOrd >= kShadingCount) return 0xFFFFFFFFu;
        return packShadingInfo(static_cast<ShadingHashCode>(hashOrd), webKind);
    }
    setLastError("Unsupported view_shading op");
    return 0xFFFFFFFFu;
}

// =============================================================================
// 2. Pole-safe view basis, camera framing & scene-safe clip planes (in-place f64)
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_view_camera_math_v1(uint32_t op,
                                                          double* buf,
                                                          uint32_t count) {
    setLastError({});
    if (!buf || count == 0u || !readableRange(buf, count, sizeof(double), alignof(double))) {
        setLastError("Invalid view_camera_math buffer");
        return 0u;
    }
    using namespace editor::view;
    if (op == 0u) {
        // In: [webKind, yaw, pitch, roll, fovDeg]
        // Out: [right(3), up(3), forward(3), parity, focal, tanHalfFov]
        if (count < 12u) { setLastError("Buffer too small for ComputeBasis"); return 0u; }
        const f64 kRaw = buf[0];
        if (!std::isfinite(kRaw) || kRaw < 0.0 || kRaw > 3.0) { setLastError("Invalid view kind"); return 0u; }
        const u8 k = static_cast<u8>(kRaw);
        const f64 yaw = buf[1], pitch = buf[2], roll = buf[3], fovDeg = buf[4];
        if (!std::isfinite(yaw) || !std::isfinite(pitch) || !std::isfinite(roll) || !std::isfinite(fovDeg)) {
            setLastError("Non-finite camera basis inputs");
            return 0u;
        }
        const CameraBasis b = computeViewBasis(k, yaw, pitch, roll);
        const f64 tanHalf = std::tan(std::clamp(fovDeg, 1.0, 175.0) * (3.14159265358979323846 / 360.0));
        buf[0] = b.right.x;   buf[1] = b.right.y;   buf[2] = b.right.z;
        buf[3] = b.up.x;      buf[4] = b.up.y;      buf[5] = b.up.z;
        buf[6] = b.forward.x; buf[7] = b.forward.y; buf[8] = b.forward.z;
        buf[9] = static_cast<f64>(b.parity);
        buf[10] = tanHalf > 1e-12 ? (1.0 / tanHalf) : 1.0;
        buf[11] = tanHalf;
        return 1u;
    }
    if (op == 1u) {
        // In: [webKind, minMm(3), maxMm(3), yaw, pitch, roll, fovDeg, sceneScale, centerMm(3)] (15)
        // Out: [targetMm(3), orbitPivotNorm(3), orbitOffsetNorm(3), radiusMm, distMm, orthoHalfHMm, depthNorm, zoomNorm] (14)
        if (count < 15u) { setLastError("Buffer too small for FrameBounds"); return 0u; }
        const f64 kRaw = buf[0];
        if (!std::isfinite(kRaw) || kRaw < 0.0 || kRaw > 3.0) { setLastError("Invalid view kind"); return 0u; }
        const FramingPlan p = planCameraFraming(
            static_cast<u8>(kRaw),
            {buf[1], buf[2], buf[3]},
            {buf[4], buf[5], buf[6]},
            buf[7], buf[8], buf[9], buf[10], buf[11],
            {buf[12], buf[13], buf[14]});
        if (!p.valid) { setLastError("Invalid framing inputs"); return 0u; }
        buf[0]  = p.targetMm.x;        buf[1]  = p.targetMm.y;        buf[2]  = p.targetMm.z;
        buf[3]  = p.orbitPivotNorm.x;  buf[4]  = p.orbitPivotNorm.y;  buf[5]  = p.orbitPivotNorm.z;
        buf[6]  = p.orbitOffsetNorm.x; buf[7]  = p.orbitOffsetNorm.y; buf[8]  = p.orbitOffsetNorm.z;
        buf[9]  = p.radiusMm;
        buf[10] = p.distanceMm;
        buf[11] = p.orthoHalfHeightMm;
        buf[12] = p.orbitDepthNorm;
        buf[13] = p.zoomNorm;
        return 1u;
    }
    if (op == 2u) {
        // In: [webKind, yaw, pitch, roll, orbitOffset(3), centerMm(3), scale, hasScene, sMin(3), sMax(3), orthoPow2] (19)
        // Out: [nearNorm, farNorm]
        if (count < 19u) { setLastError("Buffer too small for ClipPlanes"); return 0u; }
        const f64 kRaw = buf[0];
        if (!std::isfinite(kRaw) || kRaw < 0.0 || kRaw > 3.0) { setLastError("Invalid view kind"); return 0u; }
        f64 nearN = 0.0, farN = 0.0;
        const bool ok = computeClipPlanes(
            static_cast<u8>(kRaw), buf[1], buf[2], buf[3],
            {buf[4], buf[5], buf[6]},
            {buf[7], buf[8], buf[9]},
            buf[10],
            buf[11] != 0.0,
            {buf[12], buf[13], buf[14]},
            {buf[15], buf[16], buf[17]},
            buf[18] != 0.0,
            nearN, farN);
        if (!ok) { setLastError("Invalid clip plane inputs"); return 0u; }
        buf[0] = nearN;
        buf[1] = farN;
        return 1u;
    }
    setLastError("Unsupported view_camera_math op");
    return 0u;
}

// =============================================================================
// 3. Floating Origin 128 m state machine (viewport + path tracer)
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_floating_origin_v1(uint32_t op,
                                                         double* buf,
                                                         uint32_t count) {
    setLastError({});
    using namespace editor::view;
    if (op == 0u) {
        gFloatingOrigin.reset();
        return 1u;
    }
    if (!buf || count == 0u || !readableRange(buf, count, sizeof(double), alignof(double))) {
        setLastError("Invalid floating_origin buffer");
        return 0xFFFFFFFFu;
    }
    if (op == 1u) {
        // Sync/evaluate viewport rebase.
        // In: [curOriginMm(3), anchorMm(3), interactionActive] (7)
        // Out: [deltaMm(3), newOriginMm(3), rebaseCount]
        if (count < 7u) { setLastError("Buffer too small for EvalViewportRebase"); return 0xFFFFFFFFu; }
        if (!std::isfinite(buf[0]) || !std::isfinite(buf[1]) || !std::isfinite(buf[2])) {
            setLastError("Non-finite floating origin");
            return 0xFFFFFFFFu;
        }
        gFloatingOrigin.originMm = {buf[0], buf[1], buf[2]};
        Vec3d delta{};
        const bool rebased = gFloatingOrigin.evaluateViewportRebase(
            {buf[3], buf[4], buf[5]}, buf[6] != 0.0, delta);
        buf[0] = delta.x; buf[1] = delta.y; buf[2] = delta.z;
        buf[3] = gFloatingOrigin.originMm.x;
        buf[4] = gFloatingOrigin.originMm.y;
        buf[5] = gFloatingOrigin.originMm.z;
        buf[6] = static_cast<f64>(gFloatingOrigin.rebaseCount);
        return rebased ? 1u : 0u;
    }
    if (op == 2u) {
        // Sync/evaluate path tracer rebase.
        // In: [curPtOriginMm(3), camPosMm(3)] (6) -> Out: [deltaMm(3), newPtOriginMm(3), ptRebases] (7)
        if (count < 7u) { setLastError("Buffer too small for EvalPathTracerRebase"); return 0xFFFFFFFFu; }
        if (!std::isfinite(buf[0]) || !std::isfinite(buf[1]) || !std::isfinite(buf[2])) {
            setLastError("Non-finite floating origin");
            return 0xFFFFFFFFu;
        }
        gFloatingOrigin.pathTracerOriginMm = {buf[0], buf[1], buf[2]};
        Vec3d delta{};
        const bool rebased = gFloatingOrigin.evaluatePathTracerRebase({buf[3], buf[4], buf[5]}, delta);
        buf[0] = delta.x; buf[1] = delta.y; buf[2] = delta.z;
        buf[3] = gFloatingOrigin.pathTracerOriginMm.x;
        buf[4] = gFloatingOrigin.pathTracerOriginMm.y;
        buf[5] = gFloatingOrigin.pathTracerOriginMm.z;
        buf[6] = static_cast<f64>(gFloatingOrigin.pathTracerRebases);
        return rebased ? 1u : 0u;
    }
    if (op == 3u) {
        // Read state: [originMm(3), radiusMm, rebaseCount, ptOriginMm(3), ptRebases] (9)
        if (count < 9u) { setLastError("Buffer too small for ReadState"); return 0xFFFFFFFFu; }
        buf[0] = gFloatingOrigin.originMm.x;
        buf[1] = gFloatingOrigin.originMm.y;
        buf[2] = gFloatingOrigin.originMm.z;
        buf[3] = kRebaseRadiusMm;
        buf[4] = static_cast<f64>(gFloatingOrigin.rebaseCount);
        buf[5] = gFloatingOrigin.pathTracerOriginMm.x;
        buf[6] = gFloatingOrigin.pathTracerOriginMm.y;
        buf[7] = gFloatingOrigin.pathTracerOriginMm.z;
        buf[8] = static_cast<f64>(gFloatingOrigin.pathTracerRebases);
        return 1u;
    }
    setLastError("Unsupported floating_origin op");
    return 0xFFFFFFFFu;
}

// =============================================================================
// 4. Atomic view.set planner ('VSET' -> 'VSOU')
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_plan_view_set_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes < 4u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid plan_view_set input");
        return 0u;
    }
    ByteReader r{ptr, bytes, 0u};
    u32 presentMask = 0u, ctxFlags = 0u, curIdx = 0u, openCount = 0u, camLen = 0u;
    i64 reqIdx = 0;
    u8 boolFlags = 0u, p1 = 0u, p2 = 0u, p3 = 0u;
    std::string_view shading, mode, coords, focus;
    if (!r.readTag("VSET") || !r.readU32(presentMask) || !r.readU32(ctxFlags) ||
        !r.readU32(curIdx) || !r.readI64(reqIdx) ||
        !r.readU8(boolFlags) || !r.readU8(p1) || !r.readU8(p2) || !r.readU8(p3) ||
        !r.readU32(openCount) || !r.readU32(camLen) ||
        openCount > 4096u || camLen > 64u ||
        !r.rem(static_cast<size_t>(openCount) * 4u + static_cast<size_t>(camLen) * 8u)) {
        setLastError("Malformed VSET header");
        return 0u;
    }
    std::vector<u32> openViews(openCount);
    for (u32 i = 0u; i < openCount; ++i) r.readU32(openViews[i]);
    std::vector<f64> cam(camLen);
    for (u32 i = 0u; i < camLen; ++i) r.readF64(cam[i]);
    if (!r.readStr(shading) || !r.readStr(mode) || !r.readStr(coords) || !r.readStr(focus) || r.pos != r.len) {
        setLastError("Malformed VSET strings");
        return 0u;
    }

    editor::view::ViewSetRequest req{};
    req.presentMask    = presentMask;
    req.index          = reqIdx;
    req.single         = (boolFlags & 1u) != 0u;
    req.snap           = (boolFlags & 2u) != 0u;
    req.quantize       = (boolFlags & 4u) != 0u;
    req.pivot          = (boolFlags & 8u) != 0u;
    req.uv             = (boolFlags & 16u) != 0u;
    req.focusSelection = (boolFlags & 32u) != 0u;
    req.allowLegacyShadingAliases = (boolFlags & 64u) != 0u;
    req.shading        = shading;
    req.mode           = mode;
    req.coordinates    = coords;
    req.focus          = focus;
    req.camera         = cam;

    editor::view::ViewSetContext ctx{};
    ctx.currentIndex            = curIdx;
    ctx.currentDetached         = (ctxFlags & 1u) != 0u;
    ctx.mainNavOwnedByAnimation = (ctxFlags & 2u) != 0u;
    ctx.gestureActive           = (ctxFlags & 4u) != 0u;
    ctx.currentSnap             = (ctxFlags & 8u) != 0u;
    ctx.currentQuantize         = (ctxFlags & 16u) != 0u;
    ctx.currentPivot            = (ctxFlags & 32u) != 0u;
    ctx.currentUv               = (ctxFlags & 64u) != 0u;
    ctx.openDetachedIndices     = openViews;

    editor::view::ViewSetPlan plan{};
    std::string err;
    const auto st = editor::view::planViewSet(req, ctx, plan, err);

    const u32 outFlags =
        (plan.targetDetached ? 1u : 0u) |
        (plan.single ? 2u : 0u) |
        (plan.finalSnap ? 4u : 0u) |
        (plan.finalQuantize ? 8u : 0u) |
        (plan.finalPivot ? 16u : 0u) |
        (plan.finalUv ? 32u : 0u) |
        (plan.applyCamToMain ? 64u : 0u) |
        (plan.camSingle ? 128u : 0u);

    ByteWriter w;
    w.tag("VSOU");
    w.u32v(static_cast<u32>(st));
    w.u32v(plan.applyMask);
    w.u32v(plan.targetIndex);
    w.u32v(static_cast<u32>(plan.shadingHash));
    w.u32v(static_cast<u32>(plan.shadingSaved));
    w.u8v(plan.modeCode);
    w.u8v(plan.coordsCode);
    w.u8v(plan.camActiveIndex);
    w.u8v(0u);
    w.u32v(outFlags);
    for (u8 s : plan.camHashShadings) w.u8v(s);
    w.str(err);
    return storeBytesResult(std::move(w.out));
}

// =============================================================================
// 5. Render settings, phase state machine, export preflight & sample batches
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_render_settings_v1(uint32_t op,
                                                         const double* inBuf,
                                                         uint32_t inN,
                                                         double* outBuf,
                                                         uint32_t outN) {
    setLastError({});
    if (!inBuf || !outBuf || inN == 0u || outN == 0u ||
        !readableRange(inBuf, inN, sizeof(double), alignof(double)) ||
        !readableRange(outBuf, outN, sizeof(double), alignof(double))) {
        setLastError("Invalid render_settings buffers");
        return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
    }
    using namespace editor::render_cfg;
    if (op == 0u) {
        // NormalizeSettings: in[8]=[usePT, samples, envMode, rtNav, realtime, resX, resY, fov] -> out[8]
        if (inN < 8u || outN < 8u) return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        const u8 env = (std::isfinite(inBuf[2]) && inBuf[2] >= 0.0 && inBuf[2] <= 2.0) ? static_cast<u8>(inBuf[2]) : 0u;
        const auto n = normalizeRenderSettings(
            inBuf[0] != 0.0, inBuf[1], env, inBuf[3] != 0.0, inBuf[4] != 0.0, inBuf[5], inBuf[6], inBuf[7]);
        outBuf[0] = n.usePathTracer ? 1.0 : 0.0;
        outBuf[1] = static_cast<f64>(n.samples);
        outBuf[2] = static_cast<f64>(n.envMode);
        outBuf[3] = n.realtimeDuringNav ? 1.0 : 0.0;
        outBuf[4] = n.realtime ? 1.0 : 0.0;
        outBuf[5] = static_cast<f64>(n.resX);
        outBuf[6] = static_cast<f64>(n.resY);
        outBuf[7] = n.fovDeg;
        return 0u;
    }
    if (op == 1u) {
        // ComputePhase:
        // in header (15): [isPT, hasErrors, syncPending, hasExportJob, exportProgress, exportSamples, targetSamples,
        //                  hasCamera, previewActive, hasOutputImage, outputSamples, ptGlobalHasImg, ptGlobalSamples,
        //                  activeViewIdx, viewCount]
        // followed by viewCount * 6: [viewIdx, hasImg, staticSamples, pendingSlice, wasBootstrap, interactive]
        // out: [phase, running, progress, samples, targetSamples, visible, hasImage, interactive, slicing, viewPhase[0..N-1]]
        if (inN < 15u || outN < 9u) return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        const f64 vcRaw = inBuf[14];
        if (!std::isfinite(vcRaw) || vcRaw < 0.0 || vcRaw > 1024.0) {
            return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        }
        const u32 vc = static_cast<u32>(vcRaw);
        if (inN < 15u + vc * 6u || outN < 9u + vc) {
            return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        }
        auto safeU32 = [](f64 v) noexcept -> u32 {
            if (!std::isfinite(v) || v <= 0.0) return 0u;
            if (v >= static_cast<f64>(std::numeric_limits<u32>::max())) return std::numeric_limits<u32>::max();
            return static_cast<u32>(v);
        };
        std::vector<RenderViewPhaseRow> rows(vc);
        for (u32 i = 0u; i < vc; ++i) {
            const double* r = inBuf + 15u + static_cast<size_t>(i) * 6u;
            rows[i].viewIndex     = safeU32(r[0]);
            rows[i].hasImage      = r[1] != 0.0;
            rows[i].staticSamples = safeU32(r[2]);
            rows[i].pendingSlice  = r[3] != 0.0;
            rows[i].wasBootstrap  = r[4] != 0.0;
            rows[i].interactive   = r[5] != 0.0;
        }
        RenderPhaseInput pin{};
        pin.isPathTracer     = inBuf[0] != 0.0;
        pin.hasErrors        = inBuf[1] != 0.0;
        pin.syncPending      = inBuf[2] != 0.0;
        pin.hasExportJob     = inBuf[3] != 0.0;
        pin.exportProgress   = inBuf[4];
        pin.exportSamples    = safeU32(inBuf[5]);
        pin.targetSamples    = safeU32(inBuf[6]);
        pin.hasCamera        = inBuf[7] != 0.0;
        pin.previewActive    = inBuf[8] != 0.0;
        pin.hasOutputImage   = inBuf[9] != 0.0;
        pin.outputSamples    = safeU32(inBuf[10]);
        pin.ptGlobalHasImage = inBuf[11] != 0.0;
        pin.ptGlobalSamples  = safeU32(inBuf[12]);
        pin.activeViewIndex  = safeU32(inBuf[13]);
        pin.activeViews      = rows;

        const RenderPhaseSummary s = computeRenderPhase(pin);
        outBuf[0] = static_cast<f64>(s.phase);
        outBuf[1] = s.running ? 1.0 : 0.0;
        outBuf[2] = s.progress;
        outBuf[3] = static_cast<f64>(s.samples);
        outBuf[4] = static_cast<f64>(s.targetSamples);
        outBuf[5] = s.visible ? 1.0 : 0.0;
        outBuf[6] = s.hasImage ? 1.0 : 0.0;
        outBuf[7] = s.interactive ? 1.0 : 0.0;
        outBuf[8] = s.slicing ? 1.0 : 0.0;
        for (u32 i = 0u; i < vc; ++i) {
            outBuf[9u + i] = static_cast<f64>(s.viewPhases[i]);
        }
        return 0u;
    }
    if (op == 2u) {
        // ExportPreflight: in[10]=[kind, hasCam, busy, start, end, total, resX, resY, maxDim, targetSpp] -> out[4]=[first, last, count, batchSpp]
        if (inN < 10u || outN < 4u) return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        const f64 kRaw = inBuf[0];
        if (!std::isfinite(kRaw) || kRaw < 0.0 || kRaw > 4.0) {
            setLastError("Invalid export kind");
            return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        }
        auto safeI64 = [](f64 v, i64& dst) noexcept -> bool {
            if (!std::isfinite(v) || std::trunc(v) != v || v < -9007199254740991.0 || v > 9007199254740991.0) return false;
            dst = static_cast<i64>(v);
            return true;
        };
        i64 startF = 0, endF = 0, totalF = 0;
        if (!safeI64(inBuf[3], startF) || !safeI64(inBuf[4], endF) || !safeI64(inBuf[5], totalF)) {
            setLastError("Invalid export frame range");
            return static_cast<u32>(editor::view::ViewStatus::OutOfRange);
        }
        auto safeU32 = [](f64 v) noexcept -> u32 {
            if (!std::isfinite(v) || v <= 0.0) return 0u;
            if (v >= static_cast<f64>(std::numeric_limits<u32>::max())) return std::numeric_limits<u32>::max();
            return static_cast<u32>(v);
        };
        RenderExportPlan plan{};
        std::string err;
        const auto st = preflightRenderExport(
            static_cast<RenderExportKind>(static_cast<u8>(kRaw)),
            inBuf[1] != 0.0, inBuf[2] != 0.0,
            startF, endF, totalF,
            safeU32(inBuf[6]), safeU32(inBuf[7]), safeU32(inBuf[8]), safeU32(inBuf[9]),
            plan, err);
        if (st != editor::view::ViewStatus::Ok) {
            setLastError(err);
            return static_cast<u32>(st);
        }
        outBuf[0] = static_cast<f64>(plan.firstFrame);
        outBuf[1] = static_cast<f64>(plan.lastFrame);
        outBuf[2] = static_cast<f64>(plan.frameCount);
        outBuf[3] = static_cast<f64>(plan.batchSpp);
        return 0u;
    }
    if (op == 3u) {
        // SampleBatch: in[5]=[accum, req, limit, frame, progressive] -> out[4]=[first, count, saturated, pct]
        if (inN < 5u || outN < 4u) return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        auto safeU32 = [](f64 v) noexcept -> u32 {
            if (!std::isfinite(v) || v <= 0.0) return 0u;
            if (v >= static_cast<f64>(std::numeric_limits<u32>::max())) return std::numeric_limits<u32>::max();
            return static_cast<u32>(v);
        };
        const u32 accum = safeU32(inBuf[0]);
        const u32 req   = safeU32(inBuf[1]);
        const u32 lim   = safeU32(inBuf[2]);
        const u32 frm   = safeU32(inBuf[3]);
        const auto b = frame::render::pathSampleBatch(accum, req, lim, frm, inBuf[4] != 0.0);
        outBuf[0] = static_cast<f64>(b.first);
        outBuf[1] = static_cast<f64>(b.count);
        outBuf[2] = b.saturated ? 1.0 : 0.0;
        outBuf[3] = static_cast<f64>(frame::render::pendingSamplePercent(frame::render::addSampleCount(accum, b.count), lim));
        return 0u;
    }
    setLastError("Unsupported render_settings op");
    return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
}

// =============================================================================
// 6. Diagnostics & View Windows ('DNRM' oct16 normals, 'DPIX' pixel summary, 'VWIN' windows)
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_diagnostics_view_v1(const uint8_t* ptr, uint32_t bytes) {
    setLastError({});
    if (!ptr || bytes < 4u || !readableRange(ptr, bytes, 1u)) {
        setLastError("Invalid diagnostics_view input");
        return 0u;
    }
    ByteReader r{ptr, bytes, 0u};
    ByteWriter w;

    if (std::memcmp(ptr, "DNRM", 4u) == 0) {
        u32 totalNormals = 0u, cornerCount = 0u, reqCount = 0u, partCount = 0u;
        if (!r.readTag("DNRM") || !r.readU32(totalNormals) || !r.readU32(cornerCount) ||
            !r.readU32(reqCount) || !r.readU32(partCount) ||
            partCount > 65536u) {
            setLastError("Malformed DNRM header");
            return 0u;
        }
        const u64 hdrNeed = static_cast<u64>(cornerCount) * 4ull + static_cast<u64>(reqCount) * 4ull;
        if (hdrNeed > static_cast<u64>(r.len - r.pos)) {
            setLastError("Malformed DNRM header");
            return 0u;
        }
        std::vector<u32> meshIndices(cornerCount);
        if (cornerCount > 0u) {
            std::memcpy(meshIndices.data(), r.ptr + r.pos, static_cast<size_t>(cornerCount) * 4u);
            r.pos += static_cast<size_t>(cornerCount) * 4u;
        }
        std::vector<u32> reqCorners(reqCount);
        if (reqCount > 0u) {
            std::memcpy(reqCorners.data(), r.ptr + r.pos, static_cast<size_t>(reqCount) * 4u);
            r.pos += static_cast<size_t>(reqCount) * 4u;
        }
        std::vector<std::vector<u32>> partRenderIdx(partCount), partNormRecs(partCount);
        std::vector<editor::diag::NormalsOct16Part> parts(partCount);
        for (u32 pi = 0u; pi < partCount; ++pi) {
            u32 cStart = 0u, cCount = 0u, nCount = 0u;
            if (!r.readU32(cStart) || !r.readU32(cCount) || !r.readU32(nCount)) {
                setLastError("Malformed DNRM part");
                return 0u;
            }
            const u64 partNeed = static_cast<u64>(cCount) * 4ull + static_cast<u64>(nCount) * 8ull;
            if (partNeed > static_cast<u64>(r.len - r.pos)) {
                setLastError("Malformed DNRM part");
                return 0u;
            }
            partRenderIdx[pi].resize(cCount);
            if (cCount > 0u) {
                std::memcpy(partRenderIdx[pi].data(), r.ptr + r.pos, static_cast<size_t>(cCount) * 4u);
                r.pos += static_cast<size_t>(cCount) * 4u;
            }
            partNormRecs[pi].resize(static_cast<size_t>(nCount) * 2u);
            if (nCount > 0u) {
                std::memcpy(partNormRecs[pi].data(), r.ptr + r.pos, static_cast<size_t>(nCount) * 8u);
                r.pos += static_cast<size_t>(nCount) * 8u;
            }
            parts[pi] = {cStart, cCount, nCount, partRenderIdx[pi], partNormRecs[pi]};
        }
        if (r.pos != r.len) {
            setLastError("Trailing bytes in DNRM");
            return 0u;
        }
        editor::diag::NormalsAuditReport rep{};
        std::string err;
        const auto st = editor::diag::evaluateNormalsOct16(totalNormals, meshIndices, parts, reqCorners, rep, err);
        w.tag("DNRO");
        w.u32v(static_cast<u32>(st));
        w.u32v(rep.records);
        w.u32v(rep.corners);
        w.u32v(rep.invalidAliases);
        w.u32v(rep.logicalVertexMismatches);
        w.u32v(rep.invalidNormals);
        w.u32v(static_cast<u32>(rep.samples.size()));
        for (const auto& s : rep.samples) {
            w.u32v(s.corner);
            w.u32v(s.vertex);
            w.f32v(s.normal[0]);
            w.f32v(s.normal[1]);
            w.f32v(s.normal[2]);
        }
        w.str(err);
        return storeBytesResult(std::move(w.out));
    }

    if (std::memcmp(ptr, "DPIX", 4u) == 0) {
        u8 flags = 0u, p1 = 0u, p2 = 0u, p3 = 0u;
        u32 count = 0u;
        if (!r.readTag("DPIX") || !r.readU8(flags) || !r.readU8(p1) || !r.readU8(p2) || !r.readU8(p3) ||
            !r.readU32(count) || count > (std::numeric_limits<u32>::max() / 32u) ||
            !r.rem(static_cast<size_t>(count) * 32u) || r.pos + static_cast<size_t>(count) * 32u != r.len) {
            setLastError("Malformed DPIX packet");
            return 0u;
        }
        std::vector<std::array<f64, 4>> rgba(count);
        for (u32 i = 0u; i < count; ++i) {
            for (u32 c = 0u; c < 4u; ++c) r.readF64(rgba[i][c]);
        }
        const auto s = editor::diag::summarizePixelProbe(rgba, (flags & 1u) != 0u, (flags & 2u) != 0u);
        w.tag("DPXO");
        w.u32v(0u);
        w.u32v(s.count);
        w.u32v(s.nonBackgroundPixels);
        w.f64v(s.meanLuma);
        return storeBytesResult(std::move(w.out));
    }

    if (std::memcmp(ptr, "VWIN", 4u) == 0) {
        u32 action = 0u, index = 0u, flags = 0u;
        if (!r.readTag("VWIN") || !r.readU32(action) || !r.readU32(index) || !r.readU32(flags) || r.pos != r.len) {
            setLastError("Malformed VWIN packet");
            return 0u;
        }
        editor::view::ViewStatus st = editor::view::ViewStatus::Ok;
        u32 outPrimary = gViewWindows.activeIndex();
        u32 outSlot = 0u;
        std::string err;
        switch (action) {
        case 0u: gViewWindows.reset(); outPrimary = gViewWindows.activeIndex(); break;
        case 1u: st = gViewWindows.open(static_cast<u8>(index > 255u ? 255u : index), (flags & 1u) != 0u, outPrimary, outSlot, err); break;
        case 2u: st = gViewWindows.focus(index, err); outPrimary = gViewWindows.activeIndex(); break;
        case 3u: st = gViewWindows.close(index, (flags & 1u) != 0u, outPrimary, err); break;
        case 4u: st = gViewWindows.setLayout(index, (flags & 1u) != 0u, err); outPrimary = gViewWindows.activeIndex(); break;
        case 5u: st = gViewWindows.setLifecycle(index, (flags & 1u) != 0u, (flags & 2u) != 0u, err); break;
        case 6u: outPrimary = gViewWindows.activeIndex(); break;
        default:
            setLastError("Unsupported VWIN action");
            return 0u;
        }
        const auto& rows = gViewWindows.entries();
        w.tag("VWOU");
        w.u32v(static_cast<u32>(st));
        w.u32v(outPrimary);
        w.u32v(outSlot);
        w.u32v(static_cast<u32>(rows.size()));
        for (const auto& e : rows) {
            w.u32v(e.index);
            w.u32v(e.slot);
            w.u8v(e.kind);
            w.u8v((e.single ? 1u : 0u) | (e.ready ? 2u : 0u) | (e.closing ? 4u : 0u) | (e.detached ? 8u : 0u));
            w.u8v(0u);
            w.u8v(0u);
        }
        w.str(err);
        return storeBytesResult(std::move(w.out));
    }

    if (std::memcmp(ptr, "DMSH", 4u) == 0) {
        u8 flags = 0u, p1 = 0u, p2 = 0u, p3 = 0u;
        u32 posFloatCount = 0u, idxCount = 0u, cellCount = 0u;
        Vec3d volOrigin{}, locOrigin{};
        if (!r.readTag("DMSH") || !r.readU8(flags) || !r.readU8(p1) || !r.readU8(p2) || !r.readU8(p3) ||
            !r.readU32(posFloatCount) || !r.readU32(idxCount) || !r.readU32(cellCount) ||
            !r.readF64(volOrigin.x) || !r.readF64(volOrigin.y) || !r.readF64(volOrigin.z) ||
            !r.readF64(locOrigin.x) || !r.readF64(locOrigin.y) || !r.readF64(locOrigin.z)) {
            setLastError("Malformed DMSH header");
            return 0u;
        }
        const u64 needBytes = static_cast<u64>(posFloatCount) * 4ull +
                              static_cast<u64>(idxCount) * 4ull +
                              static_cast<u64>(cellCount) * 12ull;
        if (needBytes != static_cast<u64>(r.len - r.pos)) {
            setLastError("Malformed DMSH payload length");
            return 0u;
        }
        std::vector<f32> posMm(posFloatCount);
        if (posFloatCount > 0u) {
            std::memcpy(posMm.data(), r.ptr + r.pos, static_cast<size_t>(posFloatCount) * 4u);
            r.pos += static_cast<size_t>(posFloatCount) * 4u;
        }
        std::vector<u32> idx(idxCount);
        if (idxCount > 0u) {
            std::memcpy(idx.data(), r.ptr + r.pos, static_cast<size_t>(idxCount) * 4u);
            r.pos += static_cast<size_t>(idxCount) * 4u;
        }
        std::vector<editor::diag::MeshDiagCellRange> cells(cellCount);
        for (u32 i = 0u; i < cellCount; ++i) {
            r.readU32(cells[i].id);
            r.readU32(cells[i].startVertex);
            r.readU32(cells[i].vertexCount);
        }
        editor::diag::MeshDiagReport rep{};
        std::string err;
        const auto st = editor::diag::evaluateMeshDiagnostics(
            posMm, idx, (flags & 1u) != 0u, volOrigin, locOrigin, cells, rep, err);
        w.tag("DMSO");
        w.u32v(static_cast<u32>(st));
        w.u8v((rep.finite ? 1u : 0u) | (rep.indicesValid ? 2u : 0u));
        w.u8v(0u); w.u8v(0u); w.u8v(0u);
        w.f64v(rep.signedVolume);
        w.str(rep.positionsSHA256);
        w.str(rep.indicesSHA256);
        w.u32v(static_cast<u32>(rep.cells.size()));
        for (const auto& c : rep.cells) {
            w.u32v(c.id);
            w.u32v(c.vertices);
            w.str(c.positionsSHA256);
        }
        w.str(err);
        return storeBytesResult(std::move(w.out));
    }

    setLastError("Unsupported diagnostics_view packet tag");
    return 0u;
}

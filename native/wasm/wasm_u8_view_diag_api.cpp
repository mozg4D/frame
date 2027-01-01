#include "frame_wasm_abi.hpp"
#include "core/expansion_budget.hpp"
#include "scene/viewport_camera.hpp"

#include "editor/gizmo_math.hpp"
#include "editor/render_diagnostics.hpp"
#include "editor/view_state.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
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
    bool words(u64 count, std::span<const u32>& out) noexcept {
        if (count > (len - pos) / sizeof(u32) || reinterpret_cast<uintptr_t>(ptr + pos) % alignof(u32)) return false;
        out = {reinterpret_cast<const u32*>(ptr + pos), static_cast<size_t>(count)};
        pos += out.size_bytes();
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

editor::view::ViewWindowRegistry  gViewWindows{};

} // namespace

// =============================================================================
// 1. Shading properties for the web renderer
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_open_view(uint32_t source, uint32_t* out) {
    if (!out || !readableRange(out, 6u, sizeof(uint32_t), alignof(uint32_t))) return 0;
    editor::view::WindowViews views;
    if (gViewWindows.open(source, views) != editor::view::ViewStatus::Ok) return 0;
    out[0] = views.root;
    out[1] = views.placement;
    std::copy(views.pane.begin(), views.pane.end(), out + 2);
    return 1;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_close_view(uint32_t root) {
    return gViewWindows.close(root);
}

FRAME_WASM_EXPORT uint32_t frame_wasm_shading_flags(uint32_t ordinal) {
    using namespace editor::view;
    return ordinal < kShadingCount ? packShadingInfo(static_cast<ShadingHashCode>(ordinal)) : UINT32_MAX;
}

// =============================================================================
// 2. Pole-safe view basis, camera framing & scene-safe clip planes (in-place f64)
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_view_camera_math_v1(uint32_t op,
                                                          double* buf,
                                                          uint32_t count) {
    setLastError({});
    // In-place Float64 records. The first field in every operation is the
    // canonical view kind. The ABI never accepts a partially written record.
    static constexpr uint32_t sizes[]{12, 15, 19, 7, 7, 13, 16, 17, 12, 48, 61, 17, 13, 32};
    if (op >= std::size(sizes) || count != sizes[op] ||
        !buf || !readableRange(buf, count, sizeof(double), alignof(double))) {
        setLastError("Invalid view_camera_math record");
        return 0u;
    }
    using namespace editor::view;
    if (!(buf[0] >= 0 && buf[0] <= 3) || buf[0] != std::trunc(buf[0])) {
        setLastError("Invalid view kind");
        return 0u;
    }
    const auto k = static_cast<u8>(buf[0]);
    if (op == 8u) {
        const auto pose = OrbitSpace::initial(k);
        std::copy(pose.begin(), pose.end(), buf);
        return 1u;
    }
    if (op == 9u || op == 10u) {
        // Common header [active, roll, scale, centerMm(3)]. Decode all four
        // panes in one call, including the sparse 12-value file representation.
        const OrbitSpace space{{buf[3], buf[4], buf[5]}, buf[2], buf[1]};
        if (!std::isfinite(space.scale) || !(space.scale > 0.0) || !std::isfinite(space.roll)) {
            setLastError("Invalid camera normalization");
            return 0u;
        }
        if (op == 9u) {
            if (buf[6] != 12 && buf[6] != 23 && buf[6] != 27) {
                setLastError("Invalid camera layout");
                return 0u;
            }
            const auto n = static_cast<u32>(buf[6]);
            CameraArray input{};
            std::copy_n(buf + 7, n, input.begin());
            if (!validCameraRecord({input.data(), n})) {
                setLastError("Invalid camera values");
                return 0u;
            }
            const u32 panes = n == 12 ? 1u : 4u;
            for (u8 i = 0; i < panes; ++i) {
                const auto pose = space.restore(i, input.data());
                std::copy(pose.begin(), pose.end(), buf + 12 * i);
            }
            return panes;
        }
        PaneLayout layout{k, buf[6] != 0};
        for (u8 i = 0; i < 4; ++i) {
            const auto v = buf[9+i];
            if (!(v >= 0 && v < kShadingCount) || v != std::trunc(v)) {
                setLastError("Invalid shading ordinal");
                return 0u;
            }
            layout.shading[i] = static_cast<u8>(v);
        }
        CameraArray result{};
        const auto n = space.record(result, layout, buf[7] != 0, buf[8] != 0, buf + 13);
        if (!validCameraRecord({result.data(), n})) {
            setLastError("Invalid camera pose");
            return 0u;
        }
        std::copy_n(result.begin(), n, buf);
        return static_cast<u32>(n);
    }
    if (op == 0u || op >= 3u) {
        const f64 yaw = buf[1], pitch = buf[2], roll = k ? 0.0 : buf[3];
        // A WASM instance processes each record synchronously. Split views
        // reuse their own basis when drawing handles and successive overlays.
        struct Axes {
            f64 yaw = std::numeric_limits<f64>::quiet_NaN(), pitch{}, roll{};
            CameraBasis basis;
        };
        static Axes cache[4];
        auto& axes = cache[k];
        if (yaw != axes.yaw || pitch != axes.pitch || roll != axes.roll) {
            if (!std::isfinite(yaw) || !std::isfinite(pitch) || !std::isfinite(roll)) {
                setLastError("Non-finite camera angles");
                return 0u;
            }
            axes = {yaw, pitch, roll, computeViewBasis(k, yaw, pitch, roll)};
        }
        const auto& b = axes.basis;
        const auto vec = [&](int i) { return Vec3d{buf[i], buf[i+1], buf[i+2]}; };
        const auto store = [&](int i, Vec3d p) { buf[i]=p.x; buf[i+1]=p.y; buf[i+2]=p.z; };
        if (op == 11u) {
            auto pivot = vec(11), orbit = vec(14);
            b.rebase(vec(4), vec(7), buf[10], pivot, orbit);
            store(0, pivot);
            store(3, orbit);
            return 1u;
        }
        if (op == 3u || op == 4u) {
            store(0, op == 3u ? b.toView(vec(4)) : b.fromView(vec(4)));
            return 1u;
        }
        if (op == 0u) {
            if (!(buf[4] > 0 && buf[4] < 180)) {
                setLastError("Invalid camera field of view");
                return 0u;
            }
            const f64 tanHalf = std::tan(buf[4] * std::numbers::pi / 360.0);
            store(0, b.right);
            store(3, b.up);
            store(6, b.forward);
            buf[9] = b.parity;
            buf[10] = 1.0 / tanHalf;
            buf[11] = tanHalf;
            return 1u;
        }
        const f64 panX = buf[4], panY = buf[5];
        const auto orbit = vec(6);
        if (op == 12u) {
            store(0, k ? b.focusMm(panX, panY, orbit, vec(9), buf[12])
                       : b.positionMm(panX, panY, orbit, vec(9), buf[12]));
            return 1u;
        }
        if (op == 5u) {
            store(0, b.positionMm(panX, panY, orbit, vec(9), buf[12]));
            store(3, b.right);
            store(6, b.up);
            store(9, b.forward);
            buf[12] = b.parity;
            return 1u;
        }
        const f64 halfHeight = 1.0 / buf[9];
        if (op == 6u || op == 13u) {
            const f64 nearPlane = buf[14], farPlane = buf[15];
            const auto ray = screenRay({buf[10], buf[11]}, {buf[12], buf[13]}, k != 0u, halfHeight,
                b.eye(panX, panY, orbit, k ? nearPlane : 0.0), b.right, b.up, b.forward);
            if (op == 13u) {
                // The viewport uses the pick ray's origin, including its orthographic near offset.
                // Ray record + center(3), scale, pivot(3), three basis columns(9).
                const auto scale = buf[19];
                if (!(scale > 0) || !std::isfinite(scale)) {
                    setLastError("Invalid camera normalization");
                    return 0u;
                }
                Mat4d basis{};
                for (int i = 0; i < 3; ++i) std::copy_n(buf + 23 + i * 3, 3, basis.m + i * 4);
                const Vec3d toEye = CameraBasis::worldMm(ray.origin, vec(16), scale) - vec(20);
                const auto signs = editor::gizmo_math::computeReflectionSigns(true, toEye, basis);
                std::copy(signs.begin(), signs.end(), buf);
                return 1u;
            }
            store(0, ray.origin);
            store(3, ray.direction);
            buf[6] = k ? 0.0 : nearPlane;
            buf[7] = k ? farPlane - nearPlane : farPlane;
            return 1u;
        }
        const auto p = b.toView(vec(10));
        const f64 depth = 3.2 - p.z - orbit.z;
        const auto point = viewPixel(p.x + orbit.x + panX, p.y + orbit.y + panY,
            k ? halfHeight : depth * halfHeight, buf[15], buf[16]);
        buf[0] = buf[13] + point.x;
        buf[1] = buf[14] + point.y;
        buf[2] = k || depth > 0 ? 1.0 : 0.0;
        return 1u;
    }
    if (op == 1u) {
        // In: [webKind, minMm(3), maxMm(3), yaw, pitch, roll, fovDeg, sceneScale, centerMm(3)] (15)
        // Out: [targetMm(3), orbitPivotNorm(3), orbitOffsetNorm(3), radiusMm, distMm, orthoHalfHMm, depthNorm, zoomNorm] (14)
        const FramingPlan p = planCameraFraming(
            k,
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
    {
        f64 nearN = 0.0, farN = 0.0;
        const bool ok = computeClipPlanes(
            k, buf[1], buf[2], buf[3],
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
}

// =============================================================================
// 3. The host owns the current origin for each viewport and path tracer.
// =============================================================================
FRAME_WASM_EXPORT uint32_t frame_wasm_needs_rebase(double x, double y, double z,
                                                    double ax, double ay, double az, uint32_t active) {
    return editor::view::needsRebase({x, y, z}, {ax, ay, az}, active != 0);
}

// =============================================================================
// 4. Toolbar and shortcut toggles. API commands use the session dispatcher.
FRAME_WASM_EXPORT uint32_t frame_wasm_view_tools(uint32_t before, uint32_t mask, uint32_t values) {
    return editor::view::resolveViewTools(before, mask, values);
}

// 5. Render samples, phase state machine and export preflight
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
        outBuf[0] = clampRenderSamples(inBuf[0]);
        return 0u;
    }
    const auto safeU32 = [](f64 v) noexcept -> u32 {
        if (!std::isfinite(v) || v <= 0.0) return 0u;
        return v >= UINT32_MAX ? UINT32_MAX : static_cast<u32>(v);
    };
    if (op == 1u) {
        // ComputePhase:
        // in header (15): [isPT, hasErrors, syncPending, hasExportJob, exportProgress, exportSamples, targetSamples,
        //                  hasCamera, previewActive, hasOutputImage, outputSamples, ptGlobalHasImg, ptGlobalSamples,
        //                  activeViewIdx, viewCount]
        // followed by viewCount * 6: [viewIdx, hasImg, staticSamples, pendingSlice, wasBootstrap, interactive]
        // out: [phase, running, progress, samples, targetSamples, visible, hasImage, interactive, slicing, viewPhase[0..N-1]]
        if (inN < 15u || outN < 9u) return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        const f64 vcRaw = inBuf[14];
        if (!std::isfinite(vcRaw) || vcRaw < 0 || vcRaw != std::trunc(vcRaw) ||
            vcRaw > (inN - 15u) / 6u || vcRaw > outN - 9u) {
            return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        }
        const u32 vc = static_cast<u32>(vcRaw);
        if (vc && u64(vc) * (sizeof(RenderViewPhaseRow) + sizeof(RenderPhase)) > ExpansionBudget::remainingBytes())
            return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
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
        if (inN != 9u || outN < 3u) return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
        const f64 kRaw = inBuf[0];
        if (!std::isfinite(kRaw) || std::trunc(kRaw) != kRaw || kRaw < 0.0 || kRaw > 4.0) {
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
        RenderExportPlan plan{};
        std::string err;
        const auto st = preflightRenderExport(
            static_cast<RenderExportKind>(static_cast<u8>(kRaw)),
            inBuf[1] != 0.0, inBuf[2] != 0.0,
            startF, endF, totalF,
            safeU32(inBuf[6]), safeU32(inBuf[7]), safeU32(inBuf[8]),
            plan, err);
        if (st != editor::view::ViewStatus::Ok) {
            setLastError(err);
            return static_cast<u32>(st);
        }
        outBuf[0] = static_cast<f64>(plan.firstFrame);
        outBuf[1] = static_cast<f64>(plan.lastFrame);
        outBuf[2] = static_cast<f64>(plan.frameCount);
        return 0u;
    }

    return static_cast<u32>(editor::view::ViewStatus::InvalidArgument);
}

// =============================================================================
// 6. Diagnostics (DNRM normals, DPIX pixel summary and DMSH mesh)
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
        std::span<const u32> meshIndices, reqCorners;
        std::vector<editor::diag::NormalsOct16Part> parts;
        ExpansionBudget storage{ExpansionBudget::remainingBytes()};
        if (!r.readTag("DNRM") || !r.readU32(totalNormals) || !r.readU32(cornerCount) ||
            !r.readU32(reqCount) || !r.readU32(partCount) ||
            !r.words(cornerCount, meshIndices) || !r.words(reqCount, reqCorners) ||
            partCount > (r.len - r.pos) / (3 * sizeof(u32)) || !storage.reserve(parts, partCount)) {
            setLastError("Malformed DNRM header or insufficient storage");
            return 0u;
        }
        for (u32 pi = 0; pi < partCount; ++pi) {
            auto& part = parts.emplace_back();
            if (!r.readU32(part.cornerStart) || !r.readU32(part.cornerCount) || !r.readU32(part.normalCount) ||
                !r.words(part.cornerCount, part.renderIndices) || !r.words(u64(part.normalCount) * 2, part.normalRecords)) {
                setLastError("Malformed DNRM part");
                return 0u;
            }
        }
        if (r.pos != r.len) {
            setLastError("Trailing bytes in DNRM");
            return 0u;
        }
        editor::diag::NormalsAuditReport rep{};
        std::string err;
        const auto st = editor::diag::evaluateNormalsOct16(totalNormals, meshIndices, parts, reqCorners, rep, err);
        if (!ExpansionBudget{ExpansionBudget::remainingBytes()}.reserve(w.out, 36 + u64(rep.samples.size()) * 20 + err.size())) {
            setLastError("Insufficient storage for DNRO");
            return 0u;
        }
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

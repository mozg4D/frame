#include "editor/render_diagnostics.hpp"

#include "editor/material_edit.hpp"
#include "render/sample_count.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace frame::editor::render_cfg {
namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0u; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
    return out;
}

} // namespace

std::string_view renderPhaseName(RenderPhase p) noexcept {
    switch (p) {
    case RenderPhase::Idle:        return "idle";
    case RenderPhase::Preparing:   return "preparing";
    case RenderPhase::Interactive: return "interactive";
    case RenderPhase::Refining:    return "refining";
    case RenderPhase::Complete:    return "complete";
    case RenderPhase::Exporting:   return "exporting";
    case RenderPhase::Error:       return "error";
    }
    return "idle";
}

bool parseRenderExportKind(std::string_view raw, bool allowDesktopAliases, RenderExportKind& out) noexcept {
    if (raw == "image") { out = RenderExportKind::Image; return true; }
    if (raw == "video") { out = RenderExportKind::Video; return true; }
    if (!allowDesktopAliases) return false;
    const std::string lc = toLowerAscii(raw);
    if (lc == "image")    { out = RenderExportKind::Image; return true; }
    if (lc == "video")    { out = RenderExportKind::Video; return true; }
    if (lc == "view")     { out = RenderExportKind::View; return true; }
    if (lc == "png")      { out = RenderExportKind::Png; return true; }
    if (lc == "sequence") { out = RenderExportKind::Sequence; return true; }
    return false;
}

u32 clampRenderSamples(f64 raw, u32 fallback, u32 maxSamples) noexcept {
    const u32 hi = maxSamples >= 1u ? maxSamples : 1u;
    if (!std::isfinite(raw)) {
        return std::clamp(fallback >= 1u ? fallback : 1u, 1u, hi);
    }
    const f64 clamped = std::clamp(raw, 1.0, static_cast<f64>(hi));
    const f64 rounded = std::floor(clamped + 0.5);
    return static_cast<u32>(std::clamp(rounded, 1.0, static_cast<f64>(hi)));
}

NormalizedRenderSettings normalizeRenderSettings(bool usePathTracer,
                                                 f64 rawSamples,
                                                 u8 rawEnvMode,
                                                 bool realtimeDuringNav,
                                                 bool realtime,
                                                 f64 rawResX,
                                                 f64 rawResY,
                                                 f64 rawFovDeg,
                                                 u32 maxSamples) noexcept {
    NormalizedRenderSettings out{};
    out.usePathTracer = usePathTracer;
    out.samples = clampRenderSamples(rawSamples, kDefaultRenderSamples, maxSamples);
    out.envMode = rawEnvMode <= static_cast<u8>(EnvMode::Image)
        ? static_cast<EnvMode>(rawEnvMode) : EnvMode::Default;
    out.realtimeDuringNav = realtimeDuringNav;
    out.realtime = realtime;
    out.resX = (std::isfinite(rawResX) && rawResX >= 1.0)
        ? static_cast<u32>(std::clamp(std::floor(rawResX + 0.5), 1.0, 16384.0)) : 1920u;
    out.resY = (std::isfinite(rawResY) && rawResY >= 1.0)
        ? static_cast<u32>(std::clamp(std::floor(rawResY + 0.5), 1.0, 16384.0)) : 1080u;
    out.fovDeg = std::isfinite(rawFovDeg) ? std::clamp(rawFovDeg, 1.0, 175.0) : 45.0;
    return out;
}

bool isPathTracedView(u32 viewIdx,
                      view::ShadingHashCode shading,
                      bool hasEnabledPtCamera,
                      bool previewActive) noexcept {
    if (view::isRenderShading(shading)) return true;
    return viewIdx == 0u && hasEnabledPtCamera && previewActive && view::isSurfaceShading(shading);
}

RenderPhaseSummary computeRenderPhase(const RenderPhaseInput& in) {
    RenderPhaseSummary out{};
    const u32 target = in.isPathTracer ? std::max(1u, in.targetSamples) : 1u;
    const bool activePT = in.isPathTracer && !in.activeViews.empty();

    out.targetSamples = target;
    out.viewPhases.reserve(in.activeViews.size());

    const RenderViewPhaseRow* primaryView = nullptr;
    const RenderViewPhaseRow* refiningView = nullptr;
    bool anyViewHasImage = false;
    bool anyPreparing = false;
    bool anyInteractive = false;
    bool anySlicing = false;
    bool allComplete = !in.activeViews.empty();

    for (const auto& v : in.activeViews) {
        RenderPhase vp = RenderPhase::Idle;
        if (in.hasErrors) {
            vp = RenderPhase::Error;
        } else if (in.syncPending || !v.hasImage) {
            vp = RenderPhase::Preparing;
        } else if (v.interactive) {
            vp = RenderPhase::Interactive;
        } else {
            vp = (!v.pendingSlice && !v.wasBootstrap && v.staticSamples >= target)
                ? RenderPhase::Complete : RenderPhase::Refining;
        }
        out.viewPhases.push_back(vp);
        if (v.hasImage) anyViewHasImage = true;
        if (vp == RenderPhase::Preparing) anyPreparing = true;
        if (vp == RenderPhase::Interactive) anyInteractive = true;
        if (v.pendingSlice) anySlicing = true;
        if (vp != RenderPhase::Complete) {
            allComplete = false;
            if (!refiningView) refiningView = &v;
        }
        if (v.viewIndex == in.activeViewIndex) primaryView = &v;
    }
    if (!primaryView) {
        for (const auto& v : in.activeViews) {
            if (v.viewIndex == 0u) { primaryView = &v; break; }
        }
    }
    if (!primaryView && !in.activeViews.empty()) primaryView = &in.activeViews.front();
    if (!refiningView) refiningView = primaryView;

    const bool ptReady = in.isPathTracer && (anyViewHasImage || in.ptGlobalHasImage);
    const bool visible = activePT || (in.hasCamera && in.previewActive);

    RenderPhase phase = RenderPhase::Idle;
    if (in.hasExportJob) {
        phase = RenderPhase::Exporting;
    } else if (in.isPathTracer && in.hasErrors) {
        phase = RenderPhase::Error;
    } else if (activePT) {
        if (anyPreparing) phase = RenderPhase::Preparing;
        else if (anyInteractive) phase = RenderPhase::Interactive;
        else phase = allComplete ? RenderPhase::Complete : RenderPhase::Refining;
    } else if (in.hasOutputImage || visible) {
        phase = RenderPhase::Complete;
    }

    u32 samples = 1u;
    if (in.isPathTracer) {
        if (in.hasExportJob) samples = in.exportSamples;
        else if (primaryView) samples = primaryView->staticSamples;
        else if (in.hasOutputImage) samples = in.outputSamples;
        else samples = in.ptGlobalSamples;
    }

    const bool running = in.hasExportJob ||
        (activePT && phase != RenderPhase::Complete && phase != RenderPhase::Error);

    f64 progress = 0.0;
    if (in.hasExportJob) {
        progress = std::isfinite(in.exportProgress) ? std::clamp(in.exportProgress, 0.0, 1.0) : 0.0;
    } else if (in.isPathTracer && activePT) {
        if (phase == RenderPhase::Preparing || phase == RenderPhase::Interactive) {
            progress = 0.0;
        } else if (phase == RenderPhase::Complete) {
            progress = 1.0;
        } else {
            const u32 refSamples = refiningView ? refiningView->staticSamples : 0u;
            progress = std::min(1.0, static_cast<f64>(refSamples) / static_cast<f64>(target));
        }
    } else {
        progress = (phase == RenderPhase::Complete) ? 1.0 : 0.0;
    }

    out.phase       = phase;
    out.running     = running;
    out.progress    = progress;
    out.samples     = samples;
    out.visible     = visible;
    out.hasImage    = in.hasOutputImage || ptReady;
    out.interactive = anyInteractive;
    out.slicing     = anySlicing;
    return out;
}

view::ViewStatus preflightRenderExport(RenderExportKind kind,
                                       bool hasCamera,
                                       bool exportBusy,
                                       i64 startFrame,
                                       i64 endFrame,
                                       i64 totalFrames,
                                       u32 resX,
                                       u32 resY,
                                       u32 maxTexDim,
                                       u32 targetSamples,
                                       RenderExportPlan& outPlan,
                                       std::string& outError) {
    outPlan = RenderExportPlan{};
    outError.clear();
    if (!hasCamera) {
        outError = "Enable a Camera object before exporting";
        return view::ViewStatus::InvalidArgument;
    }
    if (exportBusy) {
        outError = "A render export is already in progress";
        return view::ViewStatus::Busy;
    }
    if (resX == 0u || resY == 0u || (maxTexDim > 0u && (resX > maxTexDim || resY > maxTexDim))) {
        outError = "Camera resolution exceeds supported GPU texture limits";
        return view::ViewStatus::OutOfRange;
    }

    const i64 maxF = totalFrames >= 0 ? totalFrames : 0;
    if (startFrame < 0 || endFrame < startFrame || endFrame > maxF) {
        outError = "Invalid export frame range";
        return view::ViewStatus::OutOfRange;
    }
    const i64 diff = endFrame - startFrame;
    if (diff < 0 || diff >= 1000000) {
        outError = "Invalid export frame range";
        return view::ViewStatus::OutOfRange;
    }
    const bool isVideo = (kind == RenderExportKind::Video || kind == RenderExportKind::Sequence);
    const i64 first = isVideo ? startFrame : 0;
    const i64 last  = isVideo ? endFrame : 0;
    const u32 count = isVideo ? static_cast<u32>(diff + 1) : 1u;

    const u32 spp = std::max(1u, targetSamples);
    const auto batch = frame::render::pathSampleBatch(0u, spp, spp, 0u, false);
    outPlan.kind       = kind;
    outPlan.firstFrame = first;
    outPlan.lastFrame  = last;
    outPlan.frameCount = count;
    outPlan.resX       = resX;
    outPlan.resY       = resY;
    outPlan.batchSpp   = std::max(1u, batch.count);
    return view::ViewStatus::Ok;
}

} // namespace frame::editor::render_cfg

namespace frame::editor::diag {

void oct16Decode(u32 packed, f32 out3[3]) noexcept {
    auto snorm16 = [](u32 bits) noexcept -> f64 {
        const i16 s = static_cast<i16>(bits & 0xFFFFu);
        const f64 v = static_cast<f64>(s) / 32767.0;
        return v < -1.0 ? -1.0 : v;
    };
    f64 x = snorm16(packed & 0xFFFFu);
    f64 y = snorm16(packed >> 16u);
    f64 z = 1.0 - std::abs(x) - std::abs(y);
    if (z < 0.0) {
        const f64 ax = x;
        x = (1.0 - std::abs(y)) * (ax >= 0.0 ? 1.0 : -1.0);
        y = (1.0 - std::abs(ax)) * (y >= 0.0 ? 1.0 : -1.0);
    }
    const f64 len = std::hypot(x, y, z);
    const f64 inv = len > 0.0 ? (1.0 / len) : 1.0;
    out3[0] = static_cast<f32>(x * inv);
    out3[1] = static_cast<f32>(y * inv);
    out3[2] = static_cast<f32>(z * inv);
}

u32 oct16Encode(const f32 n[3]) noexcept {
    f64 x = static_cast<f64>(n[0]);
    f64 y = static_cast<f64>(n[1]);
    f64 z = static_cast<f64>(n[2]);
    const f64 l1 = std::abs(x) + std::abs(y) + std::abs(z);
    if (!(l1 > 0.0) || !std::isfinite(l1)) {
        x = 0.0; y = 0.0; z = 1.0;
    } else {
        x /= l1; y /= l1; z /= l1;
    }
    if (z < 0.0) {
        const f64 ax = x;
        x = (1.0 - std::abs(y)) * (ax >= 0.0 ? 1.0 : -1.0);
        y = (1.0 - std::abs(ax)) * (y >= 0.0 ? 1.0 : -1.0);
    }
    auto toSnorm = [](f64 v) noexcept -> u32 {
        const f64 c = std::clamp(v, -1.0, 1.0);
        const i32 q = static_cast<i32>(std::round(c * 32767.0));
        return static_cast<u32>(static_cast<u16>(static_cast<i16>(q)));
    };
    return toSnorm(x) | (toSnorm(y) << 16u);
}

view::ViewStatus evaluateNormalsOct16(u32 totalNormalCount,
                                      std::span<const u32> meshIndices,
                                      std::span<const NormalsOct16Part> parts,
                                      std::span<const u32> requestedCorners,
                                      NormalsAuditReport& outReport,
                                      std::string& outError) {
    outReport = NormalsAuditReport{};
    outError.clear();
    const u32 cornerTotal = static_cast<u32>(meshIndices.size());
    for (u32 c : requestedCorners) {
        if (c >= cornerTotal) {
            outError = "Corner is outside mesh";
            return view::ViewStatus::InvalidArgument;
        }
    }
    outReport.records = totalNormalCount;
    outReport.corners = cornerTotal;

    std::unordered_set<u32> wantSet;
    wantSet.reserve(requestedCorners.size() * 2u + 1u);
    for (u32 c : requestedCorners) wantSet.insert(c);

    for (const auto& part : parts) {
        if (part.renderIndices.size() < part.cornerCount ||
            (part.normalRecords.size() / 2u) < part.normalCount ||
            part.cornerStart > cornerTotal ||
            part.cornerCount > cornerTotal - part.cornerStart) {
            outError = "Invalid mesh normal part range";
            return view::ViewStatus::InvalidArgument;
        }
        for (u32 i = 0u; i < part.cornerCount; ++i) {
            const u32 alias = part.renderIndices[i];
            const u32 corner = part.cornerStart + i;
            if (alias >= part.normalCount) {
                ++outReport.invalidAliases;
                continue;
            }
            const u32 vertex = part.normalRecords[static_cast<size_t>(alias) * 2u];
            if (vertex != meshIndices[corner]) {
                ++outReport.logicalVertexMismatches;
            }
            f32 n[3]{};
            oct16Decode(part.normalRecords[static_cast<size_t>(alias) * 2u + 1u], n);
            const f32 len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!std::isfinite(len) || len < 0.9f || len > 1.1f) {
                ++outReport.invalidNormals;
            }
            if (!wantSet.empty() && wantSet.contains(corner)) {
                NormalSample s{};
                s.corner = corner;
                s.vertex = vertex;
                s.normal[0] = n[0];
                s.normal[1] = n[1];
                s.normal[2] = n[2];
                outReport.samples.push_back(s);
            }
        }
    }
    return view::ViewStatus::Ok;
}

view::ViewStatus evaluateNormalsF32(std::span<const Vec3f> normals,
                                    std::span<const u32> meshIndices,
                                    std::span<const u32> requestedCorners,
                                    bool hasExplicitCorners,
                                    NormalsAuditReport& outReport,
                                    std::string& outError) {
    outReport = NormalsAuditReport{};
    outError.clear();
    const u32 cornerTotal = static_cast<u32>(meshIndices.size());
    if (hasExplicitCorners) {
        for (u32 c : requestedCorners) {
            if (c >= cornerTotal) {
                outError = "Corner index out of range";
                return view::ViewStatus::InvalidArgument;
            }
        }
    }
    outReport.records = static_cast<u32>(normals.size());
    outReport.corners = cornerTotal;

    for (size_t i = 0u; i < normals.size(); ++i) {
        const Vec3f& n = normals[i];
        const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        if (!std::isfinite(len) || len < 0.9f || len > 1.1f) {
            ++outReport.invalidNormals;
        }
        if (!hasExplicitCorners && outReport.samples.size() < 16u) {
            NormalSample s{};
            s.corner = static_cast<u32>(i);
            s.vertex = static_cast<u32>(i);
            s.normal[0] = n.x;
            s.normal[1] = n.y;
            s.normal[2] = n.z;
            outReport.samples.push_back(s);
        }
    }
    if (hasExplicitCorners) {
        outReport.samples.reserve(requestedCorners.size());
        for (u32 ci : requestedCorners) {
            const u32 vi = meshIndices[ci];
            NormalSample s{};
            s.corner = ci;
            s.vertex = vi;
            if (vi < normals.size()) {
                s.normal[0] = normals[vi].x;
                s.normal[1] = normals[vi].y;
                s.normal[2] = normals[vi].z;
            } else {
                ++outReport.invalidAliases;
            }
            outReport.samples.push_back(s);
        }
    } else {
        for (u32 vi : meshIndices) {
            if (vi >= normals.size()) ++outReport.invalidAliases;
        }
    }
    return view::ViewStatus::Ok;
}

PixelProbeSummary summarizePixelProbe(std::span<const std::array<f64, 4>> rgba,
                                      bool rendered,
                                      bool linear) noexcept {
    PixelProbeSummary out{};
    out.count = static_cast<u32>(rgba.size());
    f64 luma = 0.0;
    for (const auto& c : rgba) {
        if (rendered) {
            luma += 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
        } else {
            if (std::abs(c[0] - 16.0) > 3.0 ||
                std::abs(c[1] - 16.0) > 3.0 ||
                std::abs(c[2] - 16.0) > 3.0) {
                ++out.nonBackgroundPixels;
            }
        }
    }
    if (rendered && !rgba.empty()) {
        out.meanLuma = luma / static_cast<f64>(rgba.size()) / (linear ? 1.0 : 255.0);
    }
    return out;
}

view::ViewStatus evaluateMeshDiagnostics(std::span<const f32> positionsMm,
                                         std::span<const u32> indices,
                                         bool hasVolumeOrigin,
                                         Vec3d volumeOriginMm,
                                         Vec3d localOriginMm,
                                         std::span<const MeshDiagCellRange> cellRanges,
                                         MeshDiagReport& outReport,
                                         std::string& outError) {
    outReport = MeshDiagReport{};
    outError.clear();
    if ((positionsMm.size() % 3u) != 0u) {
        outError = "positionsMm length must be a multiple of 3";
        return view::ViewStatus::InvalidArgument;
    }
    const size_t vCount = positionsMm.size() / 3u;
    bool finite = true;
    for (f32 v : positionsMm) {
        if (!std::isfinite(v)) { finite = false; break; }
    }
    bool indicesValid = (indices.size() % 3u) == 0u;
    if (indicesValid) {
        for (u32 idx : indices) {
            if (idx >= vCount) { indicesValid = false; break; }
        }
    }
    outReport.finite       = finite;
    outReport.indicesValid = indicesValid;

    // Exact Kahan compensated signed volume in mm^3 matching PWA diagnostics.mesh
    f64 volume = 0.0;
    f64 correction = 0.0;
    if (finite && indicesValid && vCount > 0u && indices.size() >= 3u) {
        const Vec3d orig = hasVolumeOrigin
            ? (volumeOriginMm - localOriginMm)
            : Vec3d{static_cast<f64>(positionsMm[0]), static_cast<f64>(positionsMm[1]), static_cast<f64>(positionsMm[2])};
        for (size_t i = 0u; i + 2u < indices.size(); i += 3u) {
            const size_t ia = static_cast<size_t>(indices[i + 0u]) * 3u;
            const size_t ib = static_cast<size_t>(indices[i + 1u]) * 3u;
            const size_t ic = static_cast<size_t>(indices[i + 2u]) * 3u;
            const f64 ax = static_cast<f64>(positionsMm[ia + 0u]) - orig.x;
            const f64 ay = static_cast<f64>(positionsMm[ia + 1u]) - orig.y;
            const f64 az = static_cast<f64>(positionsMm[ia + 2u]) - orig.z;
            const f64 bx = static_cast<f64>(positionsMm[ib + 0u]) - orig.x;
            const f64 by = static_cast<f64>(positionsMm[ib + 1u]) - orig.y;
            const f64 bz = static_cast<f64>(positionsMm[ib + 2u]) - orig.z;
            const f64 cx = static_cast<f64>(positionsMm[ic + 0u]) - orig.x;
            const f64 cy = static_cast<f64>(positionsMm[ic + 1u]) - orig.y;
            const f64 cz = static_cast<f64>(positionsMm[ic + 2u]) - orig.z;
            const f64 term = (ax * (by * cz - bz * cy) + ay * (bz * cx - bx * cz) + az * (bx * cy - by * cx)) / 6.0 - correction;
            const f64 next = volume + term;
            correction = (next - volume) - term;
            volume = next;
        }
    }
    outReport.signedVolume = volume;
    outReport.positionsSHA256 = material::sha256Hex(
        reinterpret_cast<const u8*>(positionsMm.data()), positionsMm.size() * sizeof(f32));
    outReport.indicesSHA256 = material::sha256Hex(
        reinterpret_cast<const u8*>(indices.data()), indices.size() * sizeof(u32));

    if (!cellRanges.empty()) {
        outReport.cells.reserve(cellRanges.size());
        for (const auto& cr : cellRanges) {
            if (cr.startVertex > vCount || cr.vertexCount > vCount - cr.startVertex) {
                outError = "Cells require valid general spline surface cell IDs";
                return view::ViewStatus::InvalidArgument;
            }
            const u8* base = reinterpret_cast<const u8*>(positionsMm.data() + static_cast<size_t>(cr.startVertex) * 3u);
            const size_t nBytes = static_cast<size_t>(cr.vertexCount) * 12u;
            outReport.cells.push_back({cr.id, cr.vertexCount, material::sha256Hex(base, nBytes)});
        }
    }
    return view::ViewStatus::Ok;
}

} // namespace frame::editor::diag

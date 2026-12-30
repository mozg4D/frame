#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/view_state.hpp"

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::render_cfg {

enum class EnvMode : u8 {
    Default = 0,
    Off     = 1,
    Image   = 2,
};

enum class RenderPhase : u8 {
    Idle        = 0,
    Preparing   = 1,
    Interactive = 2,
    Refining    = 3,
    Complete    = 4,
    Exporting   = 5,
    Error       = 6,
};

enum class RenderExportKind : u8 {
    Image    = 0,
    Video    = 1,
    View     = 2,
    Png      = 3,
    Sequence = 4,
};

inline constexpr u32 kDefaultRenderSamples = 64u;
inline constexpr u32 kMaxWebRenderSamples  = 0x7fffffffu;

std::string_view renderPhaseName(RenderPhase p) noexcept;
bool parseRenderExportKind(std::string_view raw, bool allowDesktopAliases, RenderExportKind& out) noexcept;
u32 clampRenderSamples(f64 raw, u32 fallback = kDefaultRenderSamples, u32 maxSamples = kMaxWebRenderSamples) noexcept;

struct NormalizedRenderSettings {
    bool    usePathTracer     = true;
    u32     samples           = kDefaultRenderSamples;
    EnvMode envMode           = EnvMode::Default;
    bool    realtimeDuringNav = true;
    bool    realtime          = true;
    u32     resX              = 1920u;
    u32     resY              = 1080u;
    f64     fovDeg            = 45.0;
};

NormalizedRenderSettings normalizeRenderSettings(bool usePathTracer,
                                                 f64 rawSamples,
                                                 u8 rawEnvMode,
                                                 bool realtimeDuringNav,
                                                 bool realtime,
                                                 f64 rawResX,
                                                 f64 rawResY,
                                                 f64 rawFovDeg,
                                                 u32 maxSamples = kMaxWebRenderSamples) noexcept;

bool isPathTracedView(u32 viewIdx,
                      view::ShadingHashCode shading,
                      bool hasEnabledPtCamera,
                      bool previewActive) noexcept;

struct RenderViewPhaseRow {
    u32  viewIndex     = 0u;
    bool hasImage      = false;
    u32  staticSamples = 0u;
    bool pendingSlice  = false;
    bool wasBootstrap  = false;
    bool interactive   = false;
};

struct RenderPhaseInput {
    bool isPathTracer     = false;
    bool hasErrors        = false;
    bool syncPending      = false;
    bool hasExportJob     = false;
    f64  exportProgress   = 0.0;
    u32  exportSamples    = 0u;
    u32  targetSamples    = 1u;
    bool hasCamera        = false;
    bool previewActive    = false;
    bool hasOutputImage   = false;
    u32  outputSamples    = 0u;
    bool ptGlobalHasImage = false;
    u32  ptGlobalSamples  = 0u;
    u32  activeViewIndex  = 0u;
    std::span<const RenderViewPhaseRow> activeViews;
};

struct RenderPhaseSummary {
    RenderPhase phase         = RenderPhase::Idle;
    bool        running       = false;
    f64         progress      = 0.0;
    u32         samples       = 0u;
    u32         targetSamples = 1u;
    bool        visible       = false;
    bool        hasImage      = false;
    bool        interactive   = false;
    bool        slicing       = false;
    std::vector<RenderPhase> viewPhases;
};

RenderPhaseSummary computeRenderPhase(const RenderPhaseInput& in);

struct RenderExportPlan {
    RenderExportKind kind       = RenderExportKind::Image;
    i64              firstFrame = 0;
    i64              lastFrame  = 0;
    u32              frameCount = 1u;
    u32              resX       = 1920u;
    u32              resY       = 1080u;
    u32              batchSpp   = 1u;
};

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
                                       std::string& outError);

} // namespace frame::editor::render_cfg

namespace frame::editor::diag {

inline constexpr u32 kDefaultDiagFrames = 3u;

void oct16Decode(u32 packed, f32 out3[3]) noexcept;
u32  oct16Encode(const f32 n[3]) noexcept;

struct NormalSample {
    u32 corner    = 0u;
    u32 vertex    = 0u;
    f32 normal[3] = {0.0f, 0.0f, 0.0f};
};

struct NormalsOct16Part {
    u32 cornerStart = 0u;
    u32 cornerCount = 0u;
    u32 normalCount = 0u;
    std::span<const u32> renderIndices; // length == cornerCount
    std::span<const u32> normalRecords; // length == normalCount * 2 (pairs of [vertexId, oct16])
};

struct NormalsAuditReport {
    u32 records                 = 0u;
    u32 corners                 = 0u;
    u32 invalidAliases          = 0u;
    u32 logicalVertexMismatches = 0u;
    u32 invalidNormals          = 0u;
    std::vector<NormalSample> samples;
};

view::ViewStatus evaluateNormalsOct16(u32 totalNormalCount,
                                      std::span<const u32> meshIndices,
                                      std::span<const NormalsOct16Part> parts,
                                      std::span<const u32> requestedCorners,
                                      NormalsAuditReport& outReport,
                                      std::string& outError);

view::ViewStatus evaluateNormalsF32(std::span<const Vec3f> normals,
                                    std::span<const u32> meshIndices,
                                    std::span<const u32> requestedCorners,
                                    bool hasExplicitCorners,
                                    NormalsAuditReport& outReport,
                                    std::string& outError);

struct PixelProbeSummary {
    u32 count               = 0u;
    u32 nonBackgroundPixels = 0u;
    f64 meanLuma            = 0.0;
};

PixelProbeSummary summarizePixelProbe(std::span<const std::array<f64, 4>> rgba,
                                      bool rendered,
                                      bool linear) noexcept;

struct MeshDiagCellRange {
    u32 id          = 0u;
    u32 startVertex = 0u;
    u32 vertexCount = 0u;
};

struct MeshDiagCellDigest {
    u32         id       = 0u;
    u32         vertices = 0u;
    std::string positionsSHA256;
};

struct MeshDiagReport {
    bool                             finite       = true;
    bool                             indicesValid = true;
    f64                              signedVolume = 0.0;
    std::string                      positionsSHA256;
    std::string                      indicesSHA256;
    std::vector<MeshDiagCellDigest>  cells;
};

view::ViewStatus evaluateMeshDiagnostics(std::span<const f32> positionsMm,
                                         std::span<const u32> indices,
                                         bool hasVolumeOrigin,
                                         Vec3d volumeOriginMm,
                                         Vec3d localOriginMm,
                                         std::span<const MeshDiagCellRange> cellRanges,
                                         MeshDiagReport& outReport,
                                         std::string& outError);

} // namespace frame::editor::diag

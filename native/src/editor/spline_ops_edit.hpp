#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame::editor::spline_ops {

enum class Status : u32 {
    Ok              = 0,
    NoOp            = 1,
    InvalidArgument = 2,
    Unsupported     = 3,
    MorphLocked     = 4,
};

constexpr const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:            return "OK";
    case Status::Unsupported:
    case Status::MorphLocked:     return "UNSUPPORTED";
    case Status::InvalidArgument:
    default:                      return "INVALID_ARGUMENT";
    }
}

enum class ElemMode : u8 {
    Object  = 0,
    Vertex  = 1,
    Edge    = 2,
    Polygon = 3,
};

using TangentAction = spline_authoring::TangentMode;
using spline_authoring::HandleTarget;

struct CageTopologyView {
    u32                              vertexCount = 0;
    std::span<const std::array<u32, 2>> segEnds;
    // Optional segment flags: bit0=boundary, bit1=haLive, bit2=hbLive
    std::span<const u8>              segFlags;
    // Optional free handle flags: bit0=inLive, bit1=outLive, bit2=present
    std::span<const u8>              vertFreeFlags;
    // CSR cell->segment ordinals (size = cellCount + 1 when non-empty)
    std::span<const u32>             cellEdgeOffsets;
    std::span<const u32>             cellEdges;
};

struct DeleteOpPlan {
    std::vector<u32>          deleteVertices;
    std::vector<u32>          deleteSegments;
    std::vector<HandleTarget> zeroHandles;
    bool                      clearComponentSelection = false;
};

Status planSplineDelete(const CageTopologyView& topo,
                        bool morphLocked,
                        bool ownerSelected,
                        ElemMode mode,
                        std::span<const u32> reqVerts,
                        std::span<const u32> reqSegs,
                        std::span<const u32> reqCells,
                        std::span<const HandleTarget> reqHandles,
                        DeleteOpPlan& out,
                        std::string* outError = nullptr);

constexpr bool shouldRemoveEmptyOwner(u32 remainingSegments) noexcept {
    return remainingSegments == 0u;
}

struct TangentOpPlan {
    TangentAction    action = TangentAction::Soft;
    std::vector<u32> vertices;
};

bool parseTangentAction(std::string_view raw, TangentAction& out) noexcept;

Status planSplineTangents(const CageTopologyView& topo,
                          u8 actionCode,
                          std::span<const u32> reqVerts,
                          std::span<const HandleTarget> reqHandles,
                          TangentOpPlan& out,
                          std::string* outError = nullptr);

struct TangentMenuState {
    bool showHard  = false;
    bool showSoft  = false;
    bool showEqual = false;
};

TangentMenuState classifyTangentMenu(const CageTopologyView& topo,
                                     std::span<const u32> targetVerts,
                                     std::span<const u32> chosenVerts);

struct LineCutOpPlan {
    bool             testDepth         = false;
    bool             hasSegmentsFilter = false;
    bool             hasCellsFilter    = false;
    std::vector<u32> segments;
    std::vector<u32> cells;
    ElemMode         postSelectMode    = ElemMode::Object;
};

Status planSplineLineCut(const CageTopologyView& topo,
                         bool morphLocked,
                         bool isPatchSurface,
                         bool ownerSelected,
                         bool visibleOnly,
                         bool surfaceShaded,
                         bool useSelection,
                         ElemMode mode,
                         bool hasExplicitSegs,
                         std::span<const u32> reqSegs,
                         std::span<const u32> selSegs,
                         std::span<const u32> selCells,
                         LineCutOpPlan& out,
                         std::string* outError = nullptr);

struct BevelOpPlan {
    bool             curve = false;
    bool             round = true;
    f64              sizeMm = 0.0;
    std::vector<u32> vertices;
    std::vector<u32> edges;
};

Status planSplineBevel(const CageTopologyView& topo,
                       bool morphLocked,
                       bool isStandaloneSpline,
                       bool parentIsSplinePatch,
                       f64 sizeMm,
                       bool round,
                       bool hasExplicitVerts,
                       std::span<const u32> reqVerts,
                       bool hasExplicitEdges,
                       std::span<const u32> reqEdges,
                       std::span<const u32> selVerts,
                       std::span<const u32> selSegs,
                       std::span<const u32> selCells,
                       BevelOpPlan& out,
                       std::string* outError = nullptr);

struct OutlineOpPlan {
    f64              distanceMm = 0.0;
    bool             inner      = false;
    std::vector<u32> segments;
};

Status planSplineOutline(const CageTopologyView& topo,
                         bool morphLocked,
                         f64 distanceMm,
                         bool inner,
                         bool hasExplicitSegs,
                         std::span<const u32> reqSegs,
                         std::span<const u32> selVerts,
                         std::span<const u32> selSegs,
                         std::span<const u32> selCells,
                         OutlineOpPlan& out,
                         std::string* outError = nullptr);

struct BorderOpPlan {
    bool             enabled          = false;
    bool             clearSourceCells = false;
    std::vector<u32> segments;
};

Status planSplineBorder(const CageTopologyView& topo,
                        bool morphLocked,
                        bool hasExplicitEnable,
                        bool enabled,
                        std::span<const u32> targetSegs,
                        BorderOpPlan& out,
                        std::string* outError = nullptr);

// The plan contains only changed rows. A repeated explicit request leaves
// cached source cells, authored version and history untouched.
Status editSplineBorder(SplineCageData& cage, std::span<const u32> segments, bool morphLocked,
                        std::optional<bool> enabled = {}, std::string* error = nullptr);

using spline_authoring::SplineCopyExtrudeArgs;
using spline_authoring::SplineExtrudeResult;

// Single portable implementation of Spline Ctrl-copy and Shift-extrude (delegates to spline_authoring).
Status applySplineCopyOrExtrude(SplineCageData& cage,
                                const SplineCopyExtrudeArgs& args,
                                SplineExtrudeResult& out,
                                std::string* outError = nullptr);

// Canonical port of `splineMaterialRanges` (index.html) for non-SplinePatch material range remapping.
struct CellLayoutRow {
    u32                      first = 0;
    u32                      count = 0;
    std::vector<std::string> edges;
};

struct EdgeOriginPair {
    std::string newKey;
    std::string origKey;
};

struct MaterialRangeRow {
    u32 dstFirst  = 0;
    u32 dstCount  = 0;
    u32 srcFirst  = kInvalidU32;
    u32 copyLimit = 0;
};

std::vector<MaterialRangeRow> planMaterialRemapRanges(std::span<const CellLayoutRow> from,
                                                      std::span<const CellLayoutRow> to,
                                                      std::span<const EdgeOriginPair> origins);

// Most operations need connectivity only. Border reads the boundary bit,
// and the tangent menu also needs the live handles on both ends.
enum class CageDetails { Connectivity, Border, Tangents };

inline u8 handleFlags(Vec3d a, Vec3d b) noexcept {
    return static_cast<u8>((length(a) > 1e-12 ? 1u : 0u) | (length(b) > 1e-12 ? 2u : 0u));
}

struct BuiltCageTopology {
    std::vector<std::array<u32, 2>> segEnds;
    std::vector<u8>                 segFlags;
    std::vector<u8>                 vertFreeFlags;
    std::vector<u32>                cellEdgeOffsets;
    std::vector<u32>                cellEdges;
    u32                             vertexCount = 0;

    CageTopologyView view() const noexcept {
        return {vertexCount, segEnds, segFlags, vertFreeFlags, cellEdgeOffsets, cellEdges};
    }
};

BuiltCageTopology buildCageTopology(const SplineCageData& cage,
                                    std::span<const SplineCell> resolvedCells = {},
                                    CageDetails details = CageDetails::Connectivity);

} // namespace frame::editor::spline_ops

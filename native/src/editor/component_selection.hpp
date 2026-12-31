#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <bit>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::comp_sel {

// DX12 and WebGPU selection words share least-significant-bit-first ordering.
// A truncated final word may contain padding bits and never contributes extra IDs.
template<bool Invert = false, class Emit>
void visitMaskIndices(std::span<const u32> words, u32 count, Emit emit) {
    for (size_t i = 0; i < words.size() && u64(i) * 32u < count; ++i) {
        u32 bits = Invert ? ~words[i] : words[i];
        const u32 base = static_cast<u32>(i) * 32u;
        if (count - base < 32u) bits &= (1u << (count - base)) - 1u;
        while (bits) {
            emit(base + static_cast<u32>(std::countr_zero(bits)));
            bits &= bits - 1u;
        }
    }
}

enum class Mode : u8 {
    Object  = 0,
    Vertex  = 1,
    Edge    = 2,
    Polygon = 3,
};

enum class Scope : u8 {
    Objects    = 0,
    Components = 1,
};

enum class SetOp : u8 {
    Replace = 0,
    Add     = 1,
    Toggle  = 2,
};

enum class TargetKind : u8 {
    None        = 0,
    Mesh        = 1,
    Spline      = 2,
    SplinePatch = 3,
};

enum class ConnectedPolicy : u8 {
    CursorOnly = 0,
    Fallback   = 1,
    Prefer     = 2,
};

enum class SplineTokenKind : u8 {
    Invalid    = 0,
    Vertex     = 1, // raw vt.id (NOT "v:<id>" — morph-only prefix)
    Segment    = 2, // raw sg.id
    SegHandleA = 3, // "h:<segId>:ha"
    SegHandleB = 4, // "h:<segId>:hb"
    FreeIn     = 5, // "free:<vertId>:in"
    FreeOut    = 6, // "free:<vertId>:out"
    Cell       = 7, // "cell:<u32>"
};

enum class Status : u32 {
    Ok                          = 0,
    InvalidMode                 = 1,
    InvalidOp                   = 2,
    RequiresSingleEditableOwner = 3,
    SplineRequiresComponentMode = 4,
    MeshExplicitModeInvalid     = 5,
    InvalidSplineComponent      = 6,
    InvalidMeshComponent        = 7,
    InvalidEdgeKey              = 8,
    InvalidRadius               = 9,
    InvalidRect                 = 10,
    OutOfViewport               = 11,
};

struct ParsedSplineToken {
    SplineTokenKind  kind    = SplineTokenKind::Invalid;
    std::string_view baseId;
    u32              cellIdx = kInvalidU32;
};

struct ResolvedSplineComp {
    SplineTokenKind kind  = SplineTokenKind::Invalid;
    u32             index = kInvalidU32;
    bool operator==(const ResolvedSplineComp&) const = default;
};

struct EdgePair {
    u32 a = kInvalidU32;
    u32 b = kInvalidU32;
    bool operator==(const EdgePair&) const = default;
};

struct SplineCageTopologyView {
    u32                               vertexCount  = 0; // if 0, inferred from vertexIds.size()
    u32                               segmentCount = 0; // if 0, inferred from segmentIds.size()/segA.size()
    std::span<const std::string_view> vertexIds;
    std::span<const std::string_view> segmentIds;
    std::span<const u32>              segA;
    std::span<const u32>              segB;
    std::span<const u32>              freeHandleVerts;
    u32                               cellCount = 0;
    std::span<const u32>              cellEdgeOffsets; // empty or size == cellCount + 1
    std::span<const u32>              cellEdges;       // segment indices across cell loops
};

struct SoftSelectionConfig {
    bool enabled  = false;
    f64  radiusMm = 100.0;
};

struct ModeSwitchInput {
    Mode       prevMode     = Mode::Object;
    Mode       nextMode     = Mode::Object;
    Scope      prevScope    = Scope::Objects;
    TargetKind targetKind   = TargetKind::None;
    bool       hasOwner     = false;
    bool       hasMeshBits  = false;
    bool       hasSplineSel = false;
};

struct ModeSwitchPlan {
    Mode  nextMode                 = Mode::Object;
    Scope nextScope                = Scope::Objects;
    bool  preserveOwner            = true;
    bool  convertMeshEdgeToVerts   = false;
    bool  convertSplineEdgeToVerts = false;
    bool  clearMeshSelection       = false;
    bool  clearSplineSelection     = false;
    bool  clearTempPivotAndHover   = false;
    bool  cancelPolygonTools       = false;
    bool  flashObjectBounds        = false;
};

struct GizmoEligibilityInput {
    Mode mode                  = Mode::Object;
    Scope scope                = Scope::Objects;
    bool pivotEdit             = false;
    bool polygonToolActive     = false;
    bool viewIsMainPersp       = false;
    bool soleSelectedIsCam     = false;
    bool hasBounds             = false;
    bool boundsDegenerate      = false; // diagonal < 1e-8
    bool isMotionKey           = false;
    bool isSpline              = false;
    u32  selectedControlCount  = 0;
    bool loneSplineHasTangents = false;
    u8   lastGizmoOp           = 0; // 0=Move, 1=Rotate, 2=Scale
};

struct GizmoEligibility {
    bool visible            = false;
    bool singleControl      = false;
    bool allowMove          = false;
    bool allowRotate        = false;
    bool allowScale         = false;
    u8   resolvedViewDragOp = 0; // 0=Move, 1=Rotate, 2=Scale
};

enum class PointerAction : u8 {
    None                           = 0,
    ToolIntercept                  = 1,
    Marquee                        = 2,
    GizmoExplicitScale             = 3,
    SplineControlDrag              = 4,
    PolyVertexSelectedDrag         = 5,
    GizmoCenterOrBody              = 6,
    SceneHelperSelect              = 7,
    ViewportNavigateOrClickOnRelease = 8,
    GizmoSkew                      = 9,
};

struct PointerPriorityInput {
    bool isAltDown             = false;
    bool isCtrlOrMeta          = false;
    bool isShift               = false;
    bool toolActive            = false;
    bool isOrthoView           = false;
    Mode mode                  = Mode::Object;
    bool hitGizmoScaleArm      = false;
    bool hitGizmoOther         = false;
    bool hitSceneHelper        = false;
    bool hitSplineHandle       = false;
    bool hitSplineVertex       = false;
    bool hitSplineSelected     = false;
    bool hitPolyVertexSelected = false;
};

struct ClickStackQuery {
    f64  x               = 0.0;
    f64  y               = 0.0;
    f64  prevX           = 0.0;
    f64  prevY           = 0.0;
    bool hasPrev         = false;
    bool cameraSame      = false;
    bool sceneSame       = false;
    bool selectionSame   = false;
    bool objectMode      = false;
    bool isReplaceOp     = false;
    bool prevTransparent = false;
    bool linesOnly       = false;
};

enum class ComponentMissAction : u8 {
    KeepAll                  = 0,
    ClearComponentsKeepOwner = 1,
    SwitchForeignOwner       = 2,
    ClearAllObjects          = 3,
};

// Parsing & validation
bool             parseMode(std::string_view text, Mode& out) noexcept;
std::string_view modeName(Mode mode) noexcept;
bool             parseSetOp(std::string_view text, SetOp& out) noexcept;
bool             parseStrictU32(std::string_view text, u32& out) noexcept;
std::string_view stripMorphVertexPrefix(std::string_view token) noexcept;
ParsedSplineToken parseSplineToken(std::string_view token, Mode mode) noexcept;
bool             parseMeshEdgeKey(std::string_view token, u32 vertexCount, EdgePair& out) noexcept;
std::string_view statusMessage(Status status) noexcept;

Status validateSelectRequest(Mode mode,
                             u32 ownerCount,
                             TargetKind singleOwnerKind,
                             bool hasComponentsArg,
                             u32 componentCount) noexcept;

Status validateSplineSelectionBatch(Mode mode,
                                    const SplineCageTopologyView& topo,
                                    std::span<const std::string_view> tokens,
                                    std::vector<ResolvedSplineComp>& out,
                                    u32* badIndex = nullptr);

Status validateMeshSelectionBatch(Mode mode,
                                  u32 vertexCount,
                                  u32 triCount,
                                  std::span<const i64> indices,
                                  std::vector<u32>& out,
                                  u32* badIndex = nullptr);

// Order-preserving set merge, invert, connected traversal & spline loop
void mergeOrderedIndices(std::vector<u32>& state, std::span<const u32> hits, SetOp op);
void mergeOrderedStrings(std::vector<std::string>& state, std::span<const std::string_view> hits, SetOp op);

bool invertSplineSelection(Mode mode,
                           const SplineCageTopologyView& topo,
                           std::span<const u32> currentIndices,
                           std::vector<u32>& outInverted);

bool invertMeshSelection(Mode mode,
                         u32 elementCount,
                         std::span<const u32> currentIndices,
                         std::vector<u32>& outInverted);

u32  resolveSplineSeedVertex(const SplineCageTopologyView& topo, const ResolvedSplineComp& comp) noexcept;

bool traverseSplineConnected(Mode mode,
                             const SplineCageTopologyView& topo,
                             std::span<const u32> seedVertices,
                             std::vector<u32>& outItems);

bool traverseMeshConnected(Mode mode,
                           u32 vertexCount,
                           std::span<const u32> logicalTriIndices,
                           std::span<const u32> seedLogicalVerts,
                           std::vector<u32>* outVerts,
                           std::vector<EdgePair>* outEdges,
                           std::vector<u32>* outFaces);

bool walkSplineLoop(u32 vertexCount,
                    std::span<const u32> segA,
                    std::span<const u32> segB,
                    std::span<const Vec3d> vertexPos,
                    std::span<const Vec3d> ha,
                    std::span<const Vec3d> hb,
                    u32 seedSeg,
                    std::vector<u32>& outSegs,
                    std::vector<u32>& outVerts);

Status applySoftSelectionUpdate(SoftSelectionConfig& cfg,
                                bool enabled,
                                std::optional<f64> radiusMm) noexcept;

// Mode switching, Edge->Vertex conversion, viewport/gizmo FSM & marquee helpers
ModeSwitchPlan planModeSwitch(const ModeSwitchInput& in) noexcept;

void convertEdgePairsToVertices(std::span<const EdgePair> edges, std::vector<u32>& outVerts);

void convertSplineSegmentsToVertices(std::span<const u32> selectedSegs,
                                     std::span<const u32> segA,
                                     std::span<const u32> segB,
                                     u32 vertexCount,
                                     std::vector<u32>& outVerts);

GizmoEligibility    evaluateGizmoEligibility(const GizmoEligibilityInput& in) noexcept;
PointerAction       resolvePointerPriority(const PointerPriorityInput& in) noexcept;
bool                shouldAdvanceClickStack(const ClickStackQuery& q) noexcept;
ComponentMissAction resolveComponentMiss(Mode mode,
                                         SetOp op,
                                         bool hasActiveOwner,
                                         bool hitForeignObject,
                                         bool hitActiveSplineBody) noexcept;

Status validateSelectionRect(f64 x0, f64 y0, f64 x1, f64 y1,
                             f64 viewX0, f64 viewY0, f64 viewX1, f64 viewY1) noexcept;

bool rectHitsSegment2D(Vec2f a, Vec2f b, f64 rx0, f64 ry0, f64 rx1, f64 ry1) noexcept;

void filterSplineMarquee(Mode mode,
                         const SplineCageTopologyView& topo,
                         std::span<const Vec2f> projVerts,
                         std::span<const u8> vertVisible,
                         std::span<const u32> segSampleOffsets, // empty or S+1
                         std::span<const Vec2f> segSamples,
                         std::span<const u8> segSampleVis,
                         f64 rx0, f64 ry0, f64 rx1, f64 ry1,
                         std::vector<u32>& outHits);

} // namespace frame::editor::comp_sel

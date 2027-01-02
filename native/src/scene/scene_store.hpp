#pragma once

#include "core/job_system.hpp"
#include "core/units.hpp"
#include "editor/position.hpp"
#include "editor/profile.hpp"
#include "editor/selection.hpp"
#include "editor/history_journal.hpp"
#include "editor/history_edit.hpp"
#include "editor/parent_edit.hpp"
#include "editor/property_edit.hpp"
#include "editor/transform_edit.hpp"
#include "editor/solo_edit.hpp"
#include "editor/view_state.hpp"
#include "editor/render_diagnostics.hpp"
#include "editor/copy_edit.hpp"
#include "editor/convert_edit.hpp"
#include "editor/material_edit.hpp"
#include "editor/animation_edit.hpp"
#include "scene/cloner.hpp"
#include "scene/entity_kind.hpp"
#include "scene/lighting.hpp"
#include "scene/scene_frame.hpp"
#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "core/types.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/spline_patch.hpp"
#include "scene/animation.hpp"
#include "scene/material.hpp"
#include "scene/morph_physics.hpp"
#include "scene/scene_data.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace frame {

struct RmfRibbonWork;

namespace editor { enum class HierarchyOp : uint32_t; struct HierarchyRow; struct HierarchyWrite; struct ReplayOrder; }
namespace hash { struct FrameValue; }

enum EntityFlags : u8 {
    kEntityVisible           = 1u << 0,
    kEntitySelected          = 1u << 1,
    kEntityHovered           = 1u << 2,
    kEntityDynamic           = 1u << 3,
    kEntityUseMaterialId     = 1u << 4, // Bits [8..31] of GpuInstanceData::flagsAndMaterial store 24-bit materialId!
    kEntityEnabled           = 1u << 5, // Generator / light / modifier enable toggle
    kEntityCurvatureBend     = 1u << 6, // Per-entity CurvatureTag GPU shading: Bend (max principal curvature)
    kEntityCurvatureGaussian = 1u << 7, // Per-entity CurvatureTag GPU shading: Gaussian curvature (signed)
};

// GPU-only bit 5 in GpuInstanceData::flagsAndMaterial (CPU flags_[slot] uses bit 5 for kEntityEnabled,
// which packGpuSlot/packOccurrence strip before writing GPU instances).
// When set, the instance's materialId unconditionally overrides per-triangle mesh material masks.
static constexpr u8 kGpuInstanceOverrideMeshMats = 1u << 5;

inline const char* entityKindBadge(EntityKind k) {
    switch (k) {
    case EntityKind::Group:       return "G";
    case EntityKind::Mesh:        return "M";
    case EntityKind::Instance:    return "I";
    case EntityKind::Symmetry:    return "S";
    case EntityKind::Cloner:      return "C";
    case EntityKind::Light:       return "L";
    case EntityKind::Camera:      return "K";
    case EntityKind::Spline:      return "P";
    case EntityKind::Extrude:     return "E";
    case EntityKind::Lathe:       return "R";
    case EntityKind::Sweep:       return "W";
    case EntityKind::Boolean:     return "B";
    case EntityKind::SplinePatch: return "SP";
    case EntityKind::Target:      return "T";
    case EntityKind::Unite:       return "U";
    case EntityKind::ParamSolid:  return "D";
    case EntityKind::ParamSpline: return "Q";
    case EntityKind::Plant:       return "PL";
    case EntityKind::StockAsset:  return "ST";
    case EntityKind::Unknown:     break;
    }
    return "?";
}

struct SplineNodeData {
    SplineCageData  cage{};
    bool            isSurfacePatch  = false; // If true, evaluates live SplinePatch surface mesh!
    SplinePatchMode patchMode       = SplinePatchMode::Cad;
    u32             subdiv          = 6;     // Full Organic resolution
    bool            autoLod         = true;
    f64             approxAngleDeg  = 10.0;  // Authoring approximation angle (degrees)
};

struct SplinePatchParams {
    SplinePatchMode mode                  = SplinePatchMode::Cad;
    u32             subdiv                = 6;     // Full Organic resolution
    bool            autoLod               = true;
    PatchUvTable    patchUV{};
    bool            hasPatchUV            = false;
    bool            hasCustomUvProjection = false;
    Mat4d           uvProjectionMatrix    = Mat4d::identity();
};

struct TargetParams {
    Guid128 targetGuid{}; // Constrained entity GUID aimed toward this Target's world position (matches Web Target.params.object!)
};

struct CameraParams {
    // Fields accept the full unsigned domain. Bound UI, HASH and animation
    // inputs in floating point before rounding or narrowing to a sample count.
    static u32 clampSamples(f64 value) {
        return editor::render_cfg::clampRenderSamples(value, 1u);
    }
    bool operator==(const CameraParams&) const = default;

    u32         resX              = 1920;
    u32         resY              = 1080;
    u32         samples           = 64;
    bool        usePathTracer     = true;
    bool        realtime          = true;
    bool        realtimeDuringNav = true;
    f64         fovDeg            = 45.0;
    f64         nearClip          = 0.05;
    f64         farClip           = 10000.0;
    std::string projection        = "perspective"; // "perspective" | "orthographic"
    std::string environment       = "default";     // "off" | "default" | "image"
    std::string envImagePath;                      // Optional HDR/PNG/JPG equirectangular environment image path
};

struct StockAssetParams {
    std::string kind   = "car";   // "car" | "human"
    std::string preset = "blue";  // car paint preset OR human gender ("man"/"woman")
    std::string pose   = "stand"; // human pose ("stand"/"sit"/"walk")
    f64         creaseAngleDeg = 44.0; // Live Crease Angle preserved across StockAsset reloads
    std::vector<plants::PlantLibrarySlot> librarySlots; // Preserved Web library.slots
    bool               hasAuthoredCarPaint = false;
    std::array<f32, 3> authoredPaintHsl{217.0f, 40.0f, 42.0f};
    bool               hasAuthoredCarSeams = false;
    std::array<f32, 3> authoredSeamsHsl{217.0f, 40.0f, 10.0f};
};

struct NamedSurfaceDef {
    std::string              name;
    std::vector<u32>         cellIndices;
    std::vector<std::string> cellKeys; // Canonical sorted boundary edge-ID signatures (survives tessellation/reopen!)
};

struct MaterialFaceTag {
    Guid128                  tagUid{};
    u32                      materialId = kInvalidU32;
    std::vector<u32>         faceIndices; // Empty = unmasked whole-object material tag (or cellIndices/cellKeys/surface)
    std::vector<u32>         cellIndices; // Optional SplinePatch source cell indices (survives subdivision rebuilds!)
    std::vector<std::string> cellKeys;    // Optional canonical patch cell edge-key signatures (survives rebuilds & reopen!)
    std::string              surfaceName; // Optional single named surface reference
    std::vector<std::string> surfaceNames;// Optional multi-surface references
    u32 authoredFaceMaskBytes = 0; // A serialized all-zero mask is distinct from an unmasked whole-object tag.
    u32 maskTriangleCount = 0; // Partial patch masks are valid for their original tessellation only.
    bool hasCells() const {
        return !cellIndices.empty() || !cellKeys.empty() || !surfaceName.empty() || !surfaceNames.empty();
    }
};

// A key without a source path may identify a single cell only. Two
// instances of the same profile can legitimately have the same edge IDs.
using PatchCellIndex = editor::material::PatchCellIndex;
using MaterialDiagnosticWarning = editor::material::DiagnosticWarning;

struct BooleanParams {
    cad::BooleanOp op = cad::BooleanOp::Subtract;
};

enum HostMeshMetaFlags : u32 {
    kHostMeshValid             = 1u << 0,
    kHostMeshHasUvs            = 1u << 1,  // CanonicalMesh::hasAuthoredUv
    kHostMeshHasColors         = 1u << 2,  // vertex colors / soft weights
    kHostMeshHasEdgeFlags      = 1u << 3,  // triEdgeFlags / vertexEdgeFlags
    kHostMeshHasCustomUvProj   = 1u << 4,  // CanonicalMesh::hasCustomUvProjection
    kHostMeshHasTriCellIds     = 1u << 5,  // SplinePatch triCellIds
    kHostMeshHasDirectTriSlots = 1u << 6,  // GPU mask/slot buffer present
    kHostMeshHasPatchHardEdges = 1u << 7,  // SplinePatch cross-tangent creases
    kHostMeshIsPagedTexture    = 1u << 8,  // WebGPU PagedTexture backend
    kHostMeshHasSourceRows     = 1u << 9,  // Authored polygon logical vertex IDs
    kHostMeshHasLocalOrigin    = 1u << 10, // Sparse entry in hostMeshLocalOrigins_
    kHostMeshHasMorph          = 1u << 11,
    kHostMeshHasMaskedMaterial = 1u << 12,
};

struct alignas(8) HostMeshMeta {
    f64              creaseAngleDeg = kDefaultPolygonCreaseAngle; //  8 B (off  0)
    u64              hostHandle     = 0u;                         //  8 B (off  8)
    u64              provenanceId   = 0u;                         //  8 B (off 16)
    Aabb3f           localBounds{};                               // 24 B (off 24)
    BoundingSphere4f sphere{};                                    // 16 B (off 48)
    u32              vertexCount    = 0u;                         //  4 B (off 64)
    u32              triCount       = 0u;                         //  4 B (off 68)
    u32              cellCount      = 0u;                         //  4 B (off 72)
    u32              flags          = 0u;                         //  4 B (off 76)
    u32              revision       = 0u;                         //  4 B (off 80)
    u32              directTriBytes = 0u;                         //  4 B (off 84)

    bool valid() const noexcept { return (flags & kHostMeshValid) != 0u; }
    bool hasUvs() const noexcept { return (flags & kHostMeshHasUvs) != 0u; }
    bool hasEdgeFlags() const noexcept { return (flags & kHostMeshHasEdgeFlags) != 0u; }
    bool hasLocalOrigin() const noexcept { return (flags & kHostMeshHasLocalOrigin) != 0u; }
};
static_assert(sizeof(HostMeshMeta) == 88);
static_assert(std::is_trivially_copyable_v<HostMeshMeta>);

struct ResolvedSplineSummary {
    u32 vertices = 0;
    u32 segments = 0;
    u32 cells    = 0;
    u32 activeLod = 0; // Zero means full detail.
    patch_lod::Profile lod{};
    std::weak_ptr<const RmfRibbonLayout> layout{};
    SplineCageData::Bounds controls{}; // Display handles in the authored local frame.
    u32 requestedLod = activeLod; // The displayed tier changes only after successful evaluation.
    std::vector<u32> refinedEdges{};
    f32 lodScale() const { return requestedLod ? static_cast<f32>(requestedLod) / static_cast<f32>(lod.full) : 1.0f; }
};

struct BooleanEvalReport {
    bool                             evaluated      = false;
    bool                             trusted        = false;
    bool                             empty          = false;
    bool                             planar         = false;
    bool                             disjoint       = false;
    std::string                      backend;
    u32                              readbackBytes  = 0;
    std::vector<std::pair<u32, u32>> materialCounts; // (globalMatId, triangleCount)
};

struct InstanceParams {
    Guid128     sourceGuid{};
    std::string externalFile; // Mutually exclusive with sourceGuid when external file link

    // Source fields are independently optional. A nonempty assignment writes both.
    enum Write : u32 { Object = 1, File = 2, Conflict = 4 };
    static u32 sourceWrites(i32 object, i32 file);
    static bool localizeFrame(const Mat4d& sourcePivotMm, Mat4d& localMm);
    bool applySource(const Guid128* object, const std::string* file);
};

struct SymmetryParams {
    u8   axis          = 0;     // Legacy single-axis index (0=X,1=Y,2=Z)
    bool axisX         = true;  // Simultaneous multi-axis mirror flags (matches web Frame Symmetry!)
    bool axisY         = false;
    bool axisZ         = false;
    bool keepOriginal  = true;
    f64  offset        = 0.0;   // Plane offset along primary axis in local space
    bool weld          = false; // Snap/weld centerline seam vertices on symmetry plane
    f64  weldTolerance = 1e-3;
    bool morphSymmetry = true;
};

enum class LightKind : u8 {
    Directional = 0,
    Point       = 1,
};

struct LightParams {
    LightKind kind         = LightKind::Directional;
    Vec3f     color{1.0f, 1.0f, 1.0f};
    f64       intensity    = 1.0;   // Normalized, 1 = 100%
    f64       radius       = 30.0;  // Directional angular size in degrees or point radius
    bool      showHelper   = true;  // Dual Light visibility: independent 3D helper vs kEntityEnabled illumination
    f32       temperatureK = 6500.0f;
    // Preserve the exact HASH and UI value across percent -> ratio -> percent.
    f64 authoredPercent = 100.0;
    static constexpr f64 maxRadius(LightKind type) {
        return type == LightKind::Point ? static_cast<f64>(std::numeric_limits<f32>::max()) : 180.0;
    }
    bool setPercent(f64 value) {
        if (!(value >= 0 && value <= maxLightPercent)) return false;
        authoredPercent = value;
        intensity = value / 100.0;
        return true;
    }
    f64 percent() const { return intensity == authoredPercent / 100.0 ? authoredPercent : intensity * 100.0; }
};

inline f64 linearRgbToKelvin(Vec3f rgb) {
    const f32 mx = std::max({rgb.x, rgb.y, rgb.z, 1e-5f});
    const Vec3f norm{rgb.x / mx, rgb.y / mx, rgb.z / mx};
    f64 bestK = 6500.0;
    f64 bestErr = 1e30;
    for (f64 k = 1800.0; k <= 15000.0; k += 100.0) {
        const Vec3f c = kelvinToLinearRgb(k);
        const f64 dr = c.x - norm.x, dg = c.y - norm.y, db = c.z - norm.z;
        const f64 err = dr * dr + dg * dg + db * db;
        if (err < bestErr) { bestErr = err; bestK = k; }
    }
    return bestK;
}

// 48-byte GPU Scene Light record matching shaders/common.slang GpuSceneLight
struct alignas(16) GpuSceneLight {
    Vec4f posOrDirGpuOrigin{0.55f, 0.78f, 0.42f, 0.0f}; // xyz = dir (w=0) or posGpuOrigin (w=1)
    Vec4f colorAndIntensity{1.0f, 0.97f, 0.93f, 2.5f};  // rgb = linear color, w = intensity
    Vec4f params{0.45f, 1.0f, 0.0f, 0.0f};              // radius, positive sharpness if enabled, raster energy, PT flux
};
static_assert(sizeof(GpuSceneLight) == 48);

// 80-byte GPU instance record (500,000 instances = 40 MB VRAM).
// Transform is Float32 relative to SceneStore::gpuOrigin() (Floating Origin sector).
struct GpuInstanceData {
    Float3x4         localToGpuOrigin;      // 48 bytes
    BoundingSphere4f sphereGpuOrigin;       // 16 bytes (xyz relative to gpuOrigin, w = world radius)
    u32              meshIndex;             //  4 bytes
    u32              colorRgba8;            //  4 bytes
    u32              flagsAndMaterial;      //  4 bytes: bits [0..7]=EntityFlags; if kEntityUseMaterialId: [8..31]=matId; else [8..15]=rough8,[16..23]=metal8,[24..31]=matType
    u32              entityRaw;             //  4 bytes: EntityId::raw for zero-cost GPU picking
};
static_assert(sizeof(GpuInstanceData) == 80);

// Evaluated renderable/exportable mesh occurrence (primary mesh or generator-expanded copy)
struct EvaluatedOccurrence {
    EntityId         ownerId              = EntityId::invalid();
    EntityId         sourceId             = EntityId::invalid();
    EntityId         symmetrySourceId     = EntityId::invalid(); // Authored source leaf through nested Symmetry (stops at Instance/Cloner)
    Mat4d            world                = Mat4d::identity();
    Mat4d            sourceToOccurrence   = Mat4d::identity();   // Exact occ.world * inv(sourceWorld) for Symmetry delta conjugation
    u32              meshIndex            = kInvalidU32;
    u32              materialId           = kInvalidU32;
    BoundingSphere4f localSphere{};
    u32              colorRgba8           = kUnboundColor;
    u8               roughness8           = kUnboundRoughness;
    u8               metallic8            = kUnboundMetallic;
    u8               matType              = 0;
    u8               flags                     = kEntityVisible | kEntityEnabled;
    bool             isSymmetryOccurrence      = false;
    bool             overrideMeshMaterialMasks = false;
};

// Transient clicked Symmetry occurrence (selects authored source, draws gizmo at clicked reflection, conjugates delta back!)
struct ActiveSymmetryOccurrence {
    EntityId sourceId    = EntityId::invalid();
    EntityId ownerId     = EntityId::invalid();
    Mat4d    sourceToOcc = Mat4d::identity();
    bool     active      = false;
};

static constexpr i32 kInvalidSiblingOrder = (-2147483647 - 1);

struct EntityCreateDesc {
    std::string name;
    Guid128     guid{}; // Optional explicit 128-bit HASH GUID (auto-generated if invalid/zero)
    EntityKind  kind        = EntityKind::Mesh;
    EntityId    parent      = EntityId::invalid();
    SceneFrame local{};
    SceneFrame pivot{};
    bool        hasExplicitPivot = false; // Authored K::pivot present (e.g. identity pivot on Extrude must not be auto-overwritten)
    u32         meshIndex   = kInvalidU32;
    u32         materialId  = kInvalidU32; // Optional index into SceneStore::materials()
    BoundingSphere4f localSphere{0.0f, 0.0f, 0.0f, 1.0f};
    u32         colorRgba8  = kUnboundColor;
    u8          roughness8  = kUnboundRoughness;
    u8          metallic8   = kUnboundMetallic;
    u8          matType     = 0; // 0=PBR, 1=SmartGlass, 2=SmartSSS
    u8          flags       = kEntityVisible | kEntityEnabled;
    bool        folded      = false;
    i32         siblingOrder = kInvalidSiblingOrder;

    InstanceParams             instanceParams{};
    SymmetryParams             symmetryParams{};
    ClonerParams               clonerParams{};
    LightParams                lightParams{};
    CameraParams               cameraParams{};
    SplineNodeData             splineData{};
    SplinePatchParams          splinePatchParams{};
    TargetParams               targetParams{};
    cad::ExtrudeParams         extrudeParams{};
    cad::LatheParams           latheParams{};
    cad::SweepParams           sweepParams{};
    BooleanParams              booleanParams{};
    cad::UniteParams           uniteParams{};
    parametric::ParamSolidDesc paramSolidDesc{};
    parametric::ParamSplineDesc paramSplineDesc{};
    plants::PlantParams        plantParams{};
    StockAssetParams           stockAssetParams{};
};

struct PlantMaterialBinding {
    u32                 barkMatId        = kInvalidU32;
    u32                 foliageMatId     = kInvalidU32;
    plants::PlantPreset lastPreset       = plants::PlantPreset::Oak;
    i32                 lastSeasonBucket = -999;
    std::string         lastFoliageKey;
};

// Complete serializable snapshot of one entity (for Undo/Redo create/delete & Clipboard!)
struct EntitySnapshot {
    Guid128          guid{};
    Guid128          parentGuid{};
    std::string      name;
    EntityKind       kind        = EntityKind::Mesh;
    SceneFrame local{};
    SceneFrame pivot{};
    u32              meshIndex   = kInvalidU32;
    u32              materialId  = kInvalidU32;
    BoundingSphere4f localSphere{};
    u32              colorRgba8  = kUnboundColor;
    u8               roughness8  = kUnboundRoughness;
    u8               metallic8   = kUnboundMetallic;
    u8               matType     = 0;
    u8               flags       = kEntityVisible | kEntityEnabled;
    // Only group authoring entries exchange mutable properties on removal.
    bool             groupPayload = false;
    bool             folded = false;
    bool             hasExplicitPivot = false;
    i32              siblingOrder = kInvalidSiblingOrder;

    bool               hasInstance    = false;
    bool               hasSymmetry    = false;
    bool               hasCloner      = false;
    bool               hasLight       = false;
    bool               hasCamera      = false;
    bool               hasSpline      = false;
    bool               hasSplinePatch = false;
    bool               hasTarget      = false;
    bool               hasExtrude     = false;
    bool               hasLathe       = false;
    bool               hasSweep       = false;
    bool               hasBoolean     = false;
    bool               hasUnite       = false;
    bool               hasParamSolid  = false;
    bool               hasParamSpline = false;
    bool               hasPlant       = false;
    bool               hasPlantMatBinding = false;
    bool               hasStockAsset  = false;
    bool               hasMorphTag    = false;
    bool               hasPhysicsTag  = false;
    bool               hasQuadPatchTag = false;
    bool               hasAuthorData  = false;
    InstanceParams             instanceParams{};
    SymmetryParams             symmetryParams{};
    ClonerParams               clonerParams{};
    LightParams                lightParams{};
    CameraParams               cameraParams{};
    SplineNodeData             splineData{};
    SplinePatchParams          splinePatchParams{};
    TargetParams               targetParams{};
    cad::ExtrudeParams         extrudeParams{};
    cad::LatheParams           latheParams{};
    cad::SweepParams           sweepParams{};
    BooleanParams              booleanParams{};
    cad::UniteParams           uniteParams{};
    parametric::ParamSolidDesc paramSolidDesc{};
    parametric::ParamSplineDesc paramSplineDesc{};
    plants::PlantParams        plantParams{};
    PlantMaterialBinding       plantMatBinding{};
    StockAssetParams           stockAssetParams{};
    std::vector<MaterialFaceTag> materialTags;
    std::vector<NamedSurfaceDef> namedSurfaces;
    MorphTag                     morphTag{};
    SplinePhysicsTag             physicsTag{};
    std::vector<CurvatureTag>    curvatureTags;
    QuadPatchTag                 quadPatchTag{};
    AuthorEnvelope               authorEnvelope{};
    std::vector<FrameFieldEntry> fields;
    std::vector<u8>            opaqueObjectParams;
};

// Compact column-delta Undo/Redo record (stores only mutated transforms/pivots).
struct TransformDeltaEntry {
    struct Item {
        EntityId id;
        SceneFrame beforeLocal{};
        SceneFrame afterLocal{};
        SceneFrame beforePivot{};
        SceneFrame afterPivot{};
        bool     affectsPivot = false;
        Guid128  guid{}; // Optional stable GUID fallback if entity was recreated via Undo
        bool finite() const {
            return beforeLocal.finite() && afterLocal.finite() && beforePivot.finite() && afterPivot.finite();
        }
    };
    std::vector<Item> items;
    std::vector<Guid128> frozenGroupPivots{};
    u64 approxBytes() const {
        return sizeof(TransformDeltaEntry) + items.capacity() * sizeof(Item) + frozenGroupPivots.capacity() * sizeof(Guid128);
    }
};

// =============================================================================
// Unified Chronological History Operations (Single Undo/Redo stack, 256 MiB cap)
// =============================================================================

struct StashedPlantMaterial {
    u32            originalIndex = kInvalidU32;
    MaterialRecord record{};
};

struct HistoryEntityCreateOp {
    EntitySnapshot                    snap;
    std::vector<StashedPlantMaterial> prunedPlantMaterials{};
    bool                              hasStashedPlantBinding = false;
    PlantMaterialBinding              stashedPlantBinding{};
    Guid128                           stashedBarkMatGuid{};
    Guid128                           stashedFoliageMatGuid{};
    std::vector<Guid128>              stashedMeshPaletteGuids{};
    FaceMaterialSlots                 stashedMeshTriMats{};
};

struct HistoryEntityDeleteOp {
    EntitySnapshot       snap;
    std::vector<Guid128> detachedChildren{};
    // Saving only child GUIDs requires inverse(parentWorld)*world on Undo, which
    // loses authored Float64 bits (and shear fidelity after repeated replay).
    std::vector<SceneFrame> detachedChildLocals{};
};

struct HistoryPositionOp {
    Guid128 owner;
    editor::PositionChange change;
    u64 beforeMetres = 0, afterMetres = 0;
    std::vector<Guid128> frozenGroupPivots{};

    static HistoryPositionOp capture(Guid128 owner, const SceneFrame& before, const SceneFrame& after);
    bool apply(SceneFrame& frame, bool inverse) const;
};

// Ordered membership and primary focus are independent.
struct HistorySelection {
    std::vector<Guid128> ordered;
    Guid128 primary{};
};

struct HistoryRowsOp {
    struct Key { Guid128 guid; i32 before, after; };
    struct Placement { Guid128 owner, neighbor, opposite; };
    std::vector<Key> keys;
    std::vector<Placement> placements;
    // Inverse placement includes the groups to restore. Their forward
    // positions are omitted from the final row projection on promotion.
    std::vector<Guid128> retired;
    u64 placementRevision = 0;
    size_t stepCount = 0;
    bool insert = false;
    bool wasCustom = false;
    Guid128 expandedOwner{};
    bool folded = false;
    HistorySelection selection;
};

// A copy selects new roots. Later selection changes must not replace either
// endpoint. Paste and Merge can also displace existing Browser row keys.
struct HistorySelectionOp {
    HistorySelection before, after;
    std::vector<HistoryRowsOp::Key> keys{};
    std::optional<bool> wasCustom{}; // Absent when the operation leaves row order alone.
};

// Unpacking changes the existing placement to a Group. Its GUID, children,
// local frame, material, incoming links and metadata never leave the scene.
struct HistoryLocalizeOp {
    Guid128 owner;
    InstanceParams source;
    u32 displayMesh;
    BoundingSphere4f sphere;
    bool explicitPivot;
    HistorySelection before;
};

struct HistoryReparentOp {
    editor::ParentEdit edit;
    // One exchange for an entire drop or group edit lives in HistoryRowsOp.
    // A standalone parent assignment owns its own exchange.
    std::optional<HistorySelection> selection{};
    HistoryReparentOp(Guid128 owner, Guid128 before, Guid128 after, const SceneFrame& oldLocal,
                      const SceneFrame& newLocal, std::optional<HistorySelection> saved = {})
        : edit{owner, {before, oldLocal}, {after, newLocal}}, selection(std::move(saved)) {}
};

enum class EntityMetaField : u8 {
    MaterialId = 0,
    Color,
    MeshIndex,
    InstanceParams,
    SymmetryParams,
    ClonerParams,
    LightParams,
    SplineData,
    ExtrudeParams,
    LatheParams,
    SweepParams,
    BooleanParams,
    SplinePatchParams,
    TargetParams,
    CameraParams,
    UniteParams,
    ParamSolidDesc,
    ParamSplineDesc,
    PlantParams,
    StockAssetParams,
};

template <typename T>
struct MetaBeforeAfter {
    T before{};
    T after{};
};

struct MetaMeshBinding {
    u32              meshIndex = kInvalidU32;
    BoundingSphere4f sphere{};
};

using HistoryMetaPayload = std::variant<
    std::monostate,
    MetaBeforeAfter<u32>,
    MetaBeforeAfter<MetaMeshBinding>,
    MetaBeforeAfter<InstanceParams>,
    MetaBeforeAfter<SymmetryParams>,
    MetaBeforeAfter<ClonerParams>,
    MetaBeforeAfter<LightParams>,
    MetaBeforeAfter<CameraParams>,
    MetaBeforeAfter<SplineNodeData>,
    MetaBeforeAfter<SplinePatchParams>,
    MetaBeforeAfter<TargetParams>,
    MetaBeforeAfter<cad::ExtrudeParams>,
    MetaBeforeAfter<cad::LatheParams>,
    MetaBeforeAfter<cad::SweepParams>,
    MetaBeforeAfter<BooleanParams>,
    MetaBeforeAfter<cad::UniteParams>,
    MetaBeforeAfter<parametric::ParamSolidDesc>,
    MetaBeforeAfter<parametric::ParamSplineDesc>,
    MetaBeforeAfter<plants::PlantParams>,
    MetaBeforeAfter<StockAssetParams>>;

struct HistoryEntityMetaOp {
    Guid128            entityGuid{};
    EntityMetaField    field = EntityMetaField::MaterialId;
    HistoryMetaPayload payload{};

    template <typename T>
    static HistoryEntityMetaOp make(Guid128 guid, EntityMetaField f, T beforeVal, T afterVal) {
        HistoryEntityMetaOp op{};
        op.entityGuid = guid;
        op.field      = f;
        op.payload    = MetaBeforeAfter<T>{std::move(beforeVal), std::move(afterVal)};
        return op;
    }
};

struct HistoryMaterialOp {
    u32            materialIndex = 0;
    bool           isAdd         = false;
    MaterialRecord beforeMat{};
    MaterialRecord afterMat{};
};

class SceneStore;

struct HistoryAuthorOp {
    Guid128 owner{};
    AuthorEnvelope alternate;
    bool hadEnvelope = false; // Atomic rollback distinguishes absence from an empty owner.
};

struct HistoryCustomOp {
    // Heap payload owned by the callbacks. The producer must include ALL nested
    // buffers: std::function does not expose the memory owned by its captures.
    u64                              approxBytes = 256;
    std::function<void()>            undoFn;
    std::function<void()>            redoFn;
    // SceneStore-bound callbacks receive the replaying SceneStore by reference
    // so HistoryEntry survives SceneStore copy/move staging transactions safely.
    std::function<void(SceneStore&)> sceneUndoFn;
    std::function<void(SceneStore&)> sceneRedoFn;
    // Stable leases for material snapshots hidden inside callbacks. Their map
    // GUIDs are resolved after replay, so asset compaction cannot stale indices.
    std::vector<Guid128>             textureLeases;
    // Mesh slot indices retained inside undoFn/redoFn closures while entities are destroyed or converted.
    std::vector<u32>                 meshLeases;
};

struct CompactMeshDeleteRecord {
    Guid128          guid{};
    SceneFrame       local{};
    BoundingSphere4f localSphere{};
    u32              meshIndex    = kInvalidU32;
    u32              materialId   = kInvalidU32;
    u32              colorRgba8   = 0xFFD0D4DCu;
    i32              siblingOrder = kInvalidSiblingOrder;
    u8               roughness8   = 115;
    u8               metallic8    = 13;
    u8               matType      = 0;
    u8               flags        = kEntityVisible | kEntityEnabled;
    bool             folded       = false;
};

// An owner transfer stores keys on the inactive side only. Record original
// channel slots so deleting interleaved owners does not reorder the timeline.
struct HistoryMotionOp {
    using Remap = std::unordered_map<Guid128, Guid128, Guid128Hash>;
    using MorphNames = std::unordered_map<Guid128, std::pair<std::string, std::string>, Guid128Hash>;
    bool create = true;
    std::unordered_set<Guid128, Guid128Hash> owners;
    std::vector<AnimationTrack> tracks;
    std::vector<PointDeformTrack> points;
    AnimationSystem::PointBindingMap bindings;
    std::vector<size_t> trackSlots, pointSlots;

    void copyFrom(const AnimationSystem& source, const std::function<bool(Guid128)>& included);
    void publish(SceneStore& scene, const Remap& copied, const MorphNames& morphs);
    void withdraw(SceneStore& scene, const std::function<bool(Guid128)>& included);
    void exchange(AnimationSystem& live, bool install);
    u64 heapBytes() const;
};

struct HistoryBatchDeleteOp {
    std::vector<CompactMeshDeleteRecord> records;
};

struct HistoryMaterialPruneOp {
    std::vector<MaterialRecord>                                   beforeMats;
    std::vector<MaterialRecord>                                   afterMats;
    std::vector<std::pair<Guid128, u32>>                          beforeEntMats;
    std::vector<std::pair<Guid128, u32>>                          afterEntMats;
    std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> beforeTags;
    std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> afterTags;
    std::vector<std::pair<Guid128, PlantMaterialBinding>>         beforePlantBinds;
    std::vector<std::pair<Guid128, PlantMaterialBinding>>         afterPlantBinds;
    std::vector<std::pair<u32, std::vector<u32>>>                 beforePals;
    std::vector<std::pair<u32, std::vector<u32>>>                 afterPals;
    std::vector<Guid128>                                          newlyHiddenTex;
};

enum class HostLeaseKind : u32 {
    None          = 0u,
    UiSnapshot    = 1u,
    TransformMeta = 2u,
    PositionMeta  = 3u,
    ObjectCopy    = 4u,
    GeometryGpu   = 5u,
};

enum HostLeaseFlags : u32 {
    kLeasePinnedGpu          = 1u << 0, // Oversized GPU-only (approxBytes == 0 in RAM)
    kLeaseHasAsyncApply      = 1u << 1, // Transfer/rollback yields NeedHostLease to async host
    kLeaseStagedRollbackOnly = 1u << 2,
};

struct HistoryHostLeaseOp {
    u64           leaseId      = 0u;
    u64           approxBytes  = 0u;
    u64           uiBytes      = 0u;
    HostLeaseKind kind         = HostLeaseKind::None;
    u32           flags        = 0u;
    Guid128       primaryOwner{};
};

struct HistoryBudgetConfig {
    u64  totalLimitBytes     = 256ull * 1024ull * 1024ull;
    u64  uiLimitBytes        = UINT64_MAX;
    u64  uiSlotOverhead      = 192u;
    u64  hysteresisDenom     = 128u;
    bool exactHostLeaseBytes = false;
};

struct HostLeaseCallbacks {
    std::function<bool(HistoryHostLeaseOp& op, bool isUndo, bool isRollback)> applyLease;
    std::function<void(u64 leaseId, HostLeaseKind kind)>                      evictLease;
    std::function<bool(const HistoryHostLeaseOp& op, bool isUndo)>            preflightLease;
};

struct TransferStepResult {
    enum class Kind : u8 { Empty = 0, Done = 1, NeedHostLease = 2, Conflict = 3, BudgetExceeded = 4 };
    Kind                            kind       = Kind::Empty;
    HistoryHostLeaseOp              lease{};
    std::vector<HistoryHostLeaseOp> groupLeases{};
    bool                            isUndo     = true;
    bool                            isRollback = false;
    bool                            isRecovery = false;
    bool                            isGroup    = false;
    u64                             serial     = 0u;
    u32                             stepIndex  = 0u;
    u32                             totalSteps = 0u;
    std::string                     error{};
};

using HistoryOp = std::variant<
    editor::transform::TransformBatch,
    HistoryEntityCreateOp,
    HistoryEntityDeleteOp,
    HistoryBatchDeleteOp,
    HistoryMotionOp,
    HistoryReparentOp,
    HistoryRowsOp,
    HistoryPositionOp,
    HistoryEntityMetaOp,
    HistoryMaterialOp,
    HistoryMaterialPruneOp,
    HistoryCustomOp,
    HistoryAuthorOp,
    HistoryLocalizeOp,
    HistorySelectionOp,
    editor::InstanceBinding,
    editor::property::PropertyBatch,
    editor::history::SelectionEdit,
    editor::history::RowOrderEdit,
    editor::history::ParamDeltaEdit,
    editor::history::MaterialDeltaEdit,
    HistoryHostLeaseOp>;

struct HistoryEntry {
    std::string            label;
    std::vector<HistoryOp> ops;
    std::vector<Guid128>   textureLeases{}; // One reference per distinct image per contributing command.
    u64                    seq = 0u;      // Monotonic publish sequence for eviction-proof coalescing.
    bool                   hasAuthor = false;
    u64 storageBytes() const;
    u64 approxBytes() const;
    u64 uiBytes() const noexcept;
    u64 hostLeaseBytes() const noexcept;
    bool hasHostLease() const noexcept;
};

u64 canonicalMeshHeapBytes(const CanonicalMesh& mesh);
u64 morphTagHeapBytes(const MorphTag& morph);
u64 snapshotHeapBytes(const EntitySnapshot& snap);

class SceneStore;

struct AuthorTransferError {
    const char* code = nullptr;
    std::string message;
};

// Local copies, Paste and HASH Merge stage native envelopes before publishing
// resources, entities, the root or a history entry. Only object GUIDs belong
// in owners. Material, asset and tag identities use separate namespaces.
struct AuthorTransfer {
    std::unordered_map<Guid128, Guid128, Guid128Hash> owners;
    std::unordered_map<Guid128, AuthorEnvelope, Guid128Hash> objects;
    enum class Scope { Transfer, Duplicate };
    static AuthorEnvelope reachable(const SceneStore& scene, std::span<const EntitySnapshot> objects);
    AuthorTransferError prepare(SceneStore& scene, hash::FrameValue incoming,
                                std::span<EntitySnapshot> copies = {}, Scope scope = Scope::Transfer);
    void publishRoot(SceneStore& scene, HistoryEntry* history);

private:
    std::optional<AuthorEnvelope> root_;
};

struct MaterialShelfSelection {
    Guid128 active{}, anchor{};
    std::vector<Guid128> members;
};

struct MaterialClipboard {
    std::vector<MaterialRecord> rows;
    std::vector<TextureAssetRecord> textures;
    // Duplicate uses live image slots synchronously. Copy owns each image once across New/Open.
    bool capture(const SceneStore& scene, std::span<const u32> slots, bool freezeImages);
};

// Independent scene clipboard (freezes source-time subtree snapshots so later edits never affect Paste)
class SceneClipboard {
public:
    struct FrozenHostMesh {
        HostMeshMeta     meta{};
        std::vector<u32> palette;
        bool             hasLocalOrigin = false;
        Vec3d            localOrigin{0.0, 0.0, 0.0};
    };
    bool copySelected(const SceneStore& scene);
    std::vector<EntityId> paste(SceneStore& scene, bool recordUndo = true,
                                AuthorTransferError* error = nullptr) const;
    void clear() {
        entries_.clear();
        rootCount_ = 0u;
        frozenMeshes_.clear();
        frozenHostMeshes_.clear();
        frozenMaterials_.clear();
        frozenTextures_.clear();
        frozenRoot_ = {};
        frozenMotion_ = {};
    }
    bool empty() const { return entries_.empty(); }
    u32  count() const { return static_cast<u32>(entries_.size()); }
    u32  rootCount() const { return rootCount_; }

private:
    std::vector<EntitySnapshot>                     entries_;
    u32                                             rootCount_ = 0u;
    std::unordered_map<u32, CanonicalMesh>          frozenMeshes_;
    std::unordered_map<u32, FrozenHostMesh>         frozenHostMeshes_;
    std::unordered_map<u32, MaterialRecord>         frozenMaterials_;
    std::vector<TextureAssetRecord>                 frozenTextures_;
    AuthorEnvelope                                  frozenRoot_;
    HistoryMotionOp                                 frozenMotion_;
};

class SceneStore {
public:
    SceneStore();
    ~SceneStore();
    SceneStore(const SceneStore&) = default;
    SceneStore& operator=(const SceneStore&) = default;
    SceneStore(SceneStore&&) noexcept = default;
    SceneStore& operator=(SceneStore&&) noexcept = default;

    void reserve(u32 capacity);
    void clear();

    enum class Insert { Append, Front };
    // A transfer creates parents first but inserts the original flat authoring
    // order above the resident rows. A zero count preserves silent import.
    class TransferRows {
    public:
        TransferRows(const SceneStore& scene, size_t count);
        i32 key(size_t ordinal) const {
            return first_ == kInvalidSiblingOrder ? first_ : first_ + step_ * static_cast<i32>(ordinal);
        }
        HistorySelectionOp takeSelection() && {
            return {std::move(before_), {}, std::move(displaced_), wasCustom_};
        }
        void publish(SceneStore& scene, std::span<EntityId> roots, HistoryEntry& history);
    private:
        i32 first_ = kInvalidSiblingOrder, step_ = 16;
        bool wasCustom_ = false;
        HistorySelection before_;
        std::vector<HistoryRowsOp::Key> displaced_;
    };
    EntityId createEntity(const EntityCreateDesc& desc, Insert insert = Insert::Append);
    EntityId createEntityWithUndo(const EntityCreateDesc& desc, const std::string& label = "Create");
    void     refreshLastCreateUndoSnapshot(EntityId id, std::span<const EntityId> inputs = {});
    void     destroyEntity(EntityId id, bool freezeTargetOwner = true);
    void     destroyEntitiesBatch(std::span<const EntityId> ids, bool freezeTargetOwners = true);
    bool     isAlive(EntityId id) const { return handles_.isAlive(id); }

    u32 count() const { return static_cast<u32>(entityIds_.size()); }
    u32 toDense(EntityId id) const { return handles_.toDense(id); }

    // Mutators (mark dirty bitsets & bump revisions)
    void setLocalTransform(EntityId id, const SceneFrame& local);
    void setLocalPivot(EntityId id, const SceneFrame& pivot);
    void setName(EntityId id, std::string name);
    void setColor(EntityId id, u32 rgba8);
    void setEntityMaterial(EntityId id, u32 materialId);
    void setMeshIndex(EntityId id, u32 meshIndex, BoundingSphere4f localSphere);
    void updateLocalSphere(EntityId id, BoundingSphere4f localSphere);
    void setVisible(EntityId id, bool visible);
    void setEnabled(EntityId id, bool enabled);
    std::vector<u32> enabledCameraSlots() const;
    using FlagChanges = std::vector<std::pair<EntityId, bool>>;
    void setPropertyFlag(EntityId id, bool enable, bool value, FlagChanges* previous = nullptr);
    void finishPropertyPaint(bool enable, FlagChanges& previous, bool commit);
    bool isFolded(EntityId id) const;
    bool setFolded(EntityId id, bool folded);
    bool hasExplicitPivot(u32 slot) const { return explicitPivots_[slot]; }
    void setSelected(EntityId id, bool selected);
    void toggleSelected(EntityId id);
    void setSelection(std::span<const EntityId> ids);
    bool selectObjectRows(std::span<const EntityId> requested, bool toggle = false);
    void setSelectionWithPrimary(std::span<const EntityId> ids, EntityId primary);
    HistorySelection captureSelection() const;
    bool restoreSelection(const HistorySelection& saved);
    bool saveGroupPayload(EntitySnapshot& snap, u32 slot, bool transfer);
    void setHovered(EntityId id);
    void clearSelection();
    void selectSingle(EntityId id);

    // Undo-aware property mutators
    struct PropertyUpdate {
        EntityId id;
        std::optional<std::string_view> name;
        std::optional<bool> visible, enabled;
    };
    editor::property::PlanStatus propertyPlan(std::span<const PropertyUpdate> changes,
                                              editor::property::PropertyBatch& out) const;
    bool applyProperties(std::span<const PropertyUpdate> changes, HistoryEntry& history);
    bool setNameWithUndo(EntityId id, std::string name);
    bool setVisibleWithUndo(EntityId id, bool visible);
    bool setEnabledWithUndo(EntityId id, bool enabled);
    bool setVisibleBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes);
    bool setEnabledBatchWithUndo(std::span<const std::pair<EntityId, bool>> changes);
    // Rejoining an identical appearance can remove the incoming slot.
    bool setEntityMaterialWithUndo(std::span<const EntityId> ids, u32 materialId, u32* boundId = nullptr);
    bool replaceEntityMaterialTagWithUndo(EntityId id, u32 chipIndex, u32 newMaterialId, u32* boundId = nullptr);
    u32 assignColorTextureWithUndo(EntityId id, u32 asset, bool alpha);
    bool assignMaskedMaterialWithUndo(EntityId id,
                                      u32 materialId,
                                      std::span<const u32> faceIndices,
                                      std::span<const u32> cellIndices);
    bool assignMaskedMaterialWithUndo(EntityId id, MaterialFaceTag tag,
                                      std::vector<CanonicalMesh>* meshes);
    void appendMaterialTagEdit(HistoryEntry& history, EntityId id, u32 nextBase,
                               std::vector<MaterialFaceTag> tags, std::vector<CanonicalMesh>* meshes = nullptr);
    bool removeEntityMaterialTagWithUndo(EntityId id, u32 chipIndex);
    bool transferMaterialTagWithUndo(EntityId srcId, u32 srcChipIndex, EntityId dstId, bool copyMode);
    bool setPlantParamsAndNameWithUndo(EntityId id, const plants::PlantParams& p, std::string newName);

    // Generator, Spline, CAD, Hardware, Plant, Camera, Target & Tag accessors/mutators
    const InstanceParams*              instanceParams(EntityId id) const;
    const SymmetryParams*              symmetryParams(EntityId id) const;
    const ClonerParams*                clonerParams(EntityId id) const;
    const LightParams*                 lightParams(EntityId id) const;
    const CameraParams*                cameraParams(EntityId id) const;
    const SplineNodeData*              splineData(EntityId id) const;
    SplineNodeData*                    splineDataMut(EntityId id);
    const SplinePatchParams*           splinePatchParams(EntityId id) const;
    const TargetParams*                targetParams(EntityId id) const;
    const cad::ExtrudeParams*          extrudeParams(EntityId id) const;
    const cad::LatheParams*            latheParams(EntityId id) const;
    const cad::SweepParams*            sweepParams(EntityId id) const;
    const BooleanParams*               booleanParams(EntityId id) const;
    const cad::UniteParams*            uniteParams(EntityId id) const;
    const parametric::ParamSolidDesc*  paramSolidDesc(EntityId id) const;
    const parametric::ParamSplineDesc* paramSplineDesc(EntityId id) const;
    const plants::PlantParams*         plantParams(EntityId id) const;
    const StockAssetParams*            stockAssetParams(EntityId id) const;

    void setInstanceParams(EntityId id, const InstanceParams& p, bool recordUndo = false);
    void setSymmetryParams(EntityId id, const SymmetryParams& p, bool recordUndo = false);
    void setClonerParams(EntityId id, const ClonerParams& p, bool recordUndo = false);
    void setLightParams(EntityId id, const LightParams& p, bool recordUndo = false);
    void setCameraParams(EntityId id, const CameraParams& p, bool recordUndo = false);
    void setSplineData(EntityId id, SplineNodeData data, bool recordUndo = false,
                       std::optional<HistoryCustomOp> selection = {});
    void restoreSplineDataNoUndo(EntityId id,
                                 const SplineNodeData& d,
                                 EntityKind restoreKind,
                                 const std::optional<parametric::ParamSplineDesc>& restoreParamDesc);
    void setSplinePatchParams(EntityId id, const SplinePatchParams& p, bool recordUndo = false);
    void setTargetParams(EntityId id, const TargetParams& p, bool recordUndo = false);
    void setExtrudeParams(EntityId id, const cad::ExtrudeParams& p, bool recordUndo = false);
    void setLatheParams(EntityId id, const cad::LatheParams& p, bool recordUndo = false);
    void setSweepParams(EntityId id, const cad::SweepParams& p, bool recordUndo = false);
    void setBooleanParams(EntityId id, const BooleanParams& p, bool recordUndo = false);
    void setUniteParams(EntityId id, const cad::UniteParams& p, bool recordUndo = false);
    void setParamSolidDesc(EntityId id, const parametric::ParamSolidDesc& p, bool recordUndo = false);
    void setParamSplineDesc(EntityId id, const parametric::ParamSplineDesc& p, bool recordUndo = false);
    void setPlantParams(EntityId id, const plants::PlantParams& p, bool recordUndo = false);
    void setStockAssetParams(EntityId id, const StockAssetParams& p, bool recordUndo = false);
    bool applyStockCarColorPreset(EntityId id, const std::string& presetName, bool recordUndo = true);

    // Sparse Tag Stores (Morph, Spline Physics, Curvature, Material Stack) — 0 overhead when unused!
    MorphTag*         morphTag(EntityId id);
    const MorphTag*   morphTag(EntityId id) const;
    MorphTag&         ensureMorphTag(EntityId id);
    void              removeMorphTag(EntityId id);

    SplinePhysicsTag*       physicsTag(EntityId id);
    const SplinePhysicsTag* physicsTag(EntityId id) const;
    SplinePhysicsTag&       ensurePhysicsTag(EntityId id);
    void                    removePhysicsTag(EntityId id);

    CurvatureTag*                    curvatureTag(EntityId id);
    const CurvatureTag*              curvatureTag(EntityId id) const;
    std::vector<CurvatureTag>*       curvatureTags(EntityId id);
    const std::vector<CurvatureTag>* curvatureTags(EntityId id) const;
    CurvatureTag&                    ensureCurvatureTag(EntityId id);
    CurvatureTag&                    addCurvatureTag(EntityId id, CurvatureTag tag = {});
    bool                             removeCurvatureTagAt(EntityId id, u32 tagIdx);
    void                             removeCurvatureTag(EntityId id);

    QuadPatchTag*                    quadPatchTag(EntityId id);
    const QuadPatchTag*              quadPatchTag(EntityId id) const;
    QuadPatchTag&                    ensureQuadPatchTag(EntityId id);
    void                             removeQuadPatchTag(EntityId id);
    static bool prepareQuadPatch(QuadPatchTag& tag, CanonicalMesh& surface, JobSystem* jobs = nullptr,
                                 const cad::QuadPatchGpuSolveFn& solver = {});

    const std::vector<MaterialFaceTag>* materialTags(EntityId id) const;
    void setMaterialTags(EntityId id, std::vector<MaterialFaceTag> tags);
    const std::vector<NamedSurfaceDef>* namedSurfaces(EntityId id) const;
    void setNamedSurfaces(EntityId id, std::vector<NamedSurfaceDef> surfaces);
    EntityId resolveMaterialSurfaceOwner(EntityId id) const;
    std::vector<std::string> patchCellKeysForEntity(EntityId id) const;
    void resolveMaterialTagCells(EntityId id,
                                 const MaterialFaceTag& tag,
                                 std::vector<u32>& outCells,
                                 std::vector<std::string>* outMissingSurfaces = nullptr,
                                 std::vector<std::string>* outMissingKeys = nullptr,
                                 std::vector<u32>* outOutOfRange = nullptr,
                                 const PatchCellIndex* index = nullptr) const;
    std::vector<MaterialDiagnosticWarning> validateMaterials(const std::vector<CanonicalMesh>* meshes,
                                                             EntityId filterEntity = EntityId::invalid()) const;
    struct EntityMaterialChip {
        u32     materialId        = kInvalidU32;
        u32     tagIndex          = kInvalidU32; // Index into materialTags(id), or kInvalidU32 for synthetic base/palette chip
        Guid128 tagUid{};
        bool    isUnmasked        = true;
        bool    representsBaseMat = false;
        bool    isPaletteFallback = false;
    };
    static bool isUnmaskedMaterialTag(const MaterialFaceTag& tag) {
        return tag.faceIndices.empty() && !tag.hasCells() && tag.authoredFaceMaskBytes == 0u;
    }
    std::vector<EntityMaterialChip> collectEntityMaterialChips(EntityId id,
                                                               std::span<const CanonicalMesh> meshes = {}) const;
    bool remapEntityMaterialFaceTags(EntityId id, std::span<const u32> oldToNewTriMap, u32 newTriCount);
    bool remapEntityMaterialFaceTagsBySourceFaces(EntityId id, std::span<const i32> sourceFaces);
    void applyMaterialTagsToMesh(EntityId id, CanonicalMesh& mesh, const PatchCellIndex* index = nullptr) const;
    bool applyMaterialTagListToMesh(std::span<const MaterialFaceTag> tags, CanonicalMesh& mesh,
                                    EntityId owner = {}, const PatchCellIndex* index = nullptr) const;
    u32  effectiveMaterialId(EntityId id) const; // Resolves own unmasked material or inherited ancestor material!

    // Scene Documentation (Doc) & AuthorData stores
    SceneDocStore&                  documentation() { return doc_; }
    const SceneDocStore&            documentation() const { return doc_; }
    // Call after the common transition and ledger preflight, before committing history.
    void publishAuthorChange(HistoryEntry* history, Guid128 owner, AuthorEnvelope next);
    AuthorDataStore&                authorData() { return authorData_; }
    const AuthorDataStore&          authorData() const { return authorData_; }
    FrameFieldsStore&               fields() { return fields_; }
    const FrameFieldsStore&         fields() const { return fields_; }
    SceneControlProgramStore&       programs() { return programs_; }
    const SceneControlProgramStore& programs() const { return programs_; }
    // Sparse per-entity diagnostic/link errors (e.g. FileInstance include cycle or missing file -> red name in Browser!)
    const std::string* entityError(EntityId id) const {
        auto it = entityErrors_.find(id.raw);
        return (it != entityErrors_.end() && !it->second.empty()) ? &it->second : nullptr;
    }
    const std::string* generatorError(EntityId id) const {
        auto it = lastGeneratorErrors_.find(id.raw);
        return (it != lastGeneratorErrors_.end() && !it->second.empty()) ? &it->second : nullptr;
    }
    const std::string* effectiveObjectError(EntityId id) const {
        if (const auto* e = entityError(id)) return e;
        return generatorError(id);
    }
    void setEntityError(EntityId id, std::string msg) {
        if (msg.empty()) entityErrors_.erase(id.raw);
        else entityErrors_[id.raw] = std::move(msg);
    }
    void clearEntityError(EntityId id) { entityErrors_.erase(id.raw); }

    std::vector<UnknownHashRecord>&       unknownHashRecords() { return unknownHashRecords_; }
    const std::vector<UnknownHashRecord>& unknownHashRecords() const { return unknownHashRecords_; }

    // Canonical 9-mode HASH shading persistence (0..5 legacy + 6=render, 7=render-wire, 8=render-isoparms)
    u8   savedShadingMode() const { return savedViewShadings_[savedActiveViewIndex_]; }
    void setSavedShadingMode(u8 m) { setSavedViewShading(savedActiveViewIndex_, m); }
    u8   savedViewShading(u8 idx) const { return savedViewShadings_[idx <= 3u ? idx : 0u]; }
    void setSavedViewShading(u8 idx, u8 m) {
        const u8 i = (idx <= 3u) ? idx : 0u;
        savedViewShadings_[i] = m < editor::view::kShadingCount ? m : editor::view::kDefaultSavedShading[i];
    }
    bool hasCustomShading() const { return savedViewShadings_ != editor::view::kDefaultSavedShading; }
    void resetViewShading() { savedViewShadings_ = editor::view::kDefaultSavedShading; }
    u8   savedActiveViewIndex() const { return savedActiveViewIndex_; }
    void setSavedActiveViewIndex(u8 idx) { savedActiveViewIndex_ = (idx <= 3u) ? idx : 0u; }
    bool savedSingleView() const { return savedSingleView_; }
    void setSavedSingleView(bool s) { savedSingleView_ = s; }
    bool uniteResolutionFits(u32 resolution, EntityId frame, std::span<const EntityId> inputs) const;
    bool uniteResolutionFits(u32 resolution, EntityId owner) const {
        return uniteResolutionFits(resolution, owner, childrenOf(owner));
    }
    bool organicPatchFits(u32 subdiv, EntityId id, bool uv = false,
                          std::span<const EntityId> inputs = {}) const;
    const ResolvedSplineSummary* resolvedSplineSummary(EntityId id) const {
        auto it = resolvedSplineSummaries_.find(id.raw);
        return it != resolvedSplineSummaries_.end() ? &it->second : nullptr;
    }
    const BooleanEvalReport* booleanEvalReport(EntityId id) const {
        auto it = booleanEvalReports_.find(id.raw);
        return it != booleanEvalReports_.end() ? &it->second : nullptr;
    }
    const DisplayUnit& displayUnit() const { return kDisplayUnits[savedDisplayUnit_]; }
    void stepDisplayUnit(int delta) {
        const i64 next = i64{savedDisplayUnit_} + delta;
        savedDisplayUnit_ = static_cast<u8>(std::clamp<i64>(next, 0, std::size(kDisplayUnits) - 1));
    }
    u8   savedDisplayUnit() const { return savedDisplayUnit_; }
    void setSavedDisplayUnit(u8 u) { savedDisplayUnit_ = validUnit(u) ? u : kMillimeters; }
    u8   savedRescaleUnit() const { return savedRescaleUnit_; }
    void setSavedRescaleUnit(u8 u) { savedRescaleUnit_ = validUnit(u) ? u : kMillimeters; }
    const std::vector<f64>& savedHashCamera() const { return savedHashCamera_; }
    void setSavedHashCamera(std::vector<f64> camera) { savedHashCamera_ = std::move(camera); }
    bool applySceneControlProperty(const std::string& targetNameOrGuid, const std::string& propertyPath, f64 value, bool boolVal);
    u32  evaluateSceneControlProgram(const SceneControlProgram& prog);
    u32  evaluateSceneControlProgramWithUndo(const SceneControlProgram& prog,
                                             const std::string& label = "Run Program",
                                             const SceneControlWidget* widget = nullptr, f64 previousValue = 0.0);

    // Keyframed Timeline & Animation System
    AnimationSystem&       animation() { return animation_; }
    const AnimationSystem& animation() const { return animation_; }

    // Optional GPU SplinePatch evaluator callback (wired to Dx12SplinePatchGenerator in frame_native!)
    using GpuSplinePatchFn = std::function<bool(RmfRibbonWork&, CanonicalMesh&)>;
    // Synchronous editor commands may evaluate the scene before the render loop.
    // Use the same host evaluator for both paths, including after scene.clear().
    GpuSplinePatchFn      hostPatchEvaluator;
    std::function<void(std::span<const u32>)> hostPatchPublisher;
    cad::UniteGpuBackend* hostUniteEvaluator = nullptr;
    using CloneMeshFn      = std::function<u32(u32 srcMeshIndex)>;
    using AppendMeshFn     = std::function<u32(CanonicalMesh&& mesh)>;
    void setCloneMeshCallback(CloneMeshFn fn) { cloneMeshFn_ = std::move(fn); }
    void setAppendMeshCallback(AppendMeshFn fn) { appendMeshFn_ = std::move(fn); }
    const std::vector<CanonicalMesh>* canonicalMeshes() const { return canonicalMeshesMut_; }
    u32  appendCanonicalMesh(CanonicalMesh mesh) const {
        if (appendMeshFn_) return appendMeshFn_(std::move(mesh));
        if (canonicalMeshesMut_) {
            const u32 idx = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back(std::move(mesh));
            return idx;
        }
        return kInvalidU32;
    }
    u32  cloneMeshIndex(u32 srcMeshIndex) const {
        if (cloneMeshFn_) return cloneMeshFn_(srcMeshIndex);
        if (canonicalMeshesMut_ && srcMeshIndex < canonicalMeshesMut_->size()) {
            const u32 cloned = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[srcMeshIndex]);
            return cloned;
        }
        return srcMeshIndex;
    }

    // Shared Spline / Morph / Physics ownership resolution (handles SplinePatch parent -> child editable Spline!)
    EntityId resolveSplineSource(EntityId id) const;
    EntityId resolveMorphOwner(EntityId id) const;
    bool     hasActiveMorphEditSession() const;
    bool     enterMorphEditSession(EntityId id);
    bool     exitMorphEditSession(EntityId id);
    bool     restoreAllSplinePhysicsToRest();

    // Camera navigation revision tracking so non-authored-camera Undo/Redo preserves navigated camera poses
    void markCameraNavigated(EntityId camId) {
        if (!camId.isValid() || !isAlive(camId)) return;
        const u32 s = handles_.toDense(camId);
        if (kinds_[s] != EntityKind::Camera) return;
        ++cameraNavRevisions_[guids_[s]];
    }

    bool isCameraNavigated(Guid128 guid) const {
        auto it = cameraNavRevisions_.find(guid);
        return it != cameraNavRevisions_.end() && it->second > 0u;
    }
    void applyLivePose(EntityId id, const SceneFrame& local);
    bool isLivePoseOverridden(Guid128 guid) const {
        return livePoseOverridden_.contains(guid);
    }

    // Procedural CAD Generator & Tag evaluation -> zero cost when absent!
    bool hasCadGenerators() const {
        return !splineData_.empty() || !splinePatchParams_.empty() || !extrudeParams_.empty() ||
               !latheParams_.empty() || !sweepParams_.empty() || !booleanParams_.empty() ||
               !uniteParams_.empty() || !paramSolidDescs_.empty() || !paramSplineDescs_.empty() ||
               !plantParams_.empty() || !morphTags_.empty() || !curvatureTags_.empty() ||
               !quadPatchTags_.empty() || !pendingMeshSourceRestores_.empty();
    }
    bool hasActivePhysics() const { return !physicsTags_.empty(); }
    void markCadDirty() { ++cadGeneratorRevision_; }
    u64  cadGeneratorRevision() const { return cadGeneratorRevision_; }
    bool hasPendingCadWork() const noexcept {
        if (!hasCadGenerators()) return false;
        return cadGeneratorRevision_ != lastCadEvalGenRev_ ||
               cadStructureRevision_ != lastCadEvalStructRev_ ||
               !pendingCadOwners_.empty() ||
               !pendingAutoLodEntities_.empty() ||
               ((!booleanParams_.empty() || !uniteParams_.empty()) &&
                lastCadEvalTransformRev_ != transformRevision_) ||
               (!pendingSweepPreviews_.empty() &&
                sweepPreviewHistoryRev_ != historyReplayRevision_);
    }
    EntityId splinePreviewOwner(EntityId source, u64 evaluatedRevision) const;
    bool canPreviewSweep(EntityId id) const;
    bool queueSweepPreview(EntityId id, SplineCageData cage);
    bool clearSweepPreview(EntityId id = EntityId::invalid());
    const SplineCageData* sweepPreviewCage(EntityId id) const;
    bool hasSweepPreviews() const noexcept {
        return !pendingSweepPreviews_.empty() && sweepPreviewHistoryRev_ == historyReplayRevision_;
    }
    void setInteractiveTransformActive(bool active) {
        if (interactiveTransformActive_ == active) return;
        interactiveTransformActive_ = active;
        if (!active && !uniteParams_.empty()) {
            // Settle Quality Unite mesh on drag release after live Fast preview!
            ++cadGeneratorRevision_;
        }
    }
    struct ProfileSurface {
        SplineCageData cage;
        CanonicalMesh planar;
        std::vector<EntityId> consumed;
        std::vector<SplineCageData> sources;
        std::string error;
    };
    enum class ProfilePurpose { Display, Inspect, MakeEditable };
    // Visit staged per-source cell selections in the evaluator's order.
    // Do not mutate the scene until all selected addresses have validated.
    bool resolvePatchCells(EntityId surface, std::span<const u32> cells,
        const std::function<bool(EntityId, std::span<const SplineCell>, std::span<const u32>)>& visit,
        std::string& error) const;
    bool buildGeneratorCage(EntityId owner, ProfileSurface& out, ProfilePurpose purpose) const;
    bool visitProfileCages(EntityId owner, EntityId child,
        const std::function<void(const SplineCageData&, const Mat4d&)>& visit,
        std::vector<std::string>* sourcePaths = nullptr,
        bool allowSweepPreview = false) const;
    bool evaluateCadGenerators(std::vector<CanonicalMesh>& meshes,
                               std::vector<u32>& outRebuiltMeshIndices,
                               const GpuSplinePatchFn& gpuPatchFn = {},
                               const cad::QuadPatchGpuSolveFn& quadPatchGpuFn = {},
                               JobSystem* jobs = nullptr);
    void publishCad(std::vector<CanonicalMesh>& meshes, JobSystem* jobs = nullptr,
                    const cad::QuadPatchGpuSolveFn& quadPatchGpuFn = {});
    SplinePatchOptions splinePatchOptions(EntityId id) const;
    SplineDisplayPlan splineDisplayPlan(EntityId id, const SplineNodeData& source) const;
    using AutoLodView = patch_lod::View;
    bool updateSplinePatchAutoLod(Vec3d cameraWorldPos, f64 fovYRad, f64 viewportHeightPx, bool isOrtho = false, f64 orthoHeight = 1.0);
    bool updateSplinePatchAutoLodViews(std::span<const AutoLodView> views, bool componentEdit = false);
    bool restoreSplinePatchFullLod();
    bool hasReducedPatchMeshes() const;
    bool ensureFullPatchMeshes(std::vector<CanonicalMesh>& meshes, std::span<const EntityId> owners);
    bool ensureFullPatchMeshes(std::vector<CanonicalMesh>& meshes, EntityId only = EntityId::invalid());
    inline static std::function<bool()> physicsCheckpoint;
    bool stepSplinePhysics(f64 dtSec, std::vector<CanonicalMesh>* meshes, std::vector<u32>& outRebuiltMeshIndices,
                           const GpuSplinePatchFn& gpuPatchFn = {}, EntityId onlyEntity = EntityId::invalid(),
                           PhysicsProgress* progress = nullptr);
    // Optional mesh span for Surface Cloner sampling
    void setSurfaceClonerMeshes(std::span<const CanonicalMesh> meshes) {
        // The host refreshes this span every frame, even for an unchanged scene.
        if (meshes.data() != surfaceClonerMeshes_.data() || meshes.size() < surfaceClonerMeshes_.size())
            surfaceCdfCache_.clear();
        surfaceClonerMeshes_ = meshes;
        surfaceClonerMeshesExplicit_ = !meshes.empty() && (!canonicalMeshesMut_ || meshes.data() != canonicalMeshesMut_->data());
    }
    std::span<const CanonicalMesh> activeSurfaceClonerMeshes() const {
        return surfaceClonerMeshesExplicit_ ? surfaceClonerMeshes_
             : (canonicalMeshesMut_ ? std::span<const CanonicalMesh>(*canonicalMeshesMut_) : surfaceClonerMeshes_);
    }

    // Hierarchy & Scene Graph Core Operations (all Undo-integrated & cycle-safe!)
    EntityId              parentOf(EntityId id) const;
    std::vector<EntityId> childrenOf(EntityId id) const;
    // Read-only preorder. Returning false prunes the current branch.
    void visitSubtree(EntityId root, const std::function<bool(EntityId, u32)>& descend) const;
    std::vector<EntityId> subtreeOf(EntityId root) const;
    bool measureObjectBounds(std::span<const EntityId> roots, std::span<const CanonicalMesh> meshes,
                             const Mat4d& worldToBasis, const Mat4d* symmetry, Vec3d& outMin, Vec3d& outMax,
                             f64* restMax = nullptr, f64* worldSpan = nullptr) const;
    bool                  isAncestorOf(EntityId candidateAncestor, EntityId node) const;
    // One ordered binding for native queries and suspended web reads. Local
    // frames, parent links, Target precedence and request order stay in C++.
    struct TimedGraph {
        std::vector<EntityId> owners;
        std::vector<u32> requested;
        std::vector<editor::anim_edit::TimedGraphNode> nodes;
        std::vector<editor::anim_edit::TimedGraphAxisTrack> tracks;
        std::vector<std::vector<anim::AxisKey>> nativeKeys;

        editor::anim_edit::Status evaluate(editor::anim_edit::TimedGraphRequest request,
                                           editor::anim_edit::TimedGraphResult& result,
                                           std::string* error = nullptr) const;
    };
    bool bindTimedGraph(std::span<const EntityId> owners, TimedGraph& graph, bool nativeTracks) const;
    std::optional<editor::anim_edit::AuthorPose> readAuthorPose(EntityId owner, f64 frame) const;
    bool sampleEntityMotionPath(EntityId owner, u32 samples, editor::anim_edit::TimedGraphResult& out) const;

    bool                  isTargetLinkValid(EntityId targetEntity, EntityId refEntity) const;
    bool                  validTargetGraph(EntityId owner, EntityId parent,
                                           std::optional<Guid128> reference = std::nullopt) const;
    bool                  wouldReparentCreateTargetCycle(EntityId id, EntityId newParent) const;
    EntityId              createGeneratorWithInputs(const EntityCreateDesc& desc, std::span<const EntityId> inputs,
                                                     HistoryEntry& history);
    bool                  isInstanceLinkValid(EntityId instanceEntity, EntityId sourceEntity,
                                              std::optional<EntityId> proposedParent = std::nullopt) const;
    bool                  freezeTargetsForRemovedEntities(std::span<const EntityId> removedIds,
                                                          TransformDeltaEntry& outDelta) const;
    // A transaction replacing an Instance or Cloner reference supplies its
    // final GUID here (zero to unbind) and writes the parameters in that entry.
    bool                  reparentEntity(EntityId id, EntityId newParent, bool preserveWorldFrame = true,
                                         bool recordUndo = true, HistoryEntry* transaction = nullptr,
                                         std::optional<Guid128> pendingSource = {});
    bool                  reorderEntityRelativeTo(EntityId id, EntityId targetSibling, bool placeAfter, bool recordUndo = true);
    // Multi-root Objects Browser DnD (dropZone: -1=before target, 0=first child of target, +1=after target, 2=last root)
    bool                  reparentOrReorderRootsWithUndo(std::span<const EntityId> rootIds,
                                                         EntityId target,
                                                         int dropZone,
                                                         bool copyMode = false);
    i32                   siblingOrderOf(EntityId id) const;
    bool                  hasCustomSiblingOrder() const { return hasCustomSiblingOrder_; }
    std::vector<u32>      orderedSlots() const;
    // Both HASH passes consume the same order. A monotone row sequence
    // needs no index vector. Only mixed orders retain a permutation.
    struct AuthoredOrder {
        u32 size = 0;
        bool reverse = false;
        std::vector<u32> slots;

        u32 operator[](size_t i) const {
            if (!slots.empty()) return slots[i];
            return reverse ? size - 1 - static_cast<u32>(i) : static_cast<u32>(i);
        }
    };
    AuthoredOrder         authoredOrder() const;
    std::vector<u32>      authoredSlots() const;
    EntityId              createHierarchyOwner(EntityKind kind, EntityId parent, std::string_view name = {},
                                                Guid128 reference = {});
    bool                  updateTargetPlacement(EntityId id, EntityId parent, Guid128 reference, HistoryEntry& entry);
    EntityId              createGroup(EntityId parent, std::string_view name) {
        return createHierarchyOwner(EntityKind::Group, parent, name);
    }
    EntityId              group(std::span<const EntityId> ids, const std::string& name, bool recordUndo = true);
    std::vector<Guid128>  orderedGuids() const;
    EntityId              groupSelected(const std::string& name = editor::defaultGroupName, bool recordUndo = true);
    u32                   ungroup(std::span<const EntityId> ids, bool recordUndo = true);
    u32                   ungroupSelected(bool recordUndo = true) { return ungroup(selectedEntities(), recordUndo); }
    struct PendingDuplicate {
        std::vector<EntitySnapshot> created;
        HistorySelectionOp selection;
        HistoryMotionOp motion;
    };
    std::vector<EntityId> duplicateEntities(std::span<const EntityId> rootIds, bool recordUndo = true,
                                            std::string* authorError = nullptr, PendingDuplicate* pending = nullptr);
    void                  fillCopySceneInput(std::vector<editor::copy::SceneNode>& nodes,
                                             std::vector<editor::copy::ObjectRef>& refs) const;
    void finishDuplicate(PendingDuplicate& pending, bool commit, const char* label = "Ctrl-Duplicate");
    bool                  deleteEntitiesWithUndo(std::span<const EntityId> ids, bool deleteSubtrees = false,
                                                 std::optional<HistoryCustomOp> selection = {});
    bool                  rescaleSelectedOrScene(f64 factor, bool recordUndo = true);
    bool                  autoPivotSelected(bool recordUndo = true,
                                            const Vec3d* cameraEyeWorld = nullptr,
                                            std::span<const CanonicalMesh> meshes = {});
    std::vector<EntityId> bakeGeneratorToEntities(EntityId genId, bool recordUndo = true);
    void buildConvertInputs(std::vector<editor::convert::SceneNode>& outNodes,
                            std::vector<editor::convert::RefEdge>& outRefs,
                            std::vector<u32>& outSoloLive) const;
    bool applyConvertCleanup(const editor::convert::CleanupPlan& plan,
                             HistoryEntry* hist,
                             bool recordUndo);
    void finishInstanceLocalization(EntityId owner, HistoryEntry* history);
    bool localizeInstances(std::span<const EntityId> ids, const std::function<bool(EntityId)>& readFile);
    bool convertMeshEntityToSplinePatchInPlace(EntityId meshId, std::vector<CanonicalMesh>& meshes);
    bool                  bakeQuadPatchTagToSplinePatchWithUndo(EntityId id,
                                                                SplineCageData&& bakedCage,
                                                                u32 subdiv,
                                                                std::vector<CanonicalMesh>& meshes,
                                                                bool recordUndo = true);

    EntitySnapshot snapshotEntity(EntityId id) const;
    EntityId       restoreEntitySnapshot(const EntitySnapshot& snap);
    void           restoreCompactMeshBatch(std::span<const CompactMeshDeleteRecord> records);

    // Isolate Mode (Solo view: temporarily hides non-isolated entities without mutating kEntityVisible or Undo!)
    bool isIsolated() const { return solo_.active(); }
    const editor::solo::SoloState& soloState() const noexcept { return solo_; }
    bool isEntityIsolated(EntityId id) const {
        return solo_.active() && isAlive(id) && solo_.isSlotInSolo(handles_.toDense(id), parentSlots_, guids_);
    }
    bool isSlotVisibleEffective(u32 denseSlot) const;
    bool isSlotEnabledEffective(u32 denseSlot) const;
    bool isCameraNavigationOwnedByAnimation(EntityId camId) const;
    static Mat4d initialCubicProjectionForWorld(const Mat4d& world);
    editor::solo::Status setSolo(bool enabled, std::span<const EntityId> ids);
    bool toggleIsolateSelected();
    bool setIsolated(std::span<const EntityId> ids);
    void clearIsolate();

    // Material & Texture Asset Library (WASM-clean authoring store)
    bool isDefaultMaterial(u32 materialId) const {
        return materialId == 0u && generatedDefaultMaterial_.isValid() && !materials_.empty() &&
               materials_[0].uid == generatedDefaultMaterial_;
    }
    bool isMaterialReferencedLive(u32 matIdx, std::span<const CanonicalMesh> meshes = {}) const;
    void eraseMaterialAtAndRemap(u32 removeIdx, std::vector<CanonicalMesh>* meshesOverride = nullptr);
    u32  ensureDefaultMaterial();
    // Only an unchanged, generated placeholder can be absent from HASH.
    bool hasUnusedGeneratedDefault(std::span<const CanonicalMesh> meshes) const;
    u32  addTextureAsset(TextureAssetRecord asset);
    u32  deduplicateOrAddTextureAsset(TextureAssetRecord asset);
    bool removeTextureAssetByGuid(Guid128 guid);
    u32  findTextureAssetByGuid(Guid128 guid) const;
    u32  findEnvironmentAsset(std::string_view reference) const;
    bool isTextureReferencedLive(u32 assetIdx) const;
    bool isTextureCardHidden(Guid128 guid) const { return hiddenTextureCards_.contains(guid); }
    u32  addMaterial(MaterialRecord mat);
    u32  addMaterialWithUndo(MaterialRecord mat);
    u32  insertMaterialCopiesWithUndo(const MaterialClipboard& source, editor::material::ShelfInsert placement,
                                      std::optional<MaterialShelfSelection> selection = {});
    MaterialShelfSelection snapshotShelf(std::span<const u32> indices, editor::material::ShelfFocus focus) const;
    std::optional<MaterialShelfSelection> takeShelfSelection();
    bool deleteMaterialWithUndo(u32 materialId);
    bool deleteMaterialsBatchWithUndo(std::span<const u32> materialIds,
                                      std::optional<MaterialShelfSelection> selection = {});
    bool hasMaterialCleanup(std::span<const CanonicalMesh> meshes) const { return planShelfCleanup(meshes, nullptr); }
    u32  cleanupAndDeduplicateMaterialsWithUndo(std::span<CanonicalMesh> meshes);
    u32  findIdenticalMaterial(u32 matId, bool includeDefault = true) const;
    u32  countMaterialUsers(u32 matId) const;
    u32  beginAutoSplitMaterialEdit(u32 matId,
                                    std::span<const EntityId> targetEntities,
                                    std::vector<std::pair<EntityId, u32>>& outBeforeAssigns);
    void rollbackAutoSplitMaterialEdit(u32 tempMatId,
                                       std::span<const std::pair<EntityId, u32>> beforeAssigns);
    u32  commitAutoSplitMaterialEdit(u32 tempMatId,
                                     u32 origMatId,
                                     std::span<const std::pair<EntityId, u32>> beforeAssigns,
                                     bool rejoin = true);
    u32  deduplicateMaterialIfIdenticalWithUndo(u32 matId);
    u32  pruneUnusedTextureAssets();
    bool renameMaterialWithUndo(u32 materialId, std::string newName);
    bool materialHasUv(u32 materialId, std::span<const CanonicalMesh> meshes = {}) const;
    bool setMaterialMapAssetWithUndo(u32 materialId, u32 mapSlot, u32 assetIdx, MaterialMapEdit edit = {});
    bool clearMaterialMapWithUndo(u32 materialId, u32 mapSlot);
    void updateMaterial(u32 materialId, const MaterialRecord& mat);
    void updateMaterialWithUndo(u32 materialId, const MaterialRecord& beforeMat, const MaterialRecord& afterMat);
    u32  findMaterialByGuid(Guid128 guid) const;
    void clearMaterials();

    const std::vector<MaterialRecord>&     materials() const { return materials_; }
    std::vector<MaterialRecord>&           materialsMut() { ++materialRevision_; return materials_; }
    const std::vector<TextureAssetRecord>& textureAssets() const { return textureAssets_; }
    std::vector<TextureAssetRecord>&       textureAssetsMut() { ++materialRevision_; return textureAssets_; }
    u64                                    materialRevision() const { return materialRevision_; }
    void                                   bumpMaterialRevision() { ++materialRevision_; }
    u64                                    meshPaletteRevision() const { return meshPaletteRevision_; }
    void                                   markMeshPaletteDirty() { ++meshPaletteRevision_; ++materialRevision_; fullGpuUploadPending_ = true; }
    std::vector<CanonicalMesh>*            canonicalMeshesMut() { return canonicalMeshesMut_; }
    void                                   setEvaluatingAnimation(bool active) { evaluatingAnimation_ = active; }
    void                                   clearManualAnimOverrides() { manualAnimOverrideRev_.clear(); }
    std::unordered_set<Guid128, Guid128Hash> activeManualAnimOverrideGuids() {
        std::unordered_set<Guid128, Guid128Hash> out;
        for (auto it = manualAnimOverrideRev_.begin(); it != manualAnimOverrideRev_.end();) {
            if (it->second == animation_.entityTrackFingerprint(it->first)) {
                out.insert(it->first);
                ++it;
            } else {
                it = manualAnimOverrideRev_.erase(it);
            }
        }
        return out;
    }
    void setCanonicalMeshesRef(std::vector<CanonicalMesh>* meshes) {
        if (canonicalMeshesMut_ != meshes) surfaceCdfCache_.clear();
        canonicalMeshesMut_ = meshes;
    }
    const std::vector<CanonicalMesh>*      canonicalMeshesPtr() const { return canonicalMeshesMut_; }

    // Host-resident GPU mesh metadata (Single GPUDevice: zero persistent CPU polygon mirror on WASM).
    const HostMeshMeta*                    meshMeta(u32 meshIndex) const noexcept {
        return (meshIndex < hostMeshMeta_.size() && hostMeshMeta_[meshIndex].valid()) ? &hostMeshMeta_[meshIndex] : nullptr;
    }
    const std::vector<HostMeshMeta>&       hostMeshMetas() const noexcept { return hostMeshMeta_; }
    bool                                   resolveMeshMeta(u32 meshIndex, HostMeshMeta& out) const noexcept;
    u32                                    allocHostMeshSlot(const HostMeshMeta& meta,
                                                             std::span<const u32> palette = {},
                                                             const Vec3d* localOrigin = nullptr);
    void                                   setHostMeshMeta(u32 meshIndex, const HostMeshMeta& meta,
                                                           const Vec3d* localOrigin = nullptr);
    void                                   setHostMeshPalette(u32 meshIndex, std::vector<u32> palette);
    void                                   releaseHostMeshSlot(u32 meshIndex);
    Vec3d                                  meshLocalOrigin(u32 meshIndex) const noexcept;
    Mat4d                                  meshPlacedFrame(u32 meshIndex, const Mat4d& world) const noexcept;
    std::span<const u32>                   meshMaterialPalette(u32 meshIndex) const noexcept;
    u64                                    hostMeshMetaRevision() const noexcept { return hostMeshMetaRevision_; }

    // Mesh slot garbage-collection & retention tracking across live entities + Undo/Redo history
    void collectReferencedMeshSlots(u32 slotCount, std::vector<u8>& outReferencedMask) const;
    void collectLiveMeshSlots(u32 slotCount, std::vector<u8>& outLiveMask) const;
    bool isMeshSlotReferencedAnywhere(u32 meshIdx) const;
    bool isMeshSlotShared(EntityId owner, u32 meshIdx, bool includeCustomLeases = true) const;
    bool isMeshSlotReferencedInHistory(u32 meshIdx, Guid128 ignoreSameEntityGuid = {}, bool includeCustomLeases = true) const;
    u32  reclaimUnreferencedMeshes(std::vector<CanonicalMesh>& meshes, std::vector<u32>* outFreeSlots = nullptr) const;
    u64  historyEvictionRevision() const { return historyEvictionRevision_; }

    // Unified Chronological Undo/Redo (configurable RAM/UI cap; Desktop default 256 MiB)
    struct UndoMark {
        u64 seq = 0u;
    };
    UndoMark undoMark() const noexcept { return UndoMark{history_.mark()}; }
    void setHostLeaseCallbacks(HostLeaseCallbacks callbacks) { hostLeases_ = std::move(callbacks); }
    bool preflightHostLease(const HistoryHostLeaseOp& op, bool isUndo) const {
        return !hostLeases_.preflightLease || hostLeases_.preflightLease(op, isUndo);
    }
    void configureHistoryBudget(const HistoryBudgetConfig& cfg);
    const HistoryBudgetConfig& historyBudgetConfig() const noexcept { return historyBudget_; }
    void setHostReservations(u64 reservedBytes, u64 externalBytes);
    u64  historyUiBytes() const noexcept { return historyUiBytes_; }
    u64  historyLastSerial() const noexcept { return history_.mark() > 0u ? history_.mark() - 1u : 0u; }
    size_t historyPendingCount() const noexcept { return history_.recording() ? history_.pending().size() : 0u; }
    const std::vector<HistoryEntry>& historyBranch(bool isUndo) const noexcept { return history_.branch(isUndo); }
    const std::vector<HistoryEntry>& historyPending() const noexcept { return history_.pending(); }
    u64  commitHostLease(HostLeaseKind kind, u64 approxBytes, u64 uiBytes, u32 flags,
                         std::string label = {}, Guid128 primaryOwner = {});
    bool updateHostLeaseBytes(u64 leaseId, u64 newApproxBytes, u64 newUiBytes,
                              std::optional<u32> newFlags = std::nullopt);
    bool retireHostLeaseById(bool fromUndo, u64 leaseId);
    bool reserveHostArchiveBytes(u64 neededBytes, bool preserveRedo, u64 pinnedLeaseId = 0u);
    bool dropRedoHistory();
    bool joinLastTwoUiLeases(u64 firstLeaseId);
    bool admitHostTransfer(bool isUndo, u64 incomingUiBytes, u64 fixedBytes) const noexcept;
    void trimHostHistory(u32 keepUndo, u32 keepRedo, u64 externalBytes, u64 reservedBytes);
    bool cancelAtomicBatch();
    u64  keepRedoUiCount() const noexcept;
    u32  keepRedoUiEntryCount() const noexcept;
    TransferStepResult beginTransfer(bool isUndo);
    TransferStepResult stepTransfer(bool hostOk = true,
                                    std::optional<HistoryHostLeaseOp> updatedLease = std::nullopt,
                                    std::string hostError = {});
    TransferStepResult beginAtomicRollback();
    void cancelTransfer();
    bool hasActiveTransfer() const noexcept { return activeTransfer_.active; }

    Mat4d objectFrameMm(u32 slot, bool objectSpace) const;
    bool setObjectPositionMm(EntityId id, u32 axis, f64 value, bool objectSpace, bool recordUndo);
    void commitTransformDelta(TransformDeltaEntry&& entry);
    bool appendTransformBatch(HistoryEntry& history, const TransformDeltaEntry& entry, bool freezePivots = false);
    struct AttributeEdit {
        std::string name;
        HistoryEntityMetaOp params;
    };
    std::vector<AttributeEdit> beginAttributes(std::span<const EntityId> ids) const;
    void finishAttributes(std::vector<AttributeEdit>& edits, const char* label = nullptr);
    void commitHistory(HistoryEntry&& entry);
    void coalesceUndoEntriesSince(UndoMark mark, std::string label);
    void coalesceUndoEntriesSince(size_t startDepth, std::string label);
    struct ControlLeasePair {
        u64 retained = 0, next = 0;
        std::span<const u8> first, last;
        std::vector<u8> combined;
    };
    // A range owns its live previews. Outside the range the same command
    // remains a history-free kinematic update.
    void finishControlGesture(u64 gesture = 0);
    bool beginControlSample(u64 gesture, editor::Operation op) {
        if (controlRedo_.gesture && controlRedo_.gesture != gesture) finishControlGesture();
        controlSampleGesture_ = gesture;
        if (op != editor::Operation::TransformSetLiveBatch || history_.recording()) return false;
        controlPreview_.emplace();
        return true;
    }
    void endControlPreview(std::vector<u8>* hostPayload = nullptr);
    enum class ControlSample { Recorded, NeedLeases, Replaced };
    ControlSample recordControlSample(u64 gesture, UndoMark first, std::vector<ControlLeasePair>* leases = nullptr);
    bool inAtomicBatch() const noexcept { return history_.recording(); }
    bool beginAtomicBatch(size_t calls, u64 byteLimit = UINT64_MAX);
    bool atomicBatchFailed() const { return history_.failed; }
    void markAtomicBatchFailed() { if (history_.recording()) history_.failed = true; }
    bool commitAtomicBatch();
    bool rollbackAtomicBatch();
    bool undo();
    bool redo();
    void clearHistory();
    u64  historyReplayRevision() const { return historyReplayRevision_; }
    const std::string& lastHistoryReplayAction() const { return lastHistoryReplayAction_; }
    u32  undoDepth() const { return static_cast<u32>(history_.depth(true)); }
    u32  redoDepth() const { return controlRedo_.gesture ? 0u : static_cast<u32>(history_.depth(false)); }
    u64  historyBytes() const {
        if (historyBudget_.exactHostLeaseBytes) {
            return historyBytes_ + hostReservedBytes_ + hostExternalBytes_ + historyTextureBytes_;
        }
        return historyBytes_ + hostReservedBytes_ + hostExternalBytes_ +
               batchSelection_.ordered.capacity() * sizeof(Guid128) +
               history_.unused() * sizeof(HistoryEntry) +
               historyTextureBytes_ + historyTextureRefs_.capacity() * sizeof(HistoryTextureRef);
    }
    std::string lastUndoLabel() const { const auto* e = history_.head(true); return e ? e->label : std::string{}; }
    std::string lastRedoLabel() const { const auto* e = controlRedo_.gesture ? nullptr : history_.head(false); return e ? e->label : std::string{}; }

    // Accessors by dense index (SoA hot arrays)
    const std::vector<EntityId>&         entityIds() const { return entityIds_; }
    const std::vector<Guid128>&          guids() const { return guids_; }
    const std::vector<EntityKind>&       kinds() const { return kinds_; }
    const std::vector<SceneFrame>& localFrames() const { return localTransforms_; }
    auto localTransforms() const { return localTransforms_ | std::views::transform(&SceneFrame::metres); }
    const std::vector<SceneFrame>& worldFrames() const { return worldTransforms_; }
    auto worldTransforms() const { return worldTransforms_ | std::views::transform(&SceneFrame::metres); }
    const std::vector<BoundingSphere4f>& localSpheres() const { return localSpheres_; }
    const std::vector<u32>&              meshIndices() const { return meshIndices_; }
    const std::vector<u32>&              materialIds() const { return materialIds_; }
    const std::vector<u32>&              colors() const { return colorRgba8_; }
    const std::vector<u8>&               roughness() const { return roughness8_; }
    const std::vector<u8>&               metallic() const { return metallic8_; }
    const std::vector<u8>&               matTypes() const { return matTypes_; }
    const std::vector<u32>&              parentSlots() const { return parentSlots_; }
    const std::vector<u32>&              depths() const { return depths_; }
    const std::vector<SceneFrame>& pivotFrames() const { return localPivots_; }
    auto localPivots() const { return localPivots_ | std::views::transform(&SceneFrame::metres); }
    const std::vector<u8>&               flags() const { return flags_; }
    const std::vector<i32>&              siblingOrders() const { return siblingOrders_; }
    const std::vector<std::string>&      names() const { return names_; }

    // Drain dirty GPU/transform entity slots accumulated since the last host sync.
    // Typed projection of an already committed host edit. Resolve references
    // only after all owners are present, without adding native Undo entries.
    struct HostParent { EntityId owner; Guid128 parent; };
    bool publishHostParents(std::span<const HostParent> rows);
    void syncHostOwner(EntityId id, EntityKind kind, i32 order, bool explicitPivot,
                       const SceneFrame& pivot, InstanceParams source, bool clonerSurface);
    void setDeltaTracking(bool enabled) noexcept {
        deltaTrackEnabled_ = enabled;
        if (!enabled) {
            deltaCreatedGuids_.clear();
            deltaDeletedGuids_.clear();
        }
    }
    // Host imports already own their rows. Drop their notifications without
    // walking the GUID index or allocating three temporary result arrays.
    void discardHostChanges() {
        if (fullGpuUploadPending_) std::fill(dirtyGpu_.begin(), dirtyGpu_.end(), u8{0});
        else for (u32 s : dirtyGpuList_) if (s < dirtyGpu_.size()) dirtyGpu_[s] = 0u;
        dirtyGpuList_.clear();
        fullGpuUploadPending_ = false;
        deltaCreatedGuids_.clear();
        deltaDeletedGuids_.clear();
    }
    bool drainHostChanges(std::vector<u32>& dirty, std::vector<u32>& created,
                          std::vector<Guid128>& deleted) {
        const bool full = fullGpuUploadPending_;
        dirty.clear();
        if (!full) dirty = dirtyGpuList_;
        created.clear();
        created.reserve(deltaCreatedGuids_.size());
        for (const auto& g : deltaCreatedGuids_) {
            const auto id = findByGuid(g);
            if (isAlive(id)) created.push_back(handles_.toDense(id));
        }
        deleted.clear();
        deleted.reserve(deltaDeletedGuids_.size());
        for (const auto& g : deltaDeletedGuids_)
            if (!findByGuid(g).isValid()) deleted.push_back(g);
        discardHostChanges();
        return full;
    }

    EntityId                     selectedEntity() const { return primarySelected_; }
    // Selection chronology survives dense slot compaction. Borrow until the next selection edit.
    std::span<const EntityId>    selectionOrder() const { return selectedList_; }
    std::vector<EntityId>        selectedEntities() const;
    std::vector<EntityId>        distinctRoots(std::vector<EntityId> ids, bool transform) const;
    std::vector<EntityId>        selectedRoots() const; // Excludes entities whose ancestor is also selected
    const std::vector<EntityId>& selectedRootsCached() const;
    std::vector<EntityId>        selectedTransformRoots() const; // Stops at Cloner boundaries
    const std::vector<EntityId>& selectedTransformRootsCached() const;
    u32                          selectedCount() const { return selectedCount_; }
    u64                          selectionRevision() const { return selectionRevision_; }

    EntityId              firstEnabledCamera() const;
    editor::CameraTransfer cameraTransfer() const;
    bool                  hasSceneHelpers() const {
        return !lightParams_.empty() || !cameraParams_.empty() || !targetParams_.empty();
    }
    void                  collectHelperSlots(std::vector<u32>& outSlots) const;
    std::vector<u32>      splineSlots() const;

    // Transient clicked Symmetry occurrence tracking & live generator occurrence lookup
    const ActiveSymmetryOccurrence&         activeSymmetryOccurrence() const { return activeSymOcc_; }
    void                                    setActiveSymmetryOccurrence(ActiveSymmetryOccurrence occ) { activeSymOcc_ = occ; }
    const std::vector<EvaluatedOccurrence>& lastEvaluatedOccurrences() const { return lastEvaluatedOccurrences_; }
    EntityId                                resolvePickedOccurrence(u32 instanceIdx,
                                                                    EntityId fallbackEntity,
                                                                    ActiveSymmetryOccurrence* outSymOcc = nullptr) const;

    // Evaluates dirty Float64 world matrices level-by-level in parallel.
    // Returns number of updated instances.
    u32 evaluateHierarchy(JobSystem& jobs);

    // Evaluates all visible meshes including Instance / Symmetry / Cloner / Boolean / Unite / SplinePatch occurrences.
    bool hasActiveGenerators() const {
        return !instanceParams_.empty() || !symmetryParams_.empty() || !clonerParams_.empty() ||
               !booleanParams_.empty() || !uniteParams_.empty() || !splinePatchParams_.empty() ||
               !extrudeParams_.empty() || !latheParams_.empty() || !sweepParams_.empty();
    }
    bool collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                     bool includeSuppressedSelectedSources = true) const;
    bool collectGeneratorOccurrencesFor(EntityId genId,
                                        std::vector<EvaluatedOccurrence>& outOccurrences,
                                        bool ignoreRootVisibility = false,
                                        std::string* outError = nullptr,
                                        bool* outRecoverable = nullptr) const;
    // Evaluates a generator's occurrences in `genId`'s own local space via LCA-cancelling
    // relative frames (matching PWA `replicaMatrix` with zero shared-ancestor cancellation).
    bool collectGeneratorLocalOccurrencesFor(EntityId genId,
                                             std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool ignoreRootVisibility = false,
                                             std::string* outError = nullptr,
                                             bool* outRecoverable = nullptr) const;
    EntityId transformParentOf(EntityId id) const;
    std::optional<SceneFrame> objectRelativeFrame(EntityId source, EntityId target,
                                                  std::span<const u32> profilePath = {}) const;
    Vec3d    entityMeshLocalOrigin(EntityId id) const noexcept {
        if (entityMeshLocalOrigin_.empty() || !id.isValid()) return {0.0, 0.0, 0.0};
        const auto it = entityMeshLocalOrigin_.find(id.raw);
        return it != entityMeshLocalOrigin_.end() ? it->second : Vec3d{0.0, 0.0, 0.0};
    }
    Mat4d    placedEntityWorld(EntityId id, const Mat4d& baseFrame) const noexcept {
        if (!id.isValid()) return baseFrame;
        if (!entityMeshLocalOrigin_.empty()) {
            if (const auto it = entityMeshLocalOrigin_.find(id.raw); it != entityMeshLocalOrigin_.end()) {
                Mat4d out = baseFrame;
                const Vec3d shift = baseFrame.transformVector(it->second);
                out.m[12] += shift.x;
                out.m[13] += shift.y;
                out.m[14] += shift.z;
                return out;
            }
        }
        if (!hostMeshLocalOrigins_.empty() && isAlive(id)) {
            const u32 mi = meshIndices_[handles_.toDense(id)];
            if (mi != kInvalidU32) return meshPlacedFrame(mi, baseFrame);
        }
        return baseFrame;
    }
    bool validateGeneratorDiagnostic(EntityId genId, std::string* outError = nullptr) const;

    // Collects active scene Light entities packed relative to current gpuOrigin() (max 16 lights)
    // Returns the occupied Solid slots, including disabled lights. GPU rows include active lights only.
    u32 collectGpuLights(std::vector<GpuSceneLight>& outLights) const;

    // Floating Origin rebasing & GPU instance packing (includes generator-expanded occurrences when present!).
    // Returns true if full GPU buffer upload is required; otherwise dirtySlots lists partial updates.
    bool syncGpuInstances(Vec3d cameraWorldPos,
                          JobSystem& jobs,
                          std::vector<GpuInstanceData>& outGpuInstances,
                          std::vector<u32>& outDirtySlots);

    Vec3d gpuOrigin() const { return gpuOrigin_; }
    void  setGpuOrigin(Vec3d origin) noexcept { gpuOrigin_ = origin; }
    const editor::view::FloatingOriginState& floatingOrigin() const { return floatingOrigin_; }
    u64   structureRevision() const { return structureRevision_; }
    u64   transformRevision() const { return transformRevision_; }
    bool  hasDirtyTransforms() const { return allTransformsDirty_ || !dirtyTransformList_.empty(); }
    Mat4d computeLiveWorldTransform(u32 slot) const { return liveWorldFrame(slot).metres(); }
    SceneFrame liveWorldFrame(u32 slot) const {
        if (slot >= localTransforms_.size()) return Mat4d::identity();
        if (!hasDirtyTransforms()) return worldTransforms_[slot];
        auto w = localTransforms_[slot];
        u32 cur = parentSlots_[slot];
        u32 guard = 0;
        while (cur != kInvalidU32 && cur < localTransforms_.size() && guard++ < count()) {
            if (kinds_[cur] == EntityKind::Cloner) break;
            w = SceneFrame::compose(localTransforms_[cur], w);
            cur = parentSlots_[cur];
        }
        return w;
    }
    u64   visibilityRevision() const { return visibilityRevision_; }
    u64   lightRevision() const { return lightRevision_; }
    u64   documentGeneration() const { return documentGeneration_; }
    void  bumpDocumentGeneration() { ++documentGeneration_; }

    // Preserved opaque per-object HASH parameters (e.g. plugin / pluginRecords / opaque plugin tags)
    void setOpaqueObjectParams(EntityId id, std::vector<u8> encodedFrameValue) {
        if (!id.isValid() || !isAlive(id)) return;
        if (encodedFrameValue.empty()) opaqueObjectParams_.erase(id.raw);
        else opaqueObjectParams_[id.raw] = std::move(encodedFrameValue);
    }
    const std::vector<u8>* opaqueObjectParams(EntityId id) const {
        auto it = opaqueObjectParams_.find(id.raw);
        return (it != opaqueObjectParams_.end() && !it->second.empty()) ? &it->second : nullptr;
    }

    // Fast lookup by stable HASH GUID
    EntityId findByGuid(Guid128 guid) const;
    Guid128  allocateFreshGuid();
    void collectSplineCagesInGenSpace(EntityId owner, EntityId child, std::vector<SplineCageData>& out,
                                      std::vector<std::string>* sourcePaths = nullptr,
                                      bool allowSweepPreview = false) const;

private:
    editor::ProfileNode profileNode(u32 slot) const;
    using CadChange = editor::ProfileChange;
    void changeCadInput(EntityId id, CadChange change);
    bool ensureProfileUsers();
    void queueScopedCadOwner(EntityId target);
    void collectDependentCsgOwners(std::span<const u32> seedSlots, bool includeSeedSelf,
                                   std::vector<u32>& outCsgSlots) const;
    bool hasPatchCellsKind(EntityId id) const;
    bool hasPatchMaterialMask(EntityId id) const;
    bool extrudeNeedsCellIds(EntityId id) const;
    bool ensureExtrudeCellMesh(EntityId id, std::vector<CanonicalMesh>& meshes);
    static std::vector<std::string> buildCageCellKeys(const SplineCageData& cage, std::string_view prefix = {});
    void collectPatchSources(EntityId owner, std::vector<SplineCageData>& cages, std::vector<std::string>* paths,
                             std::vector<EntityId>* consumed = nullptr,
                             std::vector<EntityId>* editable = nullptr) const;
    bool resolvePatchSources(EntityId owner, SplineCageData* surface, std::vector<std::string>* keys) const;
    void bindPatchMasks(EntityId id, const CanonicalMesh& mesh, const PatchCellIndex& index);
    void ensureChildIndex() const;
    u32 applyHierarchy(editor::HierarchyOp op, std::span<const EntityId> ids, std::string_view name,
                       bool recordUndo, EntityKind kind = EntityKind::Group, Guid128 reference = {});
    struct TargetGraph {
        std::vector<editor::TargetRow> rows;
        std::vector<EntityId> owners;
        EntityId camera = EntityId::invalid();  // optional first slot for navigation
        std::span<const EntityId> requested;
        std::vector<u32> requestedRows;
    };
    bool readTargetGraph(TargetGraph& graph, bool evaluate, EntityId owner = EntityId::invalid(),
                         EntityId parent = EntityId::invalid(), std::optional<Guid128> reference = {},
                         const std::unordered_set<u32>* adopted = nullptr) const;
    SceneFrame evaluatedFrame(u32 slot, const SceneFrame* parent, const SceneFrame* goal = nullptr,
                              const SceneFrame* sampledLocal = nullptr) const;
    bool freezeDeletedTargets(std::span<const EntityId> ids, std::span<const u8> removed,
                              TransformDeltaEntry& delta) const;

    void installTargetParams(EntityId id, const TargetParams& value);
    bool applyParentChange(EntityId id, EntityId newParent, bool preserveWorldFrame, bool recordUndo,
                           HistoryEntry* transaction, std::optional<EntityId> replacement = std::nullopt);
    std::vector<u32> orderedRootSlots() const;
    std::span<const u32> childSlotsOf(u32 parentSlot) const;
    void rebuildDepthOrder();
    std::vector<editor::VisibilityRow> displayRows() const;
    u32 localVisibility(u32 slot) const;
    u32 effectiveVisibility(u32 slot) const;
    void publishEnabled(u32 slot, bool enabled);
    void markVisibilityDirty(u32 slot);
    void markDirtySlot(u32 denseSlot);
    u32 packGpuMaterial(u8 flags, u32 material, u32 color, u8 rough, u8 metal, u8 type) const;
    void packGpuSlot(u32 denseSlot, GpuInstanceData& dst) const;
    void packOccurrence(const EvaluatedOccurrence& occ, GpuInstanceData& dst) const;
    bool applyInstanceLocalization(const HistoryLocalizeOp& op, bool undo);
    void applyConvertedSnapInPlace(EntityId target, const EntitySnapshot& snap);
    void publishHistory(HistoryEntry&& entry);
    bool exchangeSelection(HistorySelection& saved);
    void writeRowKeys(std::span<const HistoryRowsOp::Key> keys, bool wasCustom, bool inverse);
    void writeRowKeys(const HistoryRowsOp& edit, bool inverse) { writeRowKeys(edit.keys, edit.wasCustom, inverse); }
    bool exchangeRows(HistoryRowsOp& saved, bool inverse, bool unchanged);
    void freezeGroupPivots(EntityId owner, std::vector<Guid128>& frozen);
    void replayGroupPivots(std::span<const Guid128> frozen, bool inverse);
    void replayFrozenPivots(std::span<const editor::transform::FrozenPivot> frozen, bool inverse);
    bool transferHistory(bool isUndo);
    bool replayHistory(HistoryEntry& entry, editor::ReplayOrder replay);
    bool applyHistoryOp(HistoryOp& op, bool isUndo, bool unchanged);
    void enforceHistoryBudget(const std::vector<HistoryEntry>* protectedBranch = nullptr,
                              u64 extraNeededBytes = 0u,
                              bool protectRedo = false,
                              u64 pinnedLeaseId = 0u);
    void evictHostLeases(const HistoryEntry& entry);
    u64  computeEntryBytes(const HistoryEntry& entry) const noexcept;
    void recomputeHistoryByteTotals() noexcept;
    void finishActiveTransferSuccess();
    TransferStepResult finishActiveRollback(bool restored);
    TransferStepResult advanceActiveTransfer();
    void insertMaterialAtAndRemap(u32 insertIdx, MaterialRecord mat);
    void spliceMaterialsAndRemap(u32 first, u32 removed, std::span<const MaterialRecord> inserted,
                                 std::vector<CanonicalMesh>* meshesOverride = nullptr);
    void prepareHistoryTextureLeases(HistoryEntry& entry) const;
    void adjustHistoryTextureLeases(const HistoryEntry& entry, bool retain);
    void refreshHistoryTextureBytes();
    void resolveMaterialTextureGuids(MaterialRecord& material) const;
    struct MaterialBindingsSnapshot;
    bool planShelfCleanup(std::span<const CanonicalMesh> meshes, std::vector<u32>* aliases) const;
    u32 applyMaterialAliasesWithUndo(std::vector<u32> aliases, HistoryEntry entry,
                                     std::optional<MaterialShelfSelection> selection = {});
    u32 commitMaterialBinding(HistoryEntry entry, u32 materialId);
    void captureMaterialTextureGuids(MaterialRecord& material) const;
    std::unordered_map<u32, u32> replaceMaterialsPreservingExternal(const std::vector<MaterialRecord>& targetMats);
    void remapExternalMaterialReferences(const std::unordered_map<u32, u32>& extRemap,
                                         const std::unordered_set<u32>* skipMeshIndices = nullptr);
    std::vector<Guid128> materialTextureLeases(std::span<const MaterialRecord> materials) const;
    struct GeneratorPath {
        EntityId id;
        const GeneratorPath* parent;
        bool& ok;
        std::string* error = nullptr;
        bool* recoverable = nullptr;
        void fail(const std::string& msg, bool isRecoverable = false) const {
            ok = false;
            if (error && error->empty()) *error = msg;
            if (recoverable && isRecoverable) *recoverable = true;
        }
    };
    void expandGenerator(EntityId genId, std::vector<EvaluatedOccurrence>& out, const GeneratorPath& path,
                         bool ignoreRootVisibility = false) const;
    void expandGeneratorLocal(EntityId genId, std::vector<EvaluatedOccurrence>& out, const GeneratorPath& path,
                              bool ignoreRootVisibility = false) const;
    void collectSubtreeMeshes(EntityId root,
                              const Mat4d& transformPrefix,
                              EntityId ownerOverride,
                              u8 ownerFlagsOverride,
                              std::vector<EvaluatedOccurrence>& out,
                              const GeneratorPath* path,
                              bool fromSymmetry = false,
                              bool ignoreRootVisibility = false,
                              bool requireEnabled = true,
                              EntityId relativeTo = EntityId::invalid(),
                              const Mat4d* worldSymmetryPrefix = nullptr) const;

    HandlePool<EntityTag> handles_;

    // Dense SoA columns (indexed by dense slot 0..count-1)
    std::vector<EntityId>         entityIds_;
    std::vector<Guid128>          guids_;
    std::vector<EntityKind>       kinds_;
    std::vector<u32>              parentSlots_;
    std::vector<u32>              depths_;
    std::vector<SceneFrame>       localTransforms_;
    std::vector<SceneFrame>       localPivots_;
    std::vector<SceneFrame>       worldTransforms_;
    std::vector<BoundingSphere4f> localSpheres_;
    std::vector<u32>              meshIndices_;
    std::vector<u32>              materialIds_;
    std::vector<u32>              colorRgba8_;
    std::vector<u8>               roughness8_;
    std::vector<u8>               metallic8_;
    std::vector<u8>               matTypes_;
    std::vector<u8>               flags_;
    // One document bit per dense owner. Keep HASH folding separate from kEntityHovered.
    std::vector<bool>             folded_;
    // Group pivots have an implicit value at the origin. A frozen or
    // explicitly authored origin must still be written on the next save.
    std::vector<bool>             explicitPivots_;
    std::vector<u8>               dirtyTransform_;
    std::vector<u8>               dirtyGpu_;
    std::vector<std::string>      names_;

    // Sparse generator, spline, CAD, hardware, plant, camera, target & tag tables (zero memory overhead for plain 500k meshes!)
    std::unordered_map<u32, InstanceParams>              instanceParams_;
    std::unordered_map<u32, SymmetryParams>              symmetryParams_;
    std::unordered_map<u32, ClonerParams>                clonerParams_;
    std::unordered_map<u32, LightParams>                 lightParams_;
    std::unordered_map<u32, CameraParams>                cameraParams_;
    std::unordered_map<u32, SplineNodeData>              splineData_;
    std::unordered_map<u32, SplinePatchParams>           splinePatchParams_;
    std::unordered_map<u32, TargetParams>                targetParams_;
    std::unordered_map<u32, cad::ExtrudeParams>          extrudeParams_;
    std::unordered_map<u32, cad::LatheParams>            latheParams_;
    std::unordered_map<u32, cad::SweepParams>            sweepParams_;
    std::unordered_map<u32, BooleanParams>               booleanParams_;
    std::unordered_map<u32, cad::UniteParams>            uniteParams_;
    std::unordered_map<u32, parametric::ParamSolidDesc>  paramSolidDescs_;
    std::unordered_map<u32, parametric::ParamSplineDesc> paramSplineDescs_;
    std::unordered_map<u32, plants::PlantParams>         plantParams_;
    std::unordered_map<u32, StockAssetParams>            stockAssetParams_;

    std::unordered_map<u32, PlantMaterialBinding> plantMatBindings_;

    std::unordered_map<u32, MorphTag>                     morphTags_;
    std::unordered_map<u32, SplinePhysicsTag>             physicsTags_;
    struct PendingMeshSourceRestore {
        Guid128                        ownerGuid{};
        std::shared_ptr<CanonicalMesh> backup;
        bool                           isCurvature = false;
    };
    std::unordered_map<u32, std::vector<CurvatureTag>>    curvatureTags_;
    std::unordered_map<u32, QuadPatchTag>                 quadPatchTags_;
    std::vector<PendingMeshSourceRestore>                 pendingMeshSourceRestores_;
    std::unordered_map<u32, std::vector<MaterialFaceTag>> materialTags_;
    std::unordered_map<u32, std::vector<NamedSurfaceDef>> namedSurfaces_;
    std::unordered_map<u32, std::string>                  entityErrors_;
    std::unordered_map<u32, Vec3d>                        entityMeshLocalOrigin_;
    mutable std::unordered_map<u32, std::string>          lastGeneratorErrors_;
    std::unordered_map<u32, ResolvedSplineSummary>        resolvedSplineSummaries_;
    std::unordered_map<u32, BooleanEvalReport>            booleanEvalReports_;
    std::unordered_map<u32, std::vector<u8>>              opaqueObjectParams_;

    SceneDocStore                  doc_;
    AuthorDataStore                authorData_;
    FrameFieldsStore               fields_;
    SceneControlProgramStore       programs_;
    std::vector<UnknownHashRecord> unknownHashRecords_;
    std::array<u8, 4>              savedViewShadings_ = editor::view::kDefaultSavedShading;
    u8                             savedActiveViewIndex_ = 0u;
    bool                           savedSingleView_ = true;
    u8                             savedDisplayUnit_ = kMillimeters;
    u8                             savedRescaleUnit_ = kMillimeters;
    std::vector<f64>                savedHashCamera_;
    u64                            documentGeneration_ = 1;

    std::span<const CanonicalMesh> surfaceClonerMeshes_{};
    bool                           surfaceClonerMeshesExplicit_ = false;
    CloneMeshFn                    cloneMeshFn_;
    AnimationSystem animation_;
    u64             cadGeneratorRevision_   = 1;
    u64             cadStructureRevision_   = 1;
    u64             lastCadEvalGenRev_      = 0;
    u64             lastCadEvalStructRev_   = 0;
    u64             lastCadEvalTransformRev_= 0;
    bool            interactiveTransformActive_ = false;
    struct CadConsumer { u32 owner; CadChange change; };
    std::unordered_multimap<u32, CadConsumer> profileUsers_;
    std::unordered_set<u32> pendingCadOwners_;
    std::unordered_set<u32> dirtyWhileDisabledCad_;
    u64 profileGraphRevision_ = 0, scopedCadRevision_ = 0;
    std::unordered_map<u32, SplineCageData> pendingSweepPreviews_;
    u64 sweepPreviewHistoryRev_ = 0;
    std::unordered_set<u32> pendingAutoLodEntities_;
    std::vector<AutoLodView> lastLodViews_;
    std::array<u64, 6> lastLodRevisions_{};
    std::unordered_map<u32, u64> meshSlotRev_;
    struct ParamSolidCacheEntry {
        parametric::ParamSolidDesc desc{};
        bool                       hadMesh = false;
        u64                        matSig  = 0u;
    };
    std::unordered_map<u32, ParamSolidCacheEntry> lastParamSolidCache_;
    struct CsgOperandSig {
        u32   branchIndex      = 0u;
        u32   meshIndex        = kInvalidU32;
        u64   meshSlotRev      = 0u;
        u64   meshProvenanceId = 0u;
        u32   materialId       = kInvalidU32;
        Mat4d relWorld         = Mat4d::identity();
    };
    struct CsgEvalCacheEntry {
        u64                        paletteRev  = 0;
        u8                         kind        = 0; // 1 = Boolean, 2 = Unite
        u8                         boolOp      = 0;
        cad::UniteParams           uniteParams{};
        bool                       hadMesh     = false;
        std::vector<CsgOperandSig> operands;
    };
    std::unordered_map<u32, CsgEvalCacheEntry> lastCsgEvalCache_;

    // Scene material & texture asset library
    std::vector<MaterialRecord>                   materials_;
    Guid128                                       generatedDefaultMaterial_{};
    std::optional<MaterialShelfSelection> shelfSelection_;
    void rememberShelfSelection(HistoryEntry& history, MaterialShelfSelection before, MaterialShelfSelection after);
    std::vector<TextureAssetRecord>               textureAssets_;
    std::unordered_map<Guid128, u32, Guid128Hash> materialGuidMap_;
    std::unordered_map<Guid128, u32, Guid128Hash> assetGuidMap_;
    std::unordered_set<Guid128, Guid128Hash>      hiddenTextureCards_;
    u64                                           materialRevision_ = 1;

    // Ordered child adjacency is shared by hierarchy updates and occurrence collection.
    // Structure revisions invalidate dense slots and sibling order together.
    mutable std::vector<u32> childOffsets_;
    mutable std::vector<u32> childSlots_;
    mutable u64             childIndexRevision_ = 0;
    EntityId                frozenGroupRoot_ = EntityId::invalid();
    u64                     frozenGroupRevision_ = 0;

    // Topological depth-sorted execution order (parent depth < child depth)
    std::vector<u32> depthOrder_;
    std::vector<u32> levelOffsets_;
    bool             depthOrderDirty_      = true;
    bool             allTransformsDirty_   = true;
    bool             fullGpuUploadPending_ = true;

    std::vector<u32> dirtyTransformList_;
    std::vector<u32> hierarchyWork_;
    std::vector<u32> dirtyGpuList_;
    bool                 deltaTrackEnabled_      = false;
    std::vector<Guid128> deltaCreatedGuids_;
    std::vector<Guid128> deltaDeletedGuids_;

    std::unordered_map<Guid128, EntityId, Guid128Hash> guidMap_;
    u64 nextGuidSeed_ = 1;

    Vec3d gpuOrigin_{0.0, 0.0, 0.0};
    editor::view::FloatingOriginState floatingOrigin_{};
    static constexpr f64 kRebaseRadius = editor::view::kRebaseRadiusM; // 128 m -> <= 0.015 mm Float32 precision!

    EntityId primarySelected_ = EntityId::invalid();
    EntityId hovered_         = EntityId::invalid();
    u32      selectedCount_   = 0;
    std::vector<EntityId> selectedList_;
    u64      selectionRevision_ = 1;
    mutable std::vector<EntityId> selectedRootsCache_;
    mutable u64                   selectedRootsCacheSelRev_    = 0;
    mutable u64                   selectedRootsCacheStructRev_ = 0;
    mutable std::vector<EntityId> selectedTransformRootsCache_;
    mutable u64                   selectedTransformRootsCacheSelRev_    = 0;
    mutable u64                   selectedTransformRootsCacheStructRev_ = 0;

    ActiveSymmetryOccurrence         activeSymOcc_{};
    std::vector<EvaluatedOccurrence> lastEvaluatedOccurrences_;
    mutable std::vector<u8>          constrainedPoseCache_;
    mutable u64                      constrainedPoseStructRev_ = 0;
    mutable u64                      constrainedPoseVisRev_    = 0;
    u32                              transformParentSlot(u32 slot) const;
    void                             ensureConstrainedPoseCache() const;
    // A source's live area distribution can be borrowed by several generators.
    // Replacing an entry leaves already borrowed immutable tables valid until expansion completes.
    struct SurfaceCdfCacheEntry {
        u64 geometry = 0;
        f64 invariants[6]{};
        std::shared_ptr<const std::vector<f64>> areas;
        bool used = false;
    };
    mutable std::unordered_map<u32, SurfaceCdfCacheEntry> surfaceCdfCache_;
    std::vector<i32>                 siblingOrders_;
    i32                              nextSiblingOrder_      = 16;
    i32                              firstSiblingOrder_     = 0;
    // Conservative across Undo, Redo and deletion. All keys ever assigned
    // are multiples of this power of two, including restored snapshots.
    i32                              orderSpacing_          = 16;
    bool validReplicaGraph(std::span<const EntityId> roots, EntityId parent,
                           std::optional<EntityId> replacement = std::nullopt,
                           const EntityCreateDesc* pending = nullptr) const;
    struct HierarchyFrames;
    std::vector<SceneFrame> queryWorldTransforms(std::span<const EntityId> owners) const;
    bool projectHierarchy(editor::HierarchyOp op, std::span<const EntityId> ids, u32 destination,
                          std::vector<editor::HierarchyRow>& rows, std::vector<u32>& slots,
                          std::vector<editor::HierarchyWrite>& writes) const;
    void attachOwnerData(EntityId id, const EntityCreateDesc& desc);
    void dropOwnerData(EntityId id, bool& camera, bool& light, bool& cad);
    void publishParentFrame(u32 slot, u32 parent, const SceneFrame& local, bool deferWorld,
                            const SceneFrame* parentWorld = nullptr);
    bool installParentFrame(u32 slot, const editor::ParentEdit& edit, bool inverse, bool deferWorld = false);
    bool applyMaterialPrune(const HistoryMaterialPruneOp& op, bool isUndo);
    struct CopyPlacement;
    std::vector<EntityId> duplicatePlanned(CopyPlacement& placement, bool recordUndo,
                                          std::string* authorError, PendingDuplicate* pending);
    void noteSiblingOrder(i32 key) {
        if (key < firstSiblingOrder_) firstSiblingOrder_ = key;
        while (key & (orderSpacing_ - 1)) orderSpacing_ >>= 1;
    }
    bool                             hasCustomSiblingOrder_ = false;

    // Non-destructive Isolate Mode (never mutates kEntityVisible or Undo history!)
    editor::solo::SoloState                     solo_;

    u64 structureRevision_   = 1;
    u64 transformRevision_   = 1;
    u64 visibilityRevision_  = 1;
    u64 lightRevision_       = 1;
    u64 meshPaletteRevision_ = 1;
    u64 hostMeshMetaRevision_ = 1;
    std::vector<HostMeshMeta> hostMeshMeta_;
    std::unordered_map<u32, std::vector<u32>> hostMeshPalettes_;
    std::unordered_map<u32, Vec3d> hostMeshLocalOrigins_;
    std::vector<CanonicalMesh>* canonicalMeshesMut_ = nullptr;
    AppendMeshFn appendMeshFn_;
    struct CameraLock {
        EntityId camera = EntityId::invalid();
        u64 structure = 0, visibility = 0, animation = 0;
        bool owned = false;
    };
    mutable CameraLock cameraLock_;
    std::unordered_map<Guid128, u64, Guid128Hash> cameraNavRevisions_;
    std::unordered_set<Guid128, Guid128Hash>      livePoseOverridden_;
    std::unordered_map<Guid128, u64, Guid128Hash> manualAnimOverrideRev_;
    bool evaluatingAnimation_ = false;

    std::vector<u32> liveMeshRefCounts_;
    void adjustLiveMeshRef(u32 mi, i32 delta);
    void assignMeshIndexSlot(u32 slot, u32 newMi);
    struct HistoryMeshSlotRefs {
        struct GuidCountMap {
            std::unique_ptr<std::unordered_map<Guid128, u32, Guid128Hash>> ptr;
            GuidCountMap() = default;
            GuidCountMap(GuidCountMap&&) noexcept = default;
            GuidCountMap& operator=(GuidCountMap&&) noexcept = default;
            GuidCountMap(const GuidCountMap& o) {
                if (o.ptr) ptr = std::make_unique<std::unordered_map<Guid128, u32, Guid128Hash>>(*o.ptr);
            }
            GuidCountMap& operator=(const GuidCountMap& o) {
                if (this != &o) {
                    if (o.ptr) ptr = std::make_unique<std::unordered_map<Guid128, u32, Guid128Hash>>(*o.ptr);
                    else ptr.reset();
                }
                return *this;
            }
        };
        u32          totalEntityRefs = 0u;
        u32          customLeaseRefs = 0u;
        Guid128      singleGuid{};
        u32          singleCount = 0u;
        GuidCountMap multiGuids;
    };
    std::unordered_map<u32, HistoryMeshSlotRefs> historyMeshRefs_;
    void adjustHistoryMeshEntityRef(u32 mi, Guid128 ownerGuid, bool retain);
    void adjustHistoryMeshCustomRef(u32 mi, bool retain);
    void adjustHistoryMeshLeases(const HistoryEntry& entry, bool retain);

    editor::HistoryJournal<HistoryEntry> history_;
    HistoryBudgetConfig historyBudget_{};
    HostLeaseCallbacks  hostLeases_{};
    u64 historyBytes_      = 0u;
    u64 historyUiBytes_    = 0u;
    u64 hostReservedBytes_ = 0u;
    u64 hostExternalBytes_ = 0u;
    struct ActiveTransfer {
        bool active          = false;
        bool isUndo          = true;
        bool isRollback      = false;
        bool isRecovery      = false;
        bool isGroup         = false;
        bool orderUnchanged  = false;
        bool rollbackOk      = true;
        u64  serial          = 0u;
        u64  beforeBytes     = 0u;
        u64  beforeUiBytes   = 0u;
        u64  stagedUiBytes   = 0u;
        size_t cursor        = 0u;
        size_t appliedCount  = 0u;
        size_t recoveryIndex = 0u;
        struct StepRef { size_t entryIdx = 0u; size_t opIdx = 0u; };
        std::vector<StepRef> steps;
        struct LeaseSwap {
            size_t             entryIdx = 0u;
            size_t             opIdx    = 0u;
            HistoryHostLeaseOp original{};
            u64                newLeaseId = 0u;
        };
        std::vector<LeaseSwap>                   leaseSwaps;
        std::vector<Guid128>                     oldTextureLeases;
        std::vector<std::pair<Guid128, Mat4d>>   preservedNavCamWorlds;
        HistoryRowsOp*                           orderPtr = nullptr;
        TransferStepResult::Kind                 failKind = TransferStepResult::Kind::Conflict;
        std::string                              failError;
        void reset() {
            active = false;
            isUndo = true;
            isRollback = false;
            isRecovery = false;
            isGroup = false;
            orderUnchanged = false;
            rollbackOk = true;
            serial = beforeBytes = beforeUiBytes = stagedUiBytes = 0u;
            cursor = appliedCount = recoveryIndex = 0u;
            steps.clear();
            leaseSwaps.clear();
            oldTextureLeases.clear();
            preservedNavCamWorlds.clear();
            orderPtr = nullptr;
            failKind = TransferStepResult::Kind::Conflict;
            failError.clear();
        }
    };
    ActiveTransfer activeTransfer_{};
    struct HistoryTextureRef {
        Guid128 guid{};
        u64 references = 0;
    };
    std::vector<HistoryTextureRef> historyTextureRefs_;
    u64 historyTextureBytes_ = 0;
    HistorySelection batchSelection_;
    u64 historyEvictionRevision_ = 1;
    struct {
        u64 gesture{}, seq{}, replay{}, next{};
        size_t firstWidth{}, period{};
    } controlHistory_;
    // Keep the charged branch inaccessible until a slider either commits
    // its motion or returns exactly to its starting values.
    struct { u64 gesture{}, seq{}; } controlRedo_;
    u64 controlSampleGesture_ = 0;
    std::optional<TransformDeltaEntry> controlPreview_;
    u64 historyReplayRevision_   = 0;
    std::string lastHistoryReplayAction_;
    bool historyReplay_ = false;
    static constexpr u64    kMaxHistoryBytes = 256ull * 1024ull * 1024ull;
};

} // namespace frame

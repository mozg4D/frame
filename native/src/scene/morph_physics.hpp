#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/spline_patch.hpp"
#include <memory>

#include <array>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace frame {

// =============================================================================
// FrameMorph Tag (Polygon meshes & Spline/SplinePatch cages, 100% WASM-clean)
// =============================================================================

enum class MorphMode : u8 {
    Solve     = 0,
    Modelling = 1,
    Edit      = 2,
};

enum class MorphInterp : u8 {
    Linear = 0,
    Arc    = 1,
    Spline = 2,
};

struct MorphPose {
    std::string                               id;
    std::string                               name;
    f64                                       weight = 0.0; // Normalized 0..100 (or unbounded override)
    f64                                       minWeight = 0.0;
    f64                                       maxWeight = 1.0;
    bool                                      nativeCurves = false;
    MorphInterp                               interp = MorphInterp::Linear;
    std::vector<std::pair<u32, Vec3f>>        deltas;       // (vertexIndex, localDelta)
    std::vector<std::pair<std::string, Vec3f>> handleDeltas; // Canonical spline handle deltas ("ha:<seg>", "hb:<seg>", "fi:<v>", "fo:<v>")
    // Preserved verbatim Web FrameMorph HASH blobs (region keys, curveMeta, transformGroups)
    std::vector<u8>                           rawKeysValue;
    std::vector<u8>                           rawCurveMetaValue;
    std::vector<u8>                           rawTransformGroupsValue;
};

struct MorphEditSession {
    bool             active = false;
    bool             suspendAutoEval = false; // Prevents evaluateCadGenerators from clobbering sculpted vertices in Edit mode
    MorphMode        origMode = MorphMode::Solve;
    u32              origActivePoseIndex = 0;
    std::vector<f64> origWeights;
    f64              origCurrentFrame = 0.0;
    f64              origStartFrame = 0.0;
    f64              origEndFrame = 120.0;
    bool             origLoop = false;
};

struct MorphTag {
    bool                 enabled = true;
    bool                 isSplineDomain = false;
    MorphMode            mode = MorphMode::Modelling;
    u32                  activePoseIndex = 0; // Active pose isolated during MorphMode::Edit
    std::string          uid;                 // Canonical 32-hex tag UID for HASH round-trip
    std::string          activePoseId;        // Canonical active pose id for HASH round-trip
    std::vector<Vec3f>   restPositions;     // Rest positions for polygon mesh
    SplineCageData       restCage;          // Rest cage for spline/SplinePatch
    std::vector<MorphPose> poses;
    MorphEditSession     editSession;       // Transient Edit-mode isolation session (never saved directly to HASH)
    u64                  evalRevision = 0;

    void capturePolygonRest(const CanonicalMesh& mesh);
    void captureSplineRest(const SplineCageData& cage);
    // Modelling-mode reference adaptation: updates rest and remaps existing pose deltas across topology edits
    void adaptPolygonReference(const CanonicalMesh& newRest, std::span<const i32> oldToNewVertexMap = {});
    void adaptSplineReference(const SplineCageData& newRest);

    u32  addPoseFromPolygon(const CanonicalMesh& posedMesh, const std::string& name, MorphInterp interp = MorphInterp::Linear);
    u32  addPoseFromSpline(const SplineCageData& posedCage, const std::string& name, MorphInterp interp = MorphInterp::Linear);
    bool removePose(u32 poseIdx);
    bool renamePose(u32 poseIdx, std::string newName);
    bool reorderPose(u32 fromIdx, u32 toIdx);
    bool setPoseWeight(u32 poseIdx, f64 weightPct);
    bool setPoseWeightByName(const std::string& name, f64 weightPct);
    bool setPoseInterp(u32 poseIdx, MorphInterp interp);

    // MorphMode::Edit: writes sculpted deltas directly into poses[activePoseIndex]
    bool commitEditedPoseFromPolygon(const CanonicalMesh& sculptedMesh);
    bool commitEditedPoseFromSpline(const SplineCageData& sculptedCage);

    // MorphMode::Solve: damped least-squares solver finding optimal pose weights from dragged target vertices!
    bool solveWeightsFromTargets(std::span<const std::pair<u32, Vec3f>> targetVertPositions, f64 damping = 1e-3);

    // Evaluates weighted poses onto target mesh/cage in-place (ready for GPU upload + 0.099ms DXR BLAS Refit!)
    bool evaluatePolygon(CanonicalMesh& mesh) const;
    bool evaluateSpline(SplineCageData& cage) const;
};

// =============================================================================
// FrameSplinePhysics Tag (XPBD/Verlet Stretch + 2-Ring Bend + Colliders + 3x3 Polar Handles)
// =============================================================================

struct PhysicsCollider {
    enum class Kind : u8 { Sphere = 0, Capsule = 1 };
    Kind  kind   = Kind::Sphere;
    Vec3d a{};
    Vec3d b{};
    f64   radius = 0.2;
};

struct PhysicsMeshCollider {
    struct Tri { Vec3d a, b, c, n; };
    Vec3d            boxMin{+1e30, +1e30, +1e30};
    Vec3d            boxMax{-1e30, -1e30, -1e30};
    f64              margin = 0.015;
    std::vector<Tri> tris;
};

struct SplinePhysicsTag {
    u32                          version         = 1;
    bool                         enabled         = false;
    Vec3d                        gravity{0.0, -9.81, 0.0};
    f64                          damping         = 0.985;
    u32                          iterations      = 6;
    f64                          stretchStiff    = 0.95;
    f64                          bendStiff       = 0.35;
    f64                          followStiff     = 0.06;
    f64                          vertexMass      = 1.0;  // Default dynamic vertex mass scale (Web defaultMass)
    bool                         hasGroundY      = true;
    f64                          groundY         = 0.0;
    std::vector<f64>             vertexMasses;   // 0 = pinned/kinematic, >0 = dynamic
    std::vector<std::pair<std::string, f64>> namedMasses; // Canonical Web vertex-id -> mass overrides
    std::vector<PhysicsCollider> colliders;
    std::vector<PhysicsMeshCollider> meshColliders; // Runtime-populated transformed triangle colliders!
    std::vector<Guid128>         colliderEntityGuids; // Bound scene entities projected as dynamic mesh/sphere colliders!

    // Runtime simulation state (initialized from rest cage on first step or reset)
    bool                         initialized = false;
    u64                          simStep = 0;
    f64                          lastKinetic = 0.0;
    f64                          lastMaxDisp = 0.0;
    u32                          lastDynamicVerts = 0;
    u32                          lastPinnedVerts = 0;
    std::vector<Vec3d>           restPos;
    std::vector<Vec3d>           prevPos;
    std::vector<std::pair<Vec3d, Vec3d>> restHandles;
    struct DistConstraint { u32 a = 0, b = 0; f64 restLen = 0.0; f64 stiff = 1.0; };
    std::vector<DistConstraint>  stretchConstraints;
    std::vector<DistConstraint>  bendConstraints;

    void pinVertices(std::span<const u32> verts, bool pinned, size_t totalVerts, const SplineCageData* cage = nullptr);
    void syncNamedMasses(const SplineCageData& cage);
    void resetFromCage(const SplineCageData& cage);
    bool restoreToRest(SplineCageData& cage);
    bool step(SplineCageData& cage, f64 dtSec, const std::vector<Vec3d>* kinematicTargets = nullptr);
};

// =============================================================================
// Frame Curvature Tag (Bend / Gaussian + Live Non-Destructive Retopology)
// =============================================================================

enum class CurvatureMode : u8 {
    Bend     = 0,
    Gaussian = 1,
};

struct CurvatureTag {
    CurvatureMode    mode          = CurvatureMode::Bend;
    f64              smooth        = 0.0;  // Physical smoothing radius (scene units)
    bool             retopology    = false;
    f64              angleDeg      = 10.0; // Target angular fidelity (1..60 deg)
    f64              deviation     = 0.0;  // Max geometric deviation (scene units)
    std::vector<u32> maskedFaces;          // Optional face mask (empty = whole mesh)

    // Preserved canonical source mesh for non-destructive live retopology!
    bool             hasSourceBackup = false;
    CanonicalMesh    sourceBackup;

    bool applyLiveRetopology(CanonicalMesh& targetMesh);
    void restoreSource(CanonicalMesh& targetMesh);
};

// Non-destructive GPU Quad-to-SplinePatch shader tag (`Q` badge, single numeric `cells` attribute)
struct QuadPatchTag {
    u32 cells = 64u; // Target approximate SplinePatch cell count (6..6000)

    // Preserved canonical source mesh + cached full-res BVH + live SplineCageData (for instant C bake!)
    bool                                  hasSourceBackup = false;
    u32                                   appliedCells    = 0u;
    std::shared_ptr<CanonicalMesh>        sourceBackup;
    std::shared_ptr<cad::QuadPatchGpuBvh> cachedBvh;
    std::shared_ptr<SplineCageData>       liveCage;
};

} // namespace frame

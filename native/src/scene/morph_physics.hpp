#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/spline_patch.hpp"
#include "scene/morph_math.hpp"
#include <memory>
#include <functional>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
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

using MorphRegionFrame    = morph_math::MorphFrame;
using MorphRegionOp       = morph_math::MorphRegion;
using MorphKeyFrame       = morph_math::MorphKey;
using MorphCurveKeyMeta   = morph_math::MorphCurveKeyMeta;
using MorphCurveMetaEntry = morph_math::MorphCurveMetaEntry;
using MorphTransformGroup = morph_math::MorphTransformGroup;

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
    bool                                      hasKeysField = false; // True when pose uses region keys (including empty `keys: []`)
    std::vector<MorphKeyFrame>                keys;         // Unified frame::morph_math region keys (Arc / Spline / Linear)
    std::vector<MorphCurveMetaEntry>          curveMeta;    // Unified frame::morph_math nativeCurves metadata
    std::vector<MorphTransformGroup>          transformGroups; // Unified frame::morph_math nativeCurves warp groups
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
    using PoseIndex = std::unordered_map<std::string_view, u32>;
    PoseIndex indexPoses() const;
    bool                 enabled = true;
    bool                 isSplineDomain = false;
    MorphMode            mode = MorphMode::Modelling;
    u32                  activePoseIndex = 0; // Active pose isolated during MorphMode::Edit
    std::string          uid;                 // Canonical 32-hex tag UID for HASH round-trip
    std::string          activePoseId;        // Canonical active pose id for HASH round-trip
    std::vector<Vec3f>   restPositions;       // Rest positions for polygon mesh
    std::vector<u32>     restIndices;         // Rest triangle indices for polygon adjacency/adaptation
    std::vector<std::string>          polygonVertexIds;      // Optional stable Web polygon vertex IDs (`t.vertexIds`)
    std::vector<std::vector<u32>>     polygonLogicalAliases; // Optional logical-vertex -> split mesh shading aliases
    SplineCageData       restCage;          // Rest cage for spline/SplinePatch
    std::vector<MorphPose> poses;
    MorphEditSession     editSession;       // Transient Edit-mode isolation session (never saved directly to HASH)
    u64                  evalRevision = 0;

    morph_math::ReferenceData buildReferenceData() const;
    morph_math::MorphModel    buildMathModel(i32 isolatePoseIdx = -1, f64 isolateFraction = 1.0) const;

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
    u32 poseForTrack(std::string_view path) const;
    bool weightsRepresentable(u32 selected = kInvalidU32, f64 weight = 0.) const;
    bool setPoseWeight(u32 poseIdx, f64 weightPct);
    bool setPoseWeightByName(const std::string& name, f64 weightPct);
    bool setPoseInterp(u32 poseIdx, MorphInterp interp);

    // MorphMode::Edit: writes sculpted deltas directly into poses[activePoseIndex]
    bool commitEditedPoseFromPolygon(const CanonicalMesh& sculptedMesh);
    bool commitEditedPoseFromSpline(const SplineCageData& sculptedCage);

    // MorphMode::Solve: damped least-squares solver finding optimal pose weights from dragged target vertices!
    bool solveWeightsFromTargets(std::span<const std::pair<u32, Vec3f>> targetVertPositions, f64 damping = 1e-3);
    bool commitSolvedWeights(const morph_math::MorphModel& model, const morph_math::InverseResult& result);

    // Evaluates weighted poses onto target mesh/cage in-place (ready for GPU upload + 0.099ms DXR BLAS Refit!)
    bool evaluatePolygonPositions(std::vector<Vec3f>& positions) const;
    bool evaluatePolygon(CanonicalMesh& mesh, std::vector<u32>* splitSources = nullptr) const;
    // Update the owned mesh and keep its rest shape and poses aligned.
    bool applyPolygon(CanonicalMesh& mesh, std::vector<u32>* appended = nullptr);
    bool evaluateSpline(SplineCageData& cage) const;
};

// =============================================================================
// FrameSplinePhysics Tag (XPBD/Verlet Stretch + 2-Ring Bend + Colliders + 3x3 Polar Handles)
// =============================================================================

struct PhysicsCollider {
    enum class Kind : u8 { Sphere = 0, Capsule = 1 };
    Kind  kind   = Kind::Sphere;
    // Authoring and HASH use millimetres. Convert only at the solver boundary.
    Vec3d aMm{};
    Vec3d bMm{};
    f64   radiusMm = 200.;
};

struct BoundPhysicsSphere {
    Vec3d center; // Evaluated local solver coordinates, in metres.
    f64 radius;
};

struct PhysicsMeshCollider {
    struct Tri { Vec3d a, b, c, n; };
    Vec3d            boxMin{+1e30, +1e30, +1e30};
    Vec3d            boxMax{-1e30, -1e30, -1e30};
    f64              margin = 0.015;
    std::vector<Tri> tris;
};

struct PhysicsProgress {
    std::function<bool()> keepGoing;
    bool cancelled = false;
    bool stationary = true;
    bool poll() {
        if (!cancelled && keepGoing && !keepGoing()) cancelled = true;
        return !cancelled;
    }
};

struct SplinePhysicsTag {
    static constexpr f64 maxCoordinateMm = std::numeric_limits<f32>::max();
    static bool validMass(f64 mass) {
        return mass == 0.0 || (mass > 0.0 && std::isfinite(mass) && std::isfinite(1.0 / mass));
    }
    static bool validSubsteps(f64 steps) {
        return steps >= 1 && steps <= UINT32_MAX && std::floor(steps) == steps;
    }

    u32                          version         = 1;
    bool                         enabled         = true;
    Vec3d                        gravity{0.0, -9.81, 0.0};
    f64                          damping         = 0.04; // Fraction of velocity lost in one frame, as in HASH and frameAI.
    u32                          iterations      = 4;
    f64                          stretchStiff    = 0.90;
    f64                          bendStiff       = 0.25;
    f64                          followStiff     = 0.0;
    f64                          vertexMass      = 0.0;  // Mass of vertices without an override. Zero pins them.
    bool                         hasGroundY      = false;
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
    std::vector<Vec3d>           vel;
    std::vector<std::pair<Vec3d, Vec3d>> restHandles;
    std::vector<u32>             adjOffsets;
    std::vector<u32>             adjData;
    std::vector<std::array<i32, 2>> starPairs;
    struct DistConstraint { u32 a = 0, b = 0; f64 restLen = 0.0; f64 stiff = 1.0; };
    std::vector<DistConstraint>  stretchConstraints;
    std::vector<DistConstraint>  bendConstraints;

    void pinVertices(std::span<const u32> verts, bool pinned, size_t totalVerts, const SplineCageData* cage = nullptr);
    void syncNamedMasses(const SplineCageData& cage);
    void resetFromCage(const SplineCageData& cage);
    bool restoreToRest(SplineCageData& cage);
    bool step(SplineCageData& cage, f64 dtSec, const std::vector<Vec3d>* kinematicTargets = nullptr,
              std::span<const BoundPhysicsSphere> spheres = {}, PhysicsProgress* progress = nullptr);
};

// Shared PWA + Native XPBD Substep Integrator & Best-Area Star Polar SO(3) Handle Transport
struct XpbdStepInputs {
    u32             vCount = 0;
    u32             eCount = 0;
    u32             bendCount = 0;
    u32             substeps = 4;
    f64             dt = 1.0 / 60.0;
    f64             gravity[3]{0.0, -9.81, 0.0};
    f64             damping = 0.04;
    f64             stiffness = 0.90;
    f64             bendStiffness = 0.25;
    f64             followStiffness = 0.0;
    bool            hasGroundY = false;
    f64             groundY = 0.0;
    f64*            pos = nullptr;            // [vCount * 3] in/out
    f64*            prevPos = nullptr;        // [vCount * 3] in/out
    f64*            vel = nullptr;            // [vCount * 3] in/out
    const f64*      restPos = nullptr;        // [vCount * 3]
    const f64*      targetPos = nullptr;      // [vCount * 3]
    const f64*      invMass = nullptr;        // [vCount]
    const i32*      edges = nullptr;          // [eCount * 2]
    const f64*      restEdgeLen = nullptr;    // [eCount]
    const f64*      restHandles = nullptr;    // [eCount * 6]
    const i32*      bendPairs = nullptr;      // [bendCount * 2]
    const f64*      bendRestLen = nullptr;    // [bendCount]
    const u32*      adjOffsets = nullptr;     // [vCount + 1]
    const u32*      adjData = nullptr;        // [adjOffsets[vCount]]
    const i32*      starPairs = nullptr;      // [vCount * 2] (-1 if none)
    const f64*      packedColliders = nullptr;// [colliderCount * 8]: (kind, ax, ay, az, bx, by, bz, radius)
    u32             colliderCount = 0;
    const PhysicsMeshCollider* meshColliders = nullptr;
    u32             meshColliderCount = 0;
    f64*            outHandlesF64 = nullptr;  // optional [eCount * 6] f64 handles
    f32*            outPosF32 = nullptr;      // optional [vCount * 3] f32 positions
    f32*            outHandlesF32 = nullptr;  // optional [eCount * 6] f32 handles
    f64*            outKineticEnergy = nullptr;
    f64*            outMaxDisplacement = nullptr;
    PhysicsProgress* progress = nullptr;
    // Zero solves one entire frame. A negative batch defers handle transport.
    i32             batch = 0;
};

enum class XpbdStatus : u32 { Invalid, Done, Stationary, Pending };
XpbdStatus stepSplineXpbdAndHandles(const XpbdStepInputs& in);

// =============================================================================
// Frame Curvature Tag (Bend / Gaussian + Live Non-Destructive Retopology)
// =============================================================================

enum class CurvatureMode : u8 {
    Bend     = 0,
    Gaussian = 1,
};

struct CurvatureTag {
    static bool validAngle(f64 degrees) { return degrees > 0 && degrees <= 180; }
    static bool validDistance(f64 value, f64 scale = 1) {
        return value == 0 || (value > 0 && value * scale > 0 && std::isfinite(value * scale));
    }

    CurvatureMode    mode          = CurvatureMode::Bend;
    f64              smooth        = 0.0;  // Physical smoothing radius (scene units)
    bool             retopology    = false;
    f64              angleDeg      = 10.0; // Target angular fidelity in degrees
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
    u32 cells = 64u; // Target approximate SplinePatch cell count

    // Preserved canonical source mesh + cached full-res BVH + live SplineCageData (for instant C bake!)
    bool                                  hasSourceBackup = false;
    u32                                   appliedCells    = 0u;
    std::shared_ptr<CanonicalMesh>        sourceBackup;
    std::shared_ptr<cad::QuadPatchGpuBvh> cachedBvh;
    std::shared_ptr<SplineCageData>       liveCage;

    void resetSource(std::shared_ptr<CanonicalMesh> mesh) {
        sourceBackup = std::move(mesh);
        hasSourceBackup = true;
        appliedCells = 0;
        cachedBvh.reset();
        liveCage.reset();
    }
};

} // namespace frame

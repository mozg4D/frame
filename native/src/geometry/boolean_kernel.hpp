#pragma once

#include "core/job_system.hpp"
#include "core/types.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace frame::cad::boolean_kernel {

enum class Op : u8 {
    Union = 0,
    Difference = 1,
    Intersection = 2,
};

struct RawPart {
    const f32* positions = nullptr;
    u32 vertexCount = 0;
    const u32* indices = nullptr;
    u32 indexCount = 0;
    const u32* faceMaterials = nullptr; // optional, length == indexCount / 3
    std::array<f64, 16> matrix{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    bool hasMatrix = false;
};

struct FlatRawMesh {
    std::vector<f32> positions;
    std::vector<u32> indices;
    std::vector<u32> faceMaterials;
};

struct PreparedStats {
    u32 inputVertices = 0;
    u32 inputTriangles = 0;
    u32 weldedVertices = 0;
    u32 keptTriangles = 0;
    u32 droppedDegenerate = 0;
    u32 droppedDuplicate = 0;
    u32 boundaryEdges = 0;
    u32 nonManifoldEdges = 0;
    u32 windingRepairs = 0;
    u32 windingConflicts = 0;
    u32 shellNestingAmbiguous = 0;
    u32 quality = 0;
    u32 refinedFrom = 0;
    f64 timingTotalMs = 0.0;
};

struct RayNode {
    f64 min[3]{};
    f64 max[3]{};
    u32 start = 0;
    u32 end = 0;
    i32 left = -1;
    i32 right = -1;
};

struct RayTree {
    std::vector<u32> ids;
    std::vector<RayNode> nodes;
};

struct PreparedMesh {
    std::vector<f64> pos;           // 3 * V
    std::vector<u32> triV;          // 3 * F
    std::vector<u32> triE;          // 3 * F
    std::vector<u32> triFace;       // F (identity 0..F-1)
    std::vector<u32> faceMaterial;  // F (unbounded uint32 material IDs)
    std::vector<u32> sourceFaces;   // F (authored source triangle indices)
    u32 faceCount = 0;
    u32 edgeCount = 0;
    PreparedStats stats{};
    mutable bool hasRayTree = false;
    mutable RayTree rayTree{};

    u32 vertexCount() const { return static_cast<u32>(pos.size() / 3u); }
    u32 triCount() const { return faceCount; }
};

struct FaceTopo {
    std::vector<i32> adj; // 3 * faceCount, -1 if no neighbor
    const std::vector<u32>* triV = nullptr;
    u32 off = 0;
};

struct PairFrame {
    f64 mid[3]{};
    f64 half[3]{};
};

struct GridBoxesResult {
    PairFrame frame{};
    std::vector<u32> boxesA;
    std::vector<u32> boxesB;
    std::vector<u32> activeA;
    std::vector<u32> activeB;
};

struct GpuFilterInput {
    PairFrame frame{};
    const u32* maskA = nullptr;
    u32 maskAWords = 0;
    const u32* maskB = nullptr;
    u32 maskBWords = 0;
    const std::vector<u32>* activeA = nullptr;
    const std::vector<u32>* activeB = nullptr;
    u32 readbackBytes = 0;
    f64 filterMs = 0.0;
};

struct FloatCheckResult {
    bool ok = false;
    u32 boundaryEdges = 0;
    u32 nonManifoldEdges = 0;
    u32 orientationWarnings = 0;
    u32 weldedVertices = 0;
    u32 droppedDegenerate = 0;
    u32 droppedDuplicate = 0;
    u32 conformedEdges = 0;
    f64 tolerance = 0.0;
    bool topologyValid = false;
    bool fastPath = false;
    bool hasInheritedDefects = false;
    u32 inheritedDefects = 0;
    u32 newDefectCount = 0;
    std::vector<u32> repeatCorners;
};

struct BooleanReport {
    bool usedGpuFilter = false;
    u32 gpuInputTriangles = 0;
    u32 gpuCandidateTriangles = 0;
    u32 gpuReadbackBytes = 0;
    f64 gpuFilterMs = 0.0;

    u32 crossingSeamVertices = 0;
    bool topologyValid = false;
    bool ambiguous = false;
    bool disjointBounds = false;
    bool empty = false;
    bool transferTrusted = false;
    bool trusted = false;
    bool watertight = false;

    u32 grid = 0;
    i32 pairClass = -1;
    i32 rasterMode = -1;
    bool p32 = false;
    u32 uniquePairs = 0;
    u32 aabbPairs = 0;
    u32 facePairs = 0;
    u32 exactPairs = 0;
    u32 segmentHits = 0;
    u32 coplanarPairs = 0;
    u32 coplanarSuppressed = 0;
    u32 cutFaces = 0;
    u32 bandPieces = 0;
    u32 classifierQueries = 0;
    u32 twoSidedPieces = 0;

    PreparedStats preflightA{};
    PreparedStats preflightB{};
    u32 preparationWorkers = 1;
    f64 preflightMs = 0.0;
    f64 patchCacheMs = 0.0;
    f64 discoveryMs = 0.0;
    f64 backendMs = 0.0;
    f64 totalMs = 0.0;
    f64 canonicalizeMs = 0.0;
    f64 classifyMs = 0.0;
    f64 splitMs = 0.0;
    f64 bandGraphMs = 0.0;
    f64 assemblyMs = 0.0;
    f64 postprocessMs = 0.0;
    f64 displayEdgeMs = 0.0;

    u32 orientationWarnings = 0;
    u32 inheritedDefects = 0;
    u32 newDefectCount = 0;
    bool expectsClosed = true;
    bool hasLocalOrigin = false;
    std::array<f64, 3> localOrigin{0.0, 0.0, 0.0};
    FloatCheckResult postTransfer{};
};

struct BooleanResult {
    bool ok = false;
    i32 rc = 2; // 0 = non-empty valid, 1 = empty valid, 2 = ambiguous
    std::string error;
    std::vector<f32> positions;
    std::vector<u32> indices;
    std::vector<u32> faceMaterials;
    std::vector<i32> triangleSources; // +(srcA+1) or -(srcB+1)
    std::vector<f32> seamPositions;
    std::vector<u32> seamIndices;
    std::vector<u32> displayEdges;
    bool hasLocalOrigin = false;
    std::array<f64, 3> localOrigin{0.0, 0.0, 0.0};
    BooleanReport report{};
};

// --- Core building blocks (also directly unit-testable from C++ and WASM) ---

bool partsBoundsOverlap(std::span<const RawPart> parts);
FlatRawMesh nativeOperandParts(std::span<const RawPart> parts);
FlatRawMesh resolveOperandParts(std::span<const RawPart> parts);

bool prepareMeshFlat(const f32* positions, u32 vertexCount,
                     const u32* indices, u32 indexCount,
                     const u32* faceMaterials,
                     PreparedMesh& out,
                     bool profile = false);

bool prepareMeshFlatD(const f64* positions, u32 vertexCount,
                      const u32* indices, u32 indexCount,
                      const u32* faceMaterials,
                      PreparedMesh& out,
                      bool profile = false);

std::vector<u8> serializePreparedMesh(const PreparedMesh& m);
bool deserializePreparedMesh(std::span<const u8> bytes, PreparedMesh& out);

FaceTopo buildFaceTopo(const PreparedMesh& m, u32 off = 0);
i32 edgeNeighbor(const FaceTopo& topo, u32 a, u32 b, u32 face);

RayTree& ensureRayTree(const PreparedMesh& m);
std::vector<std::pair<u32, u32>> queryRayLeaves(const PreparedMesh& m,
                                                f64 ox, f64 oy, f64 oz,
                                                f64 dx, f64 dy, f64 dz);
int rayVote(const PreparedMesh& m, f64 ox, f64 oy, f64 oz, f64 dx, f64 dy, f64 dz);

struct PslgResult {
    bool ok = false;
    std::vector<std::array<u32, 3>> tris;
};

PslgResult triangulatePSLGCore(std::span<const f64> xyInterleaved,
                               std::span<const u32> outer,
                               std::span<const u32> segPairs);

bool booleanFloatMeshCheck(std::span<const f32> positions,
                           std::span<const u32> indices,
                           bool expectsClosed,
                           FloatCheckResult& out);

std::vector<u32> booleanDisplayEdges(std::span<const f32> positions,
                                     std::span<const u32> indices,
                                     std::span<const f32> cagePoints,
                                     std::span<const u32> cageLines,
                                     std::span<const f32> seamPositions,
                                     std::span<const u32> seamIndices,
                                     const std::vector<u32>* repeatCorners = nullptr);

// --- Full 3D CSG Boolean Pipeline ---

GridBoxesResult computeBooleanGridBoxes(const PreparedMesh& A, const PreparedMesh& B);

struct EvaluateSession {
    PreparedMesh A;
    PreparedMesh B;
    Op op = Op::Difference;
    u32 preparationWorkers = 1;
    f64 preflightWallMs = 0.0;
    bool refinedA = false;
    bool refinedB = false;
    bool emptyEarlyReturn = false;
    bool disjointEarlyReturn = false;
    GridBoxesResult gridBoxes{};
    bool hasGridBoxes = false;
    bool hasLocalOrigin = false;
    std::array<f64, 3> localOrigin{0.0, 0.0, 0.0};
};

// Stage 1: Resolve multi-part operands, refine sparse operands, prepare A & B
// (optionally reusing pre-prepared operand blobs from helper/coordinator workers
// or running A & B in parallel via JobSystem on Native).
bool beginBooleanSession(Op op,
                         std::span<const RawPart> partsA,
                         std::span<const RawPart> partsB,
                         std::span<const u8> prepreparedA,
                         std::span<const u8> prepreparedB,
                         bool remotePreparedUsed,
                         bool wantGpuFilter,
                         EvaluateSession& session,
                         std::string& outError,
                         JobSystem* jobs = nullptr);

// Stage 2: Execute discovery, coplanar resolution, canonicalization/splitting,
// classification, Float32 validation/cleanup, and exact Isoparms display edges.
BooleanResult finishBooleanSession(EvaluateSession& session,
                                   const GpuFilterInput* gpuFilter,
                                   std::span<const f32> cagePoints,
                                   std::span<const u32> cageLines,
                                   std::span<const f64> cagePointsF64 = {});

// Convenience one-shot evaluation (used by Native Frame.exe & direct callers).
BooleanResult evaluateBoolean3D(Op op,
                                std::span<const RawPart> partsA,
                                std::span<const RawPart> partsB,
                                std::span<const f32> cagePoints = {},
                                std::span<const u32> cageLines = {},
                                JobSystem* jobs = nullptr);

// --- 2D Planar Spline Boolean ---

struct PlanarCurve {
    std::array<std::array<f64, 2>, 4> cp{};
    u32 path = 0;
    u32 piece = 0;
    f64 angle = 10.0;
    bool soft = false;
};

struct PlanarEdgeSpan {
    u32 curve = 0;
    f64 t0 = 0.0;
    f64 t1 = 1.0;
};

struct PlanarCurveSource {
    std::vector<PlanarCurve> curves;
    std::array<std::vector<std::vector<PlanarEdgeSpan>>, 2> edges;
};

struct PlanarCurveFragment {
    std::array<std::array<f64, 2>, 4> cp{};
    u32 curve = 0;
    f64 t0 = 0.0;
    f64 t1 = 1.0;
    f64 angle = 10.0;
    bool soft = false;
};

struct PlanarBooleanResult {
    bool ok = false;
    std::string error;
    std::vector<std::vector<std::array<f64, 2>>> contours;
    std::vector<std::vector<PlanarCurveFragment>> curveContours;
    bool hasCurveSource = false;
    u32 coincidentPairs = 0;
    u32 addedSamples = 0;
    f64 alignMs = 0.0;
    u32 inputEdges = 0;
    u32 pairTests = 0;
    u32 intersections = 0;
    u32 testedSegments = 0;
    u32 outputEdges = 0;
    u32 outputContours = 0;
    f64 tolerance = 0.0;
    f64 wallMs = 0.0;
    u32 editableSegments = 0;
    u32 refinedJunctions = 0;
    f64 maxJunctionResidual = 0.0;
};

PlanarBooleanResult evaluatePlanarBoolean(
    const std::vector<std::vector<std::array<f64, 2>>>& contoursA,
    const std::vector<std::vector<std::array<f64, 2>>>& contoursB,
    Op op,
    const PlanarCurveSource* curveSource = nullptr);

} // namespace frame::cad::boolean_kernel

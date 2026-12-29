#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/patch_lod.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace frame::fast_patch {

constexpr u32 kFastRmfSteps = 16u;

inline constexpr std::array<f64, 5> kPentVx = {
    0.0,
    0.9510565162951535,
    0.5877852522924731,
    -0.5877852522924731,
    -0.9510565162951535,
};
inline constexpr std::array<f64, 5> kPentVy = {
    -1.0,
    -0.30901699437494745,
    0.8090169943749473,
    0.8090169943749475,
    -0.30901699437494734,
};

enum class FastPatchMode : u8 {
    Cad = 0,
    Organic = 1,
};

enum class FastPatchGridKind : u8 {
    None = 0,
    Other = 1,
    Lathe = 2,
};

struct FastPatchLoopRef {
    u32 edge = 0u;
    bool reversed = false;
};

struct FastPatchCellInput {
    std::vector<std::vector<FastPatchLoopRef>> loops;
    FastPatchGridKind grid = FastPatchGridKind::None;
    bool planar = false;
    std::string edgeKey;
};

struct FastPatchSequenceInput {
    bool closed = false;
    std::vector<u32> segments;
};

struct FastPatchEdgeInput {
    std::string id;
    u32 a = 0u;
    u32 b = 0u;
    Vec3d ha{};
    Vec3d hb{};
    u32 sequenceIndex = kInvalidU32;
    bool hasApproxAngle = false;
    f64 approxAngle = 0.0;
};

struct FastPatchCageInput {
    f64 approxAngle = 10.0;
    std::vector<Vec3d> vertices;
    std::vector<FastPatchEdgeInput> edges;
    std::vector<FastPatchSequenceInput> sequences;
    std::vector<FastPatchCellInput> fills;
};

struct FastPatchReuseInput {
    std::vector<u32> dirtyEdges;
    std::vector<u32> dirtyCells;
    std::vector<u32> oldEdgeSubdivs;
    std::vector<u32> oldEdgeVertOffset;
    u32 oldKnotCount = 0u;
    std::vector<f64> oldParameters;
    std::vector<u32> oldHardEdges;
    std::vector<u32> incidenceStarts;
    std::vector<u32> incidenceCells;
};

struct FastPatchCompileOptions {
    FastPatchMode mode = FastPatchMode::Cad;
    u32 subdiv = 0u;
    f64 lodScale = 1.0;
    bool hasPatchUv = false;
    patch_lod::Resources available{.host = 0};
    // Indexed by fill index; empty vector means fall back to key or default.
    std::vector<std::vector<Vec2d>> patchUvByIndex;
    // Optional key lookup entries (key = sorted unique edge IDs joined with '|').
    std::vector<std::pair<std::string, std::vector<Vec2d>>> patchUvByKey;
    bool hasRingEdges = false;
    std::vector<u32> ringEdges;
    bool cacheParameters = false;
    bool rewriteBoundaryKnotTasks = true;
    bool writeAllFlatCapTasks = false;
    bool computeBoundaryPositions = false;
    bool computeWirePack = true;
    bool computeHardEdges = true;
    const FastPatchReuseInput* reuse = nullptr;
    bool captureSubdivKey = false;
};

struct FastPatchWirePackResult {
    u32 uniqueEdges = 0u;
    u32 triCount = 0u;
    std::vector<u32> lines;
    std::vector<u32> triWireFlags;
    std::vector<u32> wireMasks;
    std::vector<u32> lineStream;
    // Flat triples: (lineEdgeIdx, cageEdgeIdx, subEdgeIdx).
    std::vector<u32> cageSubEdges;
};

struct FastPatchTopologyResult {
    FastPatchMode mode = FastPatchMode::Cad;
    u32 subdiv = 1u;
    u32 rawSubdiv = 0u;
    f64 lodScale = 1.0;
    u32 maxEdgeSubdiv = 1u;
    bool closed = false;
    u32 vertexCount = 0u;
    u32 boundaryVertCount = 0u;
    u32 triangleCount = 0u;
    u32 aliasCount = 0u;
    u32 gpuCellCount = 0u;
    u32 uniqueEdges = 0u;
    f64 avgPatchSize = 10.0;
    u32 knotCount = 0u;
    bool hasIncidence = false;

    u32 baseEdgeCount = 0u;
    // Virtual edge endpoints appended after baseEdgeCount (pairs of vertex indices).
    std::vector<u32> virtualEdgeEndpoints;
    std::vector<u32> edgeEndpoints;
    std::vector<u32> edgeSubdivs;
    std::vector<u32> edgeVertOffset;
    std::vector<u32> cageEdgePairs;
    std::vector<u32> cageEdgeRefs;
    std::vector<u32> patchHardEdges;

    std::vector<u32> cellDefs;
    std::vector<u8> cellCodes; // Optional per-fill CAD key, see FastPatchSubdivKeyData.
    // Indexed by GPU cell index -> original fill index.
    std::vector<u32> cellToFill;
    std::vector<u32> aliasTasks;
    std::vector<f64> parameters;

    std::vector<u32> incidenceStarts;
    std::vector<u32> incidenceCells;
    std::vector<u32> jobOffsets;

    std::vector<u32> indices;
    std::vector<u32> renderIndices;
    std::vector<u32> lines;
    std::vector<u32> wireMasks;
    std::vector<u32> triWireFlags;
    std::vector<u32> lineStream;
    std::vector<u32> cageSubEdges;

    // Flat pairs per original fill: [firstTri, triCount] and [firstVert, vertCount].
    std::vector<u32> faceRanges;
    std::vector<u32> cellRanges;
    // 2 floats per render index (3 * triCount * 2) when hasPatchUv is true.
    std::vector<f32> uv;

    // Optional exact canonical positions for boundary vertices [0 .. boundaryVertCount)
    // when computeBoundaryPositions is true.
    std::vector<Vec3d> boundaryPositions;
};

struct FastPatchSubdivKeyData {
    std::vector<u32> edgeSubdivs;
    // Per fill: 255 = 'C' (flat cap), 0 = '0', else twist minimum 1..180.
    std::vector<u8> cellCodes;
    // Only present when a previous layout matches all boundary rows.
    std::vector<f64> parameters;
    std::vector<u32> patchHardEdges;
};

FastPatchWirePackResult packFastPatchWire(const u32* indicesPtr,
                                          u32 triCount,
                                          const u32* cageEdgePairsPtr,
                                          const u32* cageEdgeRefsPtr,
                                          u32 cagePairCount);

bool computeFastPatchHardEdges(const FastPatchCageInput& cage,
                               const u32* edgeSubdivs,
                               u32 edgeCount,
                               const u32* edgeEndpoints,
                               const u32* edgeVertOffset,
                               const FastPatchReuseInput* reuse,
                               std::vector<u32>& outPairs,
                               std::string* outError = nullptr,
                               std::span<const f64> interior = {});

bool computeFastPatchSubdivKeyData(const FastPatchCageInput& cage,
                                   bool hasPatchUv,
                                   FastPatchSubdivKeyData& outData,
                                   std::string* outError = nullptr,
                                   const FastPatchReuseInput* prior = nullptr);

bool compileFastPatchTopology(const FastPatchCageInput& cage,
                              const FastPatchCompileOptions& options,
                              FastPatchTopologyResult& outResult,
                              std::string* outError = nullptr);

struct PlanarTriangulationStats {
    u32 preservedCollinearSamples = 0u;
    u32 boundaryChordSplits = 0u;
};

struct EdgeArcSample {
    f64 t = 0.0;
    f64 bezierT = 0.0;
    Vec3d position{};
    Vec3d exactTangent{};
};

// Direct 2D Earcut triangulation over interleaved [x0, y0, x1, y1, ...] coordinates.
std::vector<u32> earcut2D(const std::vector<f64>& coords, const std::vector<u32>& holeIndices);

// Shared planar even-odd Earcut triangulation (dominant-axis projection, collinear sample
// pruning, zero-area ear drop, unmatched chord re-split, and area/manifold validation).
// Pushes 3 vertex IDs per triangle (from loopVertexIds) into outTriangleIndices.
bool triangulatePlanarLoops3D(const std::vector<std::vector<Vec3d>>& loopPositions,
                              const std::vector<std::vector<u32>>& loopVertexIds,
                              std::vector<u32>& outTriangleIndices,
                              std::string* outError = nullptr,
                              PlanarTriangulationStats* outStats = nullptr,
                              std::vector<Vec2d>* outFlatUv = nullptr);

// Return an offset in the same unit as the Float64 control bounds.
bool controlOrigin(Vec3d lo, Vec3d hi, Vec3d& offset, f64 unitsPerMm = 1.0);

// The first four arrays are the bounded uniform lists consumed by WebGPU.
// DX12 compacts the same cell list into existing RMF/Organic inputs.
struct IncidentJobs {
    static constexpr u32 capacity = 256;
    static constexpr u32 groupSize = 128;

    u32 edgeCount = 0, vertexCount = 0, cellCount = 0, rangeCount = 0, aliasCount = 0;
    u32 edges[capacity], vertices[capacity * 2], cells[capacity], ranges[capacity * 4];

    bool addEdge(u32 edge, u32 a, u32 b);
    bool addCell(u32 cell, u32 firstAlias, u32 firstCorner, u32 endAlias, u32 endCorner);
    bool partial(u32 totalCells) const {
        return edgeCount && cellCount && cellCount < totalCells && rangeCount && aliasCount;
    }
};

// The returned span borrows scratch or the shared two endpoints.
[[nodiscard]] std::span<const f64> cadEdgeKnots(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 angle,
                                                u32 count, std::vector<f64>& scratch);
struct CadEdgeSampler {
    Vec3d cp[4];
    CadEdgeSampler(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb);
    EdgeArcSample sample(f64 t, bool planarRing = false) const;
};
void cadEdgeSamples(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 angle, u32 count, std::vector<EdgeArcSample>& out);
void cadEdgeSamples(const FastPatchCageInput& cage, u32 eid, u32 count, std::vector<EdgeArcSample>& out);
void organicEdgeSamples(const Vec3d& p0, const Vec3d& p3, const Vec3d& ha, const Vec3d& hb, u32 n, std::vector<EdgeArcSample>& out);

} // namespace frame::fast_patch

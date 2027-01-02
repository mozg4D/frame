#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/patch_lod.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/planar_triangulation.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace frame::spline_sampling { class AdaptiveBatch; }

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

struct FastPatchCellInput {
    std::vector<std::vector<SplineCellEdgeRef>> loops;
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

    // Translate a typed cage once while its authored indices are still available.
    void readControls(const SplineCageData& cage, f64 scale, bool keepIds);
    void addCell(std::vector<std::vector<SplineCellEdgeRef>> loops, u8 gridKind, bool planar);
};

// Positions use millimetres in both GPU pipelines. The topology supplies
// endpoint IDs, including virtual edges with no authored handles.
struct PatchControls {
    std::span<const Vec3d> vertices;
    std::span<const u32> endpoints;
    std::span<const FastPatchEdgeInput> edges;
    std::span<const Vec3d> handles;
    std::span<const u32> vertexIds; // Compact edits in sorted global order.
    bool organic = false;
    std::span<const f64> edgeAngles{}; // Dynamic CAD controls without a settled plan.
    size_t edgeRows() const {
        return endpoints.size() / 2 * (organic ? (2u + kFastRmfSteps / 4) : 2u);
    }
};

struct ControlBounds {
    Vec3d min, max, origin;
    bool shifted() const { return origin.x != 0 || origin.y != 0 || origin.z != 0; }
};

inline Vec4f packControl(Vec3d p, u32 id = 0) {
    return {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), std::bit_cast<f32>(id)};
}

bool packControls(const PatchControls& input, std::span<Vec4f> positions, std::span<Vec4f> edges,
                  ControlBounds* bounds = nullptr, bool chooseOrigin = false);

struct FastPatchReuseInput {
    std::span<const u32> dirtyEdges;
    std::span<const u32> dirtyCells;
    std::span<const u32> oldEdgeSubdivs;
    std::span<const u32> oldEdgeVertOffset;
    u32 oldKnotCount = 0u;
    // FPP1 parameter rows may be only four-byte aligned.
    std::vector<f64> oldParameters;
    // Borrowed from the settled plan. Pairs are lexicographically sorted.
    std::span<const u32> oldHardEdges;
    std::span<const u32> incidenceStarts;
    std::span<const u32> incidenceCells;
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
    bool refinedBoundary = false;

    u32 baseEdgeCount = 0u;
    // One pair per edge, with virtual edges following authored ones.
    std::vector<u32> edgeEndpoints;
    std::vector<u32> edgeSubdivs;
    std::vector<u32> edgeVertOffset;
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
    std::vector<u8> triEdgeFlags; // Compact DX12 mask. WebGPU stores the same bits in wireMasks.
    std::vector<u32> lineStream;
    std::vector<u32> cageSubEdges; // (cage edge, span) in draw order.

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

bool computeFastPatchHardEdges(const FastPatchCageInput& cage,
                               const u32* edgeSubdivs,
                               u32 edgeCount,
                               const u32* edgeEndpoints,
                               const u32* edgeVertOffset,
                               const FastPatchReuseInput* reuse,
                               std::vector<u32>& outPairs,
                               std::string* outError = nullptr,
                               std::span<const f64> interior = {},
                               bool* unchanged = nullptr,
                               std::span<const u32> knotStarts = {});

bool computeFastPatchSubdivKeyData(const FastPatchCageInput& cage,
                                   bool hasPatchUv,
                                   FastPatchSubdivKeyData& outData,
                                   std::string* outError = nullptr,
                                   const FastPatchReuseInput* prior = nullptr);

bool compileFastPatchTopology(const FastPatchCageInput& cage,
                              const FastPatchCompileOptions& options,
                              FastPatchTopologyResult& outResult,
                              std::string* outError = nullptr);

struct CapContact {
    planar::Crossing chords;
    planar::Projection projection{};
};

// An edge has one subdivision count across all incident cells and hosts.
// Locate a rejected chord only on demand, in the flattened sweep order.
struct CadRefinement {
    struct Chord {
        std::array<Vec3d, 4> controls;
        u32 edge, count;
        f64 lo, hi;
    };
    std::vector<u32> counts;
    bool pending = false;

    u32 count(u32 edge) const { return edge < counts.size() ? counts[edge] : 0; }
    bool separate(Chord a, Chord b, planar::Projection projection);

    template<class Loops, class Samples, class Control>
    bool request(const CapContact& hit, const Loops& loops, Samples samples, Control control) {
        const auto find = [&](u32 index, Chord& c) {
            for (const auto& ring : loops) for (const auto& ref : ring) {
                const auto& row = samples(ref.edge);
                if (row.size() < 2) return false;
                const u32 n = static_cast<u32>(row.size() - 1);
                if (index < n) {
                    const u32 i = ref.reversed ? n - 1 - index : index;
                    c.edge = ref.edge;
                    c.count = n;
                    c.lo = row[i].t;
                    c.hi = row[i + 1].t;
                    control(c.edge, c.controls);
                    return c.lo < c.hi;
                }
                index -= n;
            }
            return false;
        };
        Chord a, b;
        return find(hit.chords.first, a) && find(hit.chords.second, b) && separate(a, b, hit.projection);
    }
};

struct PlanarTriangulationStats {
    CapContact contact;
    u32 preservedCollinearSamples = 0u;
    u32 boundaryChordSplits = 0u;
};

struct EdgeArcSample {
    f64 t = 0.0;
    f64 bezierT = 0.0;
    Vec3d position{};
};

// Project the outer contour and interior holes onto the dominant plane.
// Pushes 3 vertex IDs per triangle (from loopVertexIds) into outTriangleIndices.
bool triangulatePlanarLoops3D(const std::vector<std::vector<Vec3d>>& loopPositions,
                              const std::vector<std::vector<u32>>& loopVertexIds,
                              std::vector<u32>& outTriangleIndices,
                              std::string* outError = nullptr,
                              PlanarTriangulationStats* outStats = nullptr);

// Return an offset in the same unit as the Float64 control bounds.
bool controlOrigin(Vec3d lo, Vec3d hi, Vec3d& offset, f64 unitsPerMm = 1.0);
bool controlOrigin(const SplineCageData& cage, Vec3d& offset, SplineCageData::Bounds* display,
                   f64 unitsPerMm, bool cad = true);
Vec3d controlOrigin(const FastPatchCageInput& cage, bool cad = true);

// Both hosts process each control and cell once in authored order.
// Only the WebGPU binding needs to expand the cells into dispatch ranges.
struct IncidentJobs {
    struct Cell { u32 id, firstAlias, aliases, firstCorner, corners; };
    static constexpr u32 groupSize = 128;

    std::vector<u32> edges, vertices;
    std::vector<Cell> cells;
    u32 aliasCount = 0;
    u64 rangeCount = 0;

    // Borrowed until the next incident plan on this thread.
    static IncidentJobs& begin();
    bool addEdge(u32 edge, u32 a, u32 b);
    bool addCell(u32 cell, u32 firstAlias, u32 firstCorner, u32 endAlias, u32 endCorner);
    bool partial(u32 totalCells);
    void writeRanges(u32* out) const;
};

// The returned span borrows scratch or the shared two endpoints.
[[nodiscard]] std::span<const f64> cadEdgeKnots(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 angle,
                                                u32 count, std::vector<f64>& scratch,
                                                spline_sampling::AdaptiveBatch& batch);
struct CadEdgeSampler {
    Vec3d cp[4];
    CadEdgeSampler(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb);
    EdgeArcSample sample(f64 t, bool planarRing = false) const;
};
void cadEdgeSamples(Vec3d a, Vec3d b, Vec3d ha, Vec3d hb, f64 angle, u32 count, std::vector<EdgeArcSample>& out);
void organicEdgeSamples(const Vec3d& p0, const Vec3d& p3, const Vec3d& ha, const Vec3d& hb, u32 n, std::vector<EdgeArcSample>& out);

} // namespace frame::fast_patch

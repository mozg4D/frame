#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <string>
#include <vector>

namespace frame {

// Retain only incidence and evaluator rows, never polygon data. A weak
// reference from the published summary expires on eviction or replacement.
struct RmfRibbonLayout {
    u32 boundaryVertCount = 0, aliasCount = 0, baseEdgeCount = 0, gpuCellCount = 0;
    std::vector<u32> incidenceStarts, incidenceCells, jobOffsets, edgeSubdivs, edgeVertOffset;
    std::vector<u32> cellDefs, aliasTasks;

    size_t bytes() const {
        return sizeof(*this) + sizeof(u32) * (incidenceStarts.capacity() + incidenceCells.capacity() +
            jobOffsets.capacity() + edgeSubdivs.capacity() + edgeVertOffset.capacity() +
            cellDefs.capacity() + aliasTasks.capacity());
    }
};

// Pure-data CPU-built topology plan consumed directly by GPU Compute RMF-Ribbon shaders
// (`shaders/shared/spline_rmf_ribbon.slang`: csPrepEdges -> csPrepCells -> csEvalAliases).
// Matches index.html commit 47481f3 (`#frame-fast-patch-wgsl`) data layout 1:1.
struct RmfRibbonPlan {
    SplinePatchMode mode            = SplinePatchMode::Cad;
    u32             effectiveSubdiv = 6;
    f32             lodScale        = 1.0f;

    // Pass 1 (csPrepEdges) / csOrganicEval inputs
    std::vector<Vec4f> cageVerts; // xyz = vertex pos, w = 0
    std::vector<Vec4f> cageEdges; // 2 * edgeCount: [2e] = (ha.xyz, asfloat(aIdx)), [2e+1] = (hb.xyz, asfloat(bIdx))

    // Pass 2 (csPrepCells) / csOrganicEval inputs
    // 2 * cellCount uint4s: [2c] = (sides, flags, ePack0, ePack1), [2c+1] = (ePack2, ePack3, ePack4, 0)
    // For sides == 6 (flat cap): [2c] = (6, flags, ePackA, ePackB), [2c+1] = (ePackC, t0_u16, t1_u16, t2_u16)
    std::vector<u32> cellDefs; // 8 * cellCount u32s

    // Pass 3 (csEvalAliases) / csOrganicEval inputs
    // 4 * aliasCount u32s, followed by optional angular knot tables: (ci | writePosBit, aliasIdx, asuint(u), asuint(v))
    std::vector<u32>   aliasTasks;
    std::vector<Vec2f> aliasUvs;       // 1 per alias
    std::vector<u32>   aliasEdgeFlags; // 1 per alias (cage boundary hints)

    // Mesh topology referencing alias vertices directly (3 * triCount)
    std::vector<u32> indices;
    std::vector<u32> patchHardEdges;
    std::vector<u32> triCellIds;   // Original cage cell index per triangle (cell selection & K.faces masks!)
    std::vector<u8>  triEdgeFlags; // Exact per-triangle 3-bit cage seam mask (bit0=bc, bit1=ca, bit2=ab — ZERO false diagonals!)
    // Optional exact canonical positions for boundary aliases on collinearly merged straight sides (watertight Boolean/stitch)
    std::vector<std::pair<u32, Vec3f>> exactBoundaryPosOverrides;

    u32  edgeCount     = 0;
    u32  cellCount     = 0;
    u32  aliasCount    = 0;
    u32  triCount      = 0;
    bool hasAuthoredUv = false;
};

// Compiles a SplineCageData (2..5-sided curved cells + flat caps with optional holes) into an RmfRibbonPlan
// supporting SYNC-009 Dual-Mode GPU SplinePatch:
// - CAD mode: adaptive per-edge integral tangent turn + normal-twist refinement + planar mismatched-quad flat caps +
//   progressive 2:1 concentric-ring quad transitions + 1-row narrow strip preservation.
// - Organic mode: uniform Subdivision checked against the full plan footprint for 1-pass Ferguson/Farin/Charrot-Gregory csOrganicEval.
bool buildRmfRibbonPlan(const SplineCageData& cage,
                        const SplinePatchOptions& options,
                        RmfRibbonPlan& outPlan,
                        std::string* outError = nullptr, RmfRibbonLayout* retain = nullptr);


// The scene owns preparation. Only the ordered upload and readback touch
// the DX12 device. Drag layout rows share the compiled plan until upload.
struct RmfRibbonWork {
    RmfRibbonPlan plan;
    RmfRibbonLayout layout;
    std::weak_ptr<const RmfRibbonLayout>* destination = nullptr;

    bool prepare(const SplineCageData& cage, SplinePatchOptions options, std::string* error = nullptr) {
        options.coordScale = 1000.;
        destination = options.lodScale == 1.f ? options.outLayout : nullptr;
        return buildRmfRibbonPlan(cage, options, plan, error, destination ? &layout : nullptr);
    }
};

// The compact task names an authored cell and a global shading vertex.
// The preview metadata starts with one u32 boundary row index per alias.
// Interior aliases use zero. Exact positions follow the padded index rows.
struct RmfRibbonDrag {
    static constexpr u32 lookupRows(u32 count) { return count / 4u + (count % 4u != 0u); }
    struct Edge { u32 source, a, b, start, count; bool changed; };
    struct Range { u32 first, count; };
    RmfRibbonPlan plan;
    std::vector<Range> ranges;
    std::vector<Vec4f> boundary;
    std::vector<u32> vertices;
    std::vector<Edge> edges;
    std::vector<Vec3d> points;
    Mat4d relative = Mat4d::identity();
    Vec3d origin{};
    u32 aliasLimit = 0;
    u32 sourceVertices = 0, sourceEdges = 0;
    u32 changedEdges = 0;
    bool ready = false;

    bool begin(const SplineCageData& before, std::span<const u32> affected,
               const Mat4d& toPatch, const SplinePatchOptions& options,
               const CanonicalMesh& mesh, const RmfRibbonLayout* layout = nullptr);
    bool update(const SplineCageData& current);
};

} // namespace frame

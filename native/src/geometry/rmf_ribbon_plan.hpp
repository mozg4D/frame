#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <array>
#include <string>
#include <vector>

namespace frame {

// Pure-data CPU-built topology plan consumed directly by GPU Compute RMF-Ribbon shaders
// (`shaders/shared/spline_rmf_ribbon.slang`: csPrepEdges -> csPrepCells -> csEvalAliases).
// Matches index.html commit 47481f3 (`#frame-fast-patch-wgsl`) data layout 1:1.
struct RmfRibbonPlan {
    // Pass 1 (csPrepEdges) inputs
    std::vector<Vec4f> cageVerts; // xyz = vertex pos, w = 0
    std::vector<Vec4f> cageEdges; // 2 * edgeCount: [2e] = (ha.xyz, asfloat(aIdx)), [2e+1] = (hb.xyz, asfloat(bIdx))

    // Pass 2 (csPrepCells) inputs
    // 2 * cellCount uint4s: [2c] = (sides, flags, ePack0, ePack1), [2c+1] = (ePack2, ePack3, ePack4, 0)
    // For sides == 6 (flat cap): [2c] = (6, flags, ePackA, ePackB), [2c+1] = (ePackC, t0_u16, t1_u16, t2_u16)
    std::vector<u32> cellDefs; // 8 * cellCount u32s

    // Pass 3 (csEvalAliases) inputs
    // 4 * aliasCount u32s: (ci | writePosBit, aliasIdx, asuint(u), asuint(v))
    std::vector<u32>   aliasTasks;
    std::vector<Vec2f> aliasUvs;       // 1 per alias
    std::vector<u32>   aliasEdgeFlags; // 1 per alias (cage boundary hints)

    // Mesh topology referencing alias vertices directly (3 * triCount)
    std::vector<u32> indices;

    u32 edgeCount  = 0;
    u32 cellCount  = 0;
    u32 aliasCount = 0;
    u32 triCount   = 0;
};

// Compiles a SplineCageData (2..5-sided curved cells + 6+-sided flat caps) into an RmfRibbonPlan
// with per-edge subdivision (straight edges = 1, curved edges = options.subdiv) matching SYNC-006.
bool buildRmfRibbonPlan(const SplineCageData& cage,
                        const SplinePatchOptions& options,
                        RmfRibbonPlan& outPlan,
                        std::string* outError = nullptr);

} // namespace frame

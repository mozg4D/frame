#pragma once

#include "core/job_system.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/spline_patch.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace frame::cad {

struct QuadSplinePatchParams {
    static constexpr u32 minCells = 6; // The coarsest proxy has twelve triangles.
    static bool inputFits(u64 vertexCount, u64 indexCount, u64 reservedBytes = 0);
    static bool validTarget(f64 n) {
        return n >= minCells && n <= UINT32_MAX && n == std::trunc(n);
    }
    static QuadSplinePatchParams forMesh(const CanonicalMesh& mesh, u32 cells) {
        return {cells, static_cast<f32>(std::clamp(mesh.creaseAngleDeg, 5.0, 175.0)), true,
                cells <= 200 ? 6u : cells <= 800 ? 5u : cells <= 2500 ? 4u : 3u};
    }

    u32  targetCells    = 64;    // Approximate. An existing coarser proxy needs no reduction.
    f32  creaseAngleDeg = 40.0f; // Hard crease dihedral threshold (degrees)
    bool organicMode    = true;  // Organic (smooth Gregory/Ferguson) vs CAD mode
    u32  subdiv         = 6;     // Default evaluation subdivision for the resulting SplinePatch
};

struct QuadSplinePatchStats {
    u32 inputTris     = 0;
    u32 proxyTris     = 0;
    u32 outVerts      = 0;
    u32 outSegments   = 0;
    u32 outCells      = 0;
    f32 meanFitError  = 0.0f; // Mean point-to-surface error in mesh local units
    f64 elapsedMs     = 0.0;
};

// ============================================================================
// Shared 16-Byte-Aligned GPU Storage Buffer Structs (C++ / Slang DX12 / WGSL WebGPU)
// ============================================================================
struct alignas(16) GpuBvhNode {
    f32 bminX, bminY, bminZ;
    u32 first; // child0 index if count == 0, else first triangle index in GpuBvhTri[]
    f32 bmaxX, bmaxY, bmaxZ;
    u32 count; // 0 = internal node, >0 = leaf triangle count
};
static_assert(sizeof(GpuBvhNode) == 32);

struct alignas(16) GpuBvhTri {
    f32 ax, ay, az, nx;
    f32 bx, by, bz, ny;
    f32 cx, cy, cz, nz;
};
static_assert(sizeof(GpuBvhTri) == 48);

struct QuadPatchGpuBvh {
    u64   generationId = 0ull; // Monotonic ID stamped on build (prevents pointer-reuse ABA cache collisions)
    Vec3d normCenter{0.0, 0.0, 0.0};
    f64   normScale = 1.0;
    u32   origTris  = 0u;
    std::vector<GpuBvhNode> nodes;
    std::vector<GpuBvhTri>  tris;
};

struct alignas(16) GpuQuadVertTopo {
    u32 adjStart;
    u32 adjCount;
    u32 diagStart;
    u32 diagCount;
};
static_assert(sizeof(GpuQuadVertTopo) == 16);

struct alignas(16) GpuQuadVertHard {
    u32 hardNb0;
    u32 hardNb1;
    u32 lockType; // 0=smooth interior, 1=1D crease slider, 2=0D pinned corner
    u32 incStart;
};
static_assert(sizeof(GpuQuadVertHard) == 16);

struct alignas(16) GpuQuadSeg {
    u32 a;
    u32 b;
    u32 isHard;
    u32 pad;
};
static_assert(sizeof(GpuQuadSeg) == 16);

struct QuadPatchGpuTopo {
    Vec3d normCenter{0.0, 0.0, 0.0};
    f64   normScale          = 1.0;
    u32   inputTris          = 0u;
    u32   proxyTris          = 0u;
    u32   relaxIters         = 6u;
    bool  ultraCoarseSmooth  = false;

    // Per-vertex GPU inputs (in unit-normalized space)
    std::vector<Vec4f>           posScale;  // (x, y, z, localEdgeScale)
    std::vector<Vec4f>           nrmLock;   // (nx, ny, nz, f32(lockType))
    std::vector<Vec4f>           origPos;   // (ox, oy, oz, 0)
    std::vector<GpuQuadVertTopo> vertTopo;
    std::vector<GpuQuadVertHard> vertHard;
    std::vector<u32>             vertIncCount;
    std::vector<u32>             adjData;
    std::vector<u32>             diagData;
    std::vector<u32>             incSegData;   // packed pairs: (segIdx << 1) | isStart

    // Per-segment GPU inputs
    std::vector<GpuQuadSeg>      segs;

    // Face loops for SplineCageData assembly (exact CCW indices into segs[])
    struct FaceEdgeRef {
        u32  segIdx = 0u;
        bool rev    = false;
    };
    std::vector<std::vector<FaceEdgeRef>> faceLoops;
};

// Callback allowing DX12/WebGPU compute shaders to execute relaxation + cubic Bezier fitting on GPU.
// Inputs: bvh + topo. Outputs: relaxedPos (Vec4f[QV]) and segHandles (Vec4f[2*numSegs]: ha, hb).
using QuadPatchGpuSolveFn = std::function<bool(const QuadPatchGpuBvh& bvh,
                                               const QuadPatchGpuTopo& topo,
                                               std::vector<Vec4f>& outRelaxedPos,
                                               std::vector<Vec4f>& outSegHandles)>;

// Stage 1A: Build unit-normalized flat GPU BVH over ALL original triangles (cacheable per mesh revision!)
bool buildQuadPatchGpuBvh(const CanonicalMesh& input, QuadPatchGpuBvh& outBvh, std::string* outError = nullptr);

// Stage 1B: Build curvature-adaptive pure-quad topology + GPU adjacency buffers using a prebuilt BVH
bool buildQuadPatchGpuTopo(const CanonicalMesh& input,
                           const QuadPatchGpuBvh& bvh,
                           const QuadSplinePatchParams& params,
                           QuadPatchGpuTopo& outTopo,
                           JobSystem* jobs = nullptr,
                           std::string* outError = nullptr);

// Stage 2 (CPU fallback matching the exact WGSL/Slang GPU compute shaders)
void solveQuadPatchCpu(const QuadPatchGpuBvh& bvh,
                       const QuadPatchGpuTopo& topo,
                       JobSystem* jobs,
                       std::vector<Vec4f>& outRelaxedPos,
                       std::vector<Vec4f>& outSegHandles);

// Stage 3: Assemble & denormalize canonical native Frame SplineCageData (SPL1) from GPU/CPU solved buffers
bool assembleQuadSplinePatch(const QuadPatchGpuTopo& topo,
                             const std::vector<Vec4f>& solvedPos,
                             const std::vector<Vec4f>& solvedHandles,
                             SplineCageData& outCage);

// End-to-end helper (uses optional GPU compute solver callback when available, otherwise multithreaded CPU fallback)
bool convertMeshToQuadSplinePatch(const CanonicalMesh& input,
                                  const QuadSplinePatchParams& params,
                                  SplineCageData& outCage,
                                  JobSystem* jobs = nullptr,
                                  QuadSplinePatchStats* outStats = nullptr,
                                  std::string* outError = nullptr,
                                  const QuadPatchGpuSolveFn& gpuSolver = nullptr,
                                  const QuadPatchGpuBvh* cachedBvh = nullptr);

} // namespace frame::cad

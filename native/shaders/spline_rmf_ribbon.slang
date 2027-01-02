#include "common.slang"
#include "shared/frame_fast_patch_core.slang"

// Unified GPU RMF-Ribbon & Organic SplinePatch Compute Pipeline (DX12 SM 6.6 Bindless wrapper).
// All evaluation algorithms live in shared/frame_fast_patch_core.slang (single source with WebGPU):
//   Pass 1: csPrepEdges   -> 16-step Bishop/RMF frame + arc-length tables (FP_EDGE_STRIDE = 21)
//   Pass 2: csPrepCells   -> Cross-field + translation/ruled/tri/digon/pent packets (FP_CELL_STRIDE = 36)
//   Pass 3: csEvalAliases -> Direct VRAM GpuVertex[] output (pos + Oct16 normal + UV + edgeFlags)
//   Organic: csOrganicEval -> Single-pass Chiyokura-Kimura Gregory evaluator -> GpuVertex[]

struct RmfPush {
    uint cageVertsSrv;    // StructuredBuffer<float4>
    uint cageEdgesSrv;    // StructuredBuffer<float4>
    uint edgeTablesBuf;   // UAV (Pass 1) or SRV (Pass 2/3) of float4
    uint cellDefsSrv;     // StructuredBuffer<uint4>
    uint cellPacketsBuf;  // UAV (Pass 2) or SRV (Pass 3) of float4
    uint aliasTasksSrv;   // StructuredBuffer<uint4>
    uint aliasMetaSrv;    // Full UV/flags or preview boundary lookup followed by exact positions
    uint outVerticesUav;  // RWStructuredBuffer<GpuVertex>
    uint edgeCount;
    uint cellCount;
    uint aliasCount;
    float posScale;       // Unit scale (e.g. 0.001 for mm -> meters, or 1.0)
    uint previewBase;     // 0xffffffff for a complete, sequential evaluation
};
ConstantBuffer<RmfPush> gPush : register(b0);

inline void writeAlias(uint i, uint4 task, float3 pos, float3 norm) {
    StructuredBuffer<uint4> aliasMeta = ResourceDescriptorHeap[gPush.aliasMetaSrv];
    RWStructuredBuffer<GpuVertex> outVerts = ResourceDescriptorHeap[gPush.outVerticesUav];
    if (gPush.previewBase != 0xffffffffu) {
        // Each alias has one writer. Keep UVs, edge markers and selection weights.
        uint dst = gPush.previewBase + task.y;
        uint boundary = aliasMeta[i >> 2u][i & 3u];
        if (boundary != 0u) pos = asfloat(aliasMeta[boundary].xyz);
        outVerts[dst].pos = pos * gPush.posScale;
        outVerts[dst].octNormal = framePackOctNormal16(norm);
        return;
    }
    float4 meta = asfloat(aliasMeta[i]);
    GpuVertex gv;
    gv.pos       = pos * gPush.posScale;
    gv.octNormal = framePackOctNormal16(norm);
    gv.uv        = meta.xy;
    gv.edgeFlags = asuint(meta.z);
    gv.pad       = 0u;
    outVerts[i] = gv;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csPrepEdges(uint3 dtid : SV_DispatchThreadID) {
    uint ei = dtid.x + dtid.y * (65535u * 64u);
    if (ei >= gPush.edgeCount) return;

    StructuredBuffer<float4>   cageVerts  = ResourceDescriptorHeap[gPush.cageVertsSrv];
    StructuredBuffer<float4>   cageEdges  = ResourceDescriptorHeap[gPush.cageEdgesSrv];
    RWStructuredBuffer<float4> edgeTables = ResourceDescriptorHeap[gPush.edgeTablesBuf];
    fpCorePrepEdge(cageVerts, cageEdges, edgeTables, ei);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csPrepCells(uint3 dtid : SV_DispatchThreadID) {
    uint ci = dtid.x + dtid.y * (65535u * 64u);
    if (ci >= gPush.cellCount) return;

    StructuredBuffer<float4>   edgeTables  = ResourceDescriptorHeap[gPush.edgeTablesBuf];
    StructuredBuffer<uint4>    cellDefs    = ResourceDescriptorHeap[gPush.cellDefsSrv];
    RWStructuredBuffer<float4> cellPackets = ResourceDescriptorHeap[gPush.cellPacketsBuf];
    fpCorePrepCell(edgeTables, cellDefs, cellPackets, ci);
}

[shader("compute")]
[numthreads(128, 1, 1)]
void csEvalAliases(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x + dtid.y * (65535u * 128u);
    if (i >= gPush.aliasCount) return;

    StructuredBuffer<float4> edgeTables  = ResourceDescriptorHeap[gPush.edgeTablesBuf];
    StructuredBuffer<uint4>  cellDefs    = ResourceDescriptorHeap[gPush.cellDefsSrv];
    StructuredBuffer<float4> cellPackets = ResourceDescriptorHeap[gPush.cellPacketsBuf];
    StructuredBuffer<uint4>  aliasTasks  = ResourceDescriptorHeap[gPush.aliasTasksSrv];

    uint4 task = aliasTasks[i];
    uint  ci   = gPush.previewBase == 0xffffffffu ? (task.x & 0x7fffffffu) : task.x;
    FpSurfSample s = fpCoreEvalCadAliasWithNormal(edgeTables, cellDefs, cellPackets, aliasTasks, gPush.aliasCount, ci, task);
    writeAlias(i, task, s.pos, s.norm);
}

[shader("compute")]
[numthreads(128, 1, 1)]
void csOrganicEval(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x + dtid.y * (65535u * 128u);
    if (i >= gPush.aliasCount) return;

    StructuredBuffer<float4> cageVerts  = ResourceDescriptorHeap[gPush.cageVertsSrv];
    StructuredBuffer<float4> cageEdges  = ResourceDescriptorHeap[gPush.cageEdgesSrv];
    StructuredBuffer<uint4>  cellDefs   = ResourceDescriptorHeap[gPush.cellDefsSrv];
    StructuredBuffer<uint4>  aliasTasks = ResourceDescriptorHeap[gPush.aliasTasksSrv];

    uint4 task = aliasTasks[i];
    uint  ci   = gPush.previewBase == 0xffffffffu ? (task.x & 0x7fffffffu) : task.x;
    FpSurfSample s = fpCoreEvalOrganicAlias(cageVerts, cageEdges, cellDefs, gPush.edgeCount, ci, task, true);
    writeAlias(i, task, s.pos, s.norm);
}

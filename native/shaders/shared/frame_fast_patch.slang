// Single-source WebGPU FastPatch CAD + Organic + Incident-Normals compute module.
// Delegates all RMF-Ribbon and Organic Gregory math to shared/frame_fast_patch_core.slang
// and octahedral 16-bit normal packing to shared/frame_pbr.slang.
// Compiled per-entry to #frame-fast-patch-wgsl via tools/sync-slang-wgsl.mjs.

#include "shared/frame_pbr.slang"
#include "shared/frame_fast_patch_core.slang"

// =============================================================================
// ENTRY 1: prepEdges — Canonical 16-step RMF frames & arc-length tables
// Bindings (group 0):
//   0: cageVerts  (read,  array<vec4f>)
//   1: cageEdges  (read,  array<vec4f>)
//   2: edgeTables (rw,    array<vec4f>)
//   3: edgeParams (read,  array<u32> = [edgeCount, vertCount, pad0, jobCount, jobs...])
// =============================================================================

[shader("compute")]
[numthreads(64, 1, 1)]
void prepEdges(uint3 gid : SV_DispatchThreadID,
               [[vk::binding(0, 0)]] StructuredBuffer<float4>   cageVerts,
               [[vk::binding(1, 0)]] StructuredBuffer<float4>   cageEdges,
               [[vk::binding(2, 0)]] RWStructuredBuffer<float4> edgeTables,
               [[vk::binding(3, 0)]] StructuredBuffer<uint>     edgeParams) {
    uint3 groups = WorkgroupCount();
    uint ei = gid.x + gid.y * groups.x * 64u;
    uint edgeCount = edgeParams[0];
    uint jobCount  = edgeParams[3];
    if (jobCount != 0u) {
        if (ei >= jobCount) return;
        ei = edgeParams[4u + ei];
    } else if (ei >= edgeCount) {
        return;
    }
    fpCorePrepEdge(cageVerts, cageEdges, edgeTables, ei);
}

// =============================================================================
// ENTRY 2: prepCells — Cross-field & patch packet preparation
// Bindings (group 0):
//   0: edgeTables  (read, array<vec4f>)
//   1: cellDefs    (read, array<vec4u>)
//   2: cellPackets (rw,   array<vec4f>)
//   3: prepParams  (read, array<u32> = [cellCount, edgeCount, vertCount, jobCount, jobs...])
// =============================================================================

[shader("compute")]
[numthreads(64, 1, 1)]
void prepCells(uint3 gid : SV_DispatchThreadID,
               [[vk::binding(0, 0)]] StructuredBuffer<float4>   edgeTables,
               [[vk::binding(1, 0)]] StructuredBuffer<uint4>    cellDefs,
               [[vk::binding(2, 0)]] RWStructuredBuffer<float4> cellPackets,
               [[vk::binding(3, 0)]] StructuredBuffer<uint>     prepParams) {
    uint3 groups = WorkgroupCount();
    uint ci = gid.x + gid.y * groups.x * 64u;
    uint cellCount = prepParams[0];
    uint jobCount  = prepParams[3];
    if (jobCount != 0u) {
        if (ci >= jobCount) return;
        ci = prepParams[4u + ci];
    } else if (ci >= cellCount) {
        return;
    }
    fpCorePrepCell(edgeTables, cellDefs, cellPackets, ci);
}

// =============================================================================
// ENTRY 3: evalAliases — CAD RMF-Ribbon vertex position evaluator
// Bindings (group 0):
//   0: edgeTables  (read, array<vec4f>)
//   1: cellDefs    (read, array<vec4u>)
//   2: cellPackets (read, array<vec4f>)
//   3: aliasTasks  (read, array<vec4u>)
//   4: positions   (rw,   array<f32>)
//   5: evalParams  (read, array<vec4u> = [vec4u(aliasCount, positionsOnly, pad1, jobCount), jobs...])
// =============================================================================

[shader("compute")]
[numthreads(128, 1, 1)]
void evalAliases(uint3 gid : SV_DispatchThreadID,
                 [[vk::binding(0, 0)]] StructuredBuffer<float4>  edgeTables,
                 [[vk::binding(1, 0)]] StructuredBuffer<uint4>   cellDefs,
                 [[vk::binding(2, 0)]] StructuredBuffer<float4>  cellPackets,
                 [[vk::binding(3, 0)]] StructuredBuffer<uint4>   aliasTasks,
                 [[vk::binding(4, 0)]] RWStructuredBuffer<float> positions,
                 [[vk::binding(5, 0)]] StructuredBuffer<uint4>   evalParams) {
    uint3 groups = WorkgroupCount();
    uint i = gid.x + gid.y * groups.x * 128u;
    uint4 hdr = evalParams[0];
    uint aliasCount = hdr.x;
    uint jobCount   = hdr.w;
    if (jobCount != 0u) {
        uint group = gid.x / 128u + gid.y * groups.x;
        if (group >= jobCount) return;
        uint4 range = evalParams[1u + group];
        if ((i % 128u) >= range.y) return;
        i = range.x + (i % 128u);
    } else if (i >= aliasCount) {
        return;
    }

    uint4 task = aliasTasks[i];
    if ((task.x & 0x80000000u) == 0u) return;
    uint ci  = task.x & 0x7fffffffu;
    uint vid = task.y;

    // Each non-corner perimeter vertex has one shared writer reading
    // its Bezier parameter from the shared knot table.
    if ((ci & 0x40000000u) != 0u) {
        uint k = task.z;
        float t = asfloat(aliasTasks[k / 4u][k % 4u]);
        float3 e[4];
        fpCoreLoadEdgePts(edgeTables, (ci & 0x3fffffffu) << 1u, e);
        float s = 1.0f - t;
        float3 p = e[0] + (3.0f * s * s * t * (e[1] - e[0])
                         + 3.0f * s * t * t * (e[2] - e[0])
                         + t * t * t * (e[3] - e[0]));
        positions[vid * 3u]      = p.x;
        positions[vid * 3u + 1u] = p.y;
        positions[vid * 3u + 2u] = p.z;
        return;
    }

    float3 pos = fpCoreEvalCadAliasPos(edgeTables, cellDefs, cellPackets, aliasTasks, aliasCount, ci, task);
    uint at = vid * 3u;
    positions[at]      = pos.x;
    positions[at + 1u] = pos.y;
    positions[at + 2u] = pos.z;
}

// =============================================================================
// ENTRY 4: organicEval — Single-pass Chiyokura-Kimura Gregory evaluator
// Bindings (group 0):
//   0: cageVerts  (read, array<vec4f>)
//   1: cageEdges  (read, array<vec4f>)
//   2: cellDefs   (read, array<vec4u>)
//   3: aliasTasks (read, array<vec4u>)
//   4: positions  (rw,   array<f32>)
//   5: normals    (rw,   array<vec2u>)
//   6: orgParams  (read, array<vec4u> = [vec4u(aliasCount, edgeCount, pad1, jobCount), jobs...])
// =============================================================================

[shader("compute")]
[numthreads(128, 1, 1)]
void organicEval(uint3 gid : SV_DispatchThreadID,
                 [[vk::binding(0, 0)]] StructuredBuffer<float4>  cageVerts,
                 [[vk::binding(1, 0)]] StructuredBuffer<float4>  cageEdges,
                 [[vk::binding(2, 0)]] StructuredBuffer<uint4>   cellDefs,
                 [[vk::binding(3, 0)]] StructuredBuffer<uint4>   aliasTasks,
                 [[vk::binding(4, 0)]] RWStructuredBuffer<float> positions,
                 [[vk::binding(5, 0)]] RWStructuredBuffer<uint2> normals,
                 [[vk::binding(6, 0)]] StructuredBuffer<uint4>   orgParams) {
    uint3 groups = WorkgroupCount();
    uint i = gid.x + gid.y * groups.x * 128u;
    uint4 hdr = orgParams[0];
    uint aliasCount = hdr.x;
    uint edgeCount  = hdr.y;
    uint jobCount   = hdr.w;
    if (jobCount != 0u) {
        uint group = gid.x / 128u + gid.y * groups.x;
        if (group >= jobCount) return;
        uint4 range = orgParams[1u + group];
        if ((i % 128u) >= range.y) return;
        i = range.x + (i % 128u);
    } else if (i >= aliasCount) {
        return;
    }

    uint4 task = aliasTasks[i];
    bool writePos = (task.x & 0x80000000u) != 0u;
    uint ci  = task.x & 0x7fffffffu;
    uint vid = task.y;

    FpSurfSample s = fpCoreEvalOrganicAlias(cageVerts, cageEdges, cellDefs, edgeCount, ci, task, writePos);
    if (writePos) {
        uint at = vid * 3u;
        positions[at]      = s.pos.x;
        positions[at + 1u] = s.pos.y;
        positions[at + 2u] = s.pos.z;
    }
    normals[i] = uint2(vid, framePackOctNormal16(s.norm));
}

// =============================================================================
// ENTRY 5: incidentNormals — Sparse drag normal refresh over existing fans
// Bindings (group 0):
//   0: pos     (read, array<f32>)
//   1: indices (read, array<u32>)
//   2: heads   (read, array<u32>)
//   3: links   (read, array<u32>)
//   4: aliases (read, array<u32>)
//   5: normals (rw,   array<vec2u>)
//   6: work    (read, array<vec4u> = [header, ranges...])
//   7: info    (read, array<vec4f>)
// =============================================================================

inline float3 fpIncidentPoint(StructuredBuffer<float> pos, StructuredBuffer<uint> indices, uint c) {
    uint i = indices[c] * 3u;
    return float3(pos[i], pos[i + 1u], pos[i + 2u]);
}

inline bool fpIncidentDirty(StructuredBuffer<uint4> work, uint c) {
    uint lo = 0u;
    uint hi = work[0].w;
    while (lo < hi) {
        uint mid = lo + ((hi - lo) >> 1u);
        uint4 r = work[1u + mid];
        if (c < r.z) {
            hi = mid;
        } else if (c - r.z >= r.w) {
            lo = mid + 1u;
        } else {
            return true;
        }
    }
    return false;
}

[shader("compute")]
[numthreads(128, 1, 1)]
void incidentNormals(uint3 id : SV_GroupID,
                     uint lane : SV_GroupIndex,
                     [[vk::binding(0, 0)]] StructuredBuffer<float>   pos,
                     [[vk::binding(1, 0)]] StructuredBuffer<uint>    indices,
                     [[vk::binding(2, 0)]] StructuredBuffer<uint>    heads,
                     [[vk::binding(3, 0)]] StructuredBuffer<uint>    links,
                     [[vk::binding(4, 0)]] StructuredBuffer<uint>    aliases,
                     [[vk::binding(5, 0)]] RWStructuredBuffer<uint2> normals,
                     [[vk::binding(6, 0)]] StructuredBuffer<uint4>   work,
                     [[vk::binding(7, 0)]] StructuredBuffer<float4>  info) {
    uint3 dims = WorkgroupCount();
    uint group = id.x + id.y * dims.x;
    if (group >= work[0].w) return;
    uint4 r = work[1u + group];
    if (lane >= r.w) return;
    uint c    = r.z + lane;
    uint v    = indices[c];
    uint slot = aliases[c];
    float s   = exp2(floor(log2(max(info[0].w, 1e-30f))));
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    uint it = heads[v];
    while (it != 0u) {
        uint j = it - 1u;
        if (aliases[j] == slot) {
            // Exactly one dirty corner writes each shading alias.
            if (j < c && fpIncidentDirty(work, j)) return;
            uint b = (j / 3u) * 3u;
            float3 a = fpIncidentPoint(pos, indices, b);
            sum += cross((fpIncidentPoint(pos, indices, b + 1u) - a) * s,
                         (fpIncidentPoint(pos, indices, b + 2u) - a) * s);
        }
        it = links[j];
    }
    // Scale by max component before octahedral encoding so arbitrarily small nonzero cross sums stay exact.
    float m = max(abs(sum.x), max(abs(sum.y), abs(sum.z)));
    float3 unit = (m > 0.0f) ? (sum / m) : float3(0.0f, 0.0f, 0.0f);
    normals[slot] = uint2(v, framePackOctNormal16(unit));
}

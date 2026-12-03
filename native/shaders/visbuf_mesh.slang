#include "common.slang"

// Direct Mesh Shader (MS + PS, ZERO Amplification Shader overhead!)
// Reads wave-compacted surviving DrawMeshlets[] directly, emits 64 verts + 64 tris,
// and uses hardware SV_CullPrimitive for closed-solid backface culling (det-aware for Symmetry!)
// plus exact screen-space sub-pixel & frustum primitive culling in one single PSO.

struct VisMeshPush {
    uint drawMeshletsSrv;
    uint countersSrv;
    uint passIndex;
    uint pad;
};
ConstantBuffer<VisMeshPush> gPush : register(b0);

struct VisVertexOut {
    float4 pos : SV_Position;
};

struct VisPrimOut {
    nointerpolation uint2 visId : VISID;
    bool                  cull  : SV_CullPrimitive;
};

groupshared float4 sClipPos[64];

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void msMeshletEmit(uint gtid : SV_GroupThreadID,
                   uint3 gid : SV_GroupID,
                   OutputVertices<VisVertexOut, 64> outVerts,
                   OutputIndices<uint3, 64> outTris,
                   OutputPrimitives<VisPrimOut, 64> outPrims) {
    ByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersSrv];
    uint drawCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
    uint totalDraw  = min(counters.Load(drawCntOff), gFrame.counts.y);
    uint itemIdx    = gid.y * kMeshDispatchDimX + gid.x;
    bool validItem  = (itemIdx < totalDraw);

    StructuredBuffer<DrawMeshlet>     drawList     = ResourceDescriptorHeap[gPush.drawMeshletsSrv];
    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    DrawMeshlet     dm   = validItem ? drawList[itemIdx] : drawList[0];
    GpuInstanceData inst = instances[dm.instanceIdx];
    GpuMeshDesc     mesh = meshes[inst.meshIndex];
    GpuMeshlet      ml   = meshlets[mesh.meshletBase + dm.localMeshlet];

    uint vCount = validItem ? ml.vertexCount   : 0u;
    uint tCount = validItem ? ml.triangleCount : 0u;
    SetMeshOutputCounts(vCount, tCount);

    if (gtid < vCount) {
        uint vLocal   = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + gtid];
        GpuVertex gv  = vertices[mesh.vertexBase + vLocal];
        float3 posGpu = transformPointGpuOrigin(inst, gv.pos);
        float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;
        float4 clip   = mul(gFrame.viewProjCameraRel, float4(posRel, 1.0f));

        VisVertexOut vo;
        vo.pos = clip;
        outVerts[gtid] = vo;
        sClipPos[gtid] = clip;
    }

    GroupMemoryBarrierWithGroupSync();

    if (gtid < tCount) {
        uint packed = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + gtid];
        uint i0 = packed & 0xFFu;
        uint i1 = (packed >> 8u) & 0xFFu;
        uint i2 = (packed >> 16u) & 0xFFu;
        outTris[gtid] = uint3(i0, i1, i2);

        float4 c0 = sClipPos[i0];
        float4 c1 = sClipPos[i1];
        float4 c2 = sClipPos[i2];

        bool cull = false;
        // Completely behind eye plane
        if (c0.w <= 0.0f && c1.w <= 0.0f && c2.w <= 0.0f) {
            cull = true;
        } else if (c0.w > 0.0f && c1.w > 0.0f && c2.w > 0.0f) {
            float2 p0 = c0.xy / c0.w;
            float2 p1 = c1.xy / c1.w;
            float2 p2 = c2.xy / c2.w;

            // Frustum XY bounds reject
            float2 mn = min(min(p0, p1), p2);
            float2 mx = max(max(p0, p1), p2);
            if (mx.x < -1.0f || mn.x > 1.0f || mx.y < -1.0f || mn.y > 1.0f) {
                cull = true;
            } else {
                // Closed-solid backface culling (automatically flips sign for negative-determinant Symmetry mirrors!)
                if ((mesh.lod1CountAndFlags & kMeshClosedSolidFlag) != 0u) {
                    float3 col0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
                    float3 col1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
                    float3 col2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
                    float  detSign = (dot(col0, cross(col1, col2)) < 0.0f) ? -1.0f : 1.0f;
                    // In NDC (+X right, +Y up), CCW outward triangle has positive 2D cross product
                    float area2 = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x);
                    if (area2 * detSign <= 0.0f) {
                        cull = true;
                    }
                }

                // Exact sub-pixel empty-coverage reject (culls micro-triangles whose AABB misses all pixel centers!)
                if (!cull) {
                    float2 s0 = (float2(p0.x, -p0.y) * 0.5f + 0.5f) * gFrame.viewportSize.xy;
                    float2 s1 = (float2(p1.x, -p1.y) * 0.5f + 0.5f) * gFrame.viewportSize.xy;
                    float2 s2 = (float2(p2.x, -p2.y) * 0.5f + 0.5f) * gFrame.viewportSize.xy;
                    float2 sMin = min(min(s0, s1), s2);
                    float2 sMax = max(max(s0, s1), s2);
                    if (any(floor(sMin - 0.5f) == floor(sMax - 0.5f))) {
                        cull = true;
                    }
                }
            }
        }

        VisPrimOut po;
        po.visId = uint2(dm.instanceIdx + 1u, (dm.localMeshlet << 8u) | (gtid & 0xFFu));
        po.cull  = cull;
        outPrims[gtid] = po;
    }
}

struct VisPrimPsIn {
    nointerpolation uint2 visId : VISID;
};

[shader("pixel")]
uint2 psVisBuf(VisVertexOut pin, VisPrimPsIn primIn) : SV_Target0 {
    return primIn.visId;
}

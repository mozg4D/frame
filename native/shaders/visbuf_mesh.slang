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
    nointerpolation uint2 visId    : VISID;
    nointerpolation uint  alphaMat : ALPHAMAT;
    bool                  cull     : SV_CullPrimitive;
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
        uint i0 = packed & kTriIdxMask;
        uint i1 = (packed >> 8u) & kTriIdxMask;
        uint i2 = (packed >> 16u) & kTriIdxMask;
        outTris[gtid] = uint3(i0, i1, i2);

        float4 c0 = sClipPos[i0];
        float4 c1 = sClipPos[i1];
        float4 c2 = sClipPos[i2];

        bool cull = false;
        uint alphaMatId = kInvalidVisId;

        // Optional opaque/transparent split & alpha-cutout material lookup (skipped completely when no material flags needed!)
        uint passFilter = gPush.pad & 3u;     // 0=all, 1=opaque only, 2=transparent only
        bool wantCutout = (gPush.pad & 4u) != 0u;
        if (passFilter != 0u || wantCutout) {
            uint triMatSlot    = (packed >> 24u) & 0xFFu;
            uint resolvedMatId = kInvalidVisId;
            if (triMatSlot != 0u && gFrame.bindless3.y != kInvalidVisId && (triMatSlot - 1u) < mesh.matTableCount) {
                StructuredBuffer<uint> meshMatTable = ResourceDescriptorHeap[gFrame.bindless3.y];
                resolvedMatId = meshMatTable[mesh.matTableBase + (triMatSlot - 1u)];
            } else if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u) {
                resolvedMatId = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
            }
            bool isTrans  = false;
            bool isCutout = false;
            if (resolvedMatId != kInvalidVisId && gFrame.bindless3.x != kInvalidVisId && resolvedMatId < gFrame.bindless3.z) {
                StructuredBuffer<GpuMaterial> materials = ResourceDescriptorHeap[gFrame.bindless3.x];
                uint mFlags = materials[resolvedMatId].flags.x;
                isTrans  = (mFlags & 2u) != 0u;
                isCutout = (mFlags & 4u) != 0u;
            } else if ((inst.flagsAndMaterial & kEntityUseMaterialId) == 0u) {
                uint inlineMatType = (inst.flagsAndMaterial >> 24u) & 0xFFu;
                isTrans = (inlineMatType == 1u);
            }
            if (passFilter == 1u && isTrans)  cull = true;
            if (passFilter == 2u && !isTrans) cull = true;
            if (isCutout) alphaMatId = resolvedMatId;
        }

        // Completely behind eye plane
        if (!cull) {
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
        }

        VisPrimOut po;
        uint visX = (dm.instanceIdx + 1u) | ((passFilter == 2u) ? kVisTransparentBit : 0u);
        po.visId    = uint2(visX, (dm.localMeshlet << 8u) | (gtid & 0xFFu));
        po.alphaMat = alphaMatId;
        po.cull     = cull;
        outPrims[gtid] = po;
    }
}

struct VisPrimPsIn {
    nointerpolation uint2 visId    : VISID;
    nointerpolation uint  alphaMat : ALPHAMAT;
};

// Pure Early-Z Visibility Buffer Pixel Shader (ZERO discard -> maximum hardware Early-Z on 500k scenes!)
[shader("pixel")]
uint2 psVisBuf(VisVertexOut pin, VisPrimPsIn primIn) : SV_Target0 {
    return primIn.visId;
}

inline float4 visSampleCutoutTex(uint srvIdx, bool hasUv, float2 aUv, float3 localP, float3 localN) {
    Texture2D<float4> tex = ResourceDescriptorHeap[srvIdx];
    if (hasUv) {
        return tex.SampleLevel(gSampLinearWrap, aUv, 0.0f);
    }
    float3 a = abs(normalize(localN));
    float2 cuv;
    if (a.x >= a.y && a.x >= a.z)      cuv = float2(localN.x < 0.0f ? localP.z : -localP.z, -localP.y) + 0.5f;
    else if (a.y >= a.z)               cuv = float2(localP.x, localN.y < 0.0f ? -localP.z : localP.z) + 0.5f;
    else                               cuv = float2(localN.z < 0.0f ? -localP.x : localP.x, -localP.y) + 0.5f;
    return tex.SampleLevel(gSampLinearWrap, cuv, 0.0f);
}

// Alpha-Cutout Visibility Buffer Pixel Shader (bound ONLY when scene contains alphaMode==2 Cutout materials, e.g. foliage!)
[shader("pixel")]
uint2 psVisBufCutout(VisVertexOut pin, VisPrimPsIn primIn, float3 bary : SV_Barycentrics) : SV_Target0 {
    if (primIn.alphaMat != kInvalidVisId && gFrame.bindless3.x != kInvalidVisId && primIn.alphaMat < gFrame.bindless3.z) {
        StructuredBuffer<GpuMaterial> materials = ResourceDescriptorHeap[gFrame.bindless3.x];
        GpuMaterial gm = materials[primIn.alphaMat];

        uint instIdx      = (primIn.visId.x & 0x7FFFFFFFu) - 1u;
        uint localMeshlet = primIn.visId.y >> 8u;
        uint localTri     = primIn.visId.y & 0xFFu;

        StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
        StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
        StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
        StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
        StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
        StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

        GpuInstanceData inst = instances[instIdx];
        GpuMeshDesc     mesh = meshes[inst.meshIndex];
        GpuMeshlet      ml   = meshlets[mesh.meshletBase + localMeshlet];
        uint packedTri = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + localTri];
        uint i0 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + (packedTri & kTriIdxMask)];
        uint i1 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 8u) & kTriIdxMask)];
        uint i2 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 16u) & kTriIdxMask)];

        GpuVertex v0 = vertices[mesh.vertexBase + i0];
        GpuVertex v1 = vertices[mesh.vertexBase + i1];
        GpuVertex v2 = vertices[mesh.vertexBase + i2];

        bool   hasUv = (mesh.lod1CountAndFlags & kMeshHasAuthoredUvFlag) != 0u;
        float2 aUv   = v0.uv * bary.x + v1.uv * bary.y + v2.uv * bary.z;
        float3 lP    = v0.pos * bary.x + v1.pos * bary.y + v2.pos * bary.z;
        float3 lN    = normalize(unpackOctNormal(v0.octNormal) * bary.x +
                                 unpackOctNormal(v1.octNormal) * bary.y +
                                 unpackOctNormal(v2.octNormal) * bary.z);

        float cov = 1.0f;
        if (gm.mapSrv0.y != kInvalidVisId) {
            float4 os = visSampleCutoutTex(gm.mapSrv0.y, hasUv, aUv, lP, lN);
            uint ch = gm.channels.x;
            cov = (ch == 0u) ? os.r : ((ch == 1u) ? os.g : ((ch == 2u) ? os.b : ((ch == 3u) ? os.a : dot(os.rgb, float3(0.299f, 0.587f, 0.114f)) * os.a)));
        } else if (gm.mapSrv0.x != kInvalidVisId) {
            cov = visSampleCutoutTex(gm.mapSrv0.x, hasUv, aUv, lP, lN).a;
        }
        if (cov < gm.alphaNormalParams.y) discard;
    }
    return primIn.visId;
}

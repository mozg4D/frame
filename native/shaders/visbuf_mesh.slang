#include "visbuf_lighting.slang"

// Direct Mesh Shader (MS + PS, ZERO Amplification Shader overhead!)
// Split into THREE specialized entry points so 500k opaque scenes keep 100% pure Stage 3.9 occupancy:
//   1) msMeshletEmit + psVisBuf            : minimal 12B VisPrimOut, ZERO material lookups, pure Early-Z
//   2) msMeshletEmitFiltered + psVisBufCutout / psVisBufFiltered : opaque/transparent split & alpha-cutout discard
//   3) msMeshletEmitWboit + psVisBufWboit  : multi-layer McGuire-Bavoil WBOIT transparency (depth-write OFF)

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

struct VisPrimOutFast {
    nointerpolation uint2 visId : VISID;
    bool                  cull  : SV_CullPrimitive;
};

struct VisPrimPsInFast {
    nointerpolation uint2 visId : VISID;
};

struct VisPrimOutFiltered {
    nointerpolation uint2 visId    : VISID;
    nointerpolation uint  alphaMat : ALPHAMAT;
    bool                  cull     : SV_CullPrimitive;
};

struct VisPrimPsInFiltered {
    nointerpolation uint2 visId    : VISID;
    nointerpolation uint  alphaMat : ALPHAMAT;
};

groupshared float4 sClipPos[64];

inline bool cullVisTriangle(float4 c0, float4 c1, float4 c2, GpuInstanceData inst, GpuMeshDesc mesh, bool allowClosedBackfaceCull) {
    if (c0.w <= 0.0f && c1.w <= 0.0f && c2.w <= 0.0f) return true;
    if (c0.w > 0.0f && c1.w > 0.0f && c2.w > 0.0f) {
        float2 p0 = c0.xy / c0.w;
        float2 p1 = c1.xy / c1.w;
        float2 p2 = c2.xy / c2.w;

        float2 mn = min(min(p0, p1), p2);
        float2 mx = max(max(p0, p1), p2);
        if (mx.x < -1.0f || mn.x > 1.0f || mx.y < -1.0f || mn.y > 1.0f) return true;

        if (allowClosedBackfaceCull && (mesh.lod1CountAndFlags & kMeshClosedSolidFlag) != 0u) {
            float3 col0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
            float3 col1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
            float3 col2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
            float  detSign = (dot(col0, cross(col1, col2)) < 0.0f) ? -1.0f : 1.0f;
            // Account for view-matrix handedness (Frame Perspective & Top include world-Z reflection: det(view) = -1; BUG-C009)
            float3x3 vM = (float3x3)gFrame.viewCameraRel;
            float  viewDetSign = (dot(vM[0], cross(vM[1], vM[2])) < 0.0f) ? -1.0f : 1.0f;
            float area2 = (p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x);
            if (area2 * detSign * viewDetSign <= 0.0f) return true;
        }

        float2 s0 = (float2(p0.x, -p0.y) * 0.5f + 0.5f) * gFrame.viewportSize.xy;
        float2 s1 = (float2(p1.x, -p1.y) * 0.5f + 0.5f) * gFrame.viewportSize.xy;
        float2 s2 = (float2(p2.x, -p2.y) * 0.5f + 0.5f) * gFrame.viewportSize.xy;
        float2 sMin = min(min(s0, s1), s2);
        float2 sMax = max(max(s0, s1), s2);
        if (any(floor(sMin - 0.5f) == floor(sMax - 0.5f))) return true;
    }
    return false;
}

// =============================================================================
// 1. PURE FAST-PATH MESH SHADER (500k Opaque Scenes — ZERO Material Lookups!)
// =============================================================================

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void msMeshletEmit(uint gtid : SV_GroupThreadID,
                   uint3 gid : SV_GroupID,
                   OutputVertices<VisVertexOut, 64> outVerts,
                   OutputIndices<uint3, 64> outTris,
                   OutputPrimitives<VisPrimOutFast, 64> outPrims) {
    ByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersSrv];
    uint drawCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
    uint passBase   = (gPush.passIndex == 0u) ? 0u : min(counters.Load(0), gFrame.counts.y);
    uint maxAvail   = (passBase < gFrame.counts.y) ? (gFrame.counts.y - passBase) : 0u;
    uint totalDraw  = min(counters.Load(drawCntOff), maxAvail);
    uint itemIdx    = gid.y * kMeshDispatchDimX + gid.x;
    bool validItem  = (itemIdx < totalDraw);

    StructuredBuffer<DrawMeshlet>     drawList     = ResourceDescriptorHeap[gPush.drawMeshletsSrv];
    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    DrawMeshlet     dm   = validItem ? drawList[passBase + itemIdx] : drawList[0];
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

        bool cull = cullVisTriangle(sClipPos[i0], sClipPos[i1], sClipPos[i2], inst, mesh, (gPush.pad & 8u) == 0u);

        VisPrimOutFast po;
        po.visId = uint2(dm.instanceIdx + 1u, (dm.localMeshlet << 8u) | (gtid & 0xFFu));
        po.cull  = cull;
        outPrims[gtid] = po;
    }
}

[shader("pixel")]
uint2 psVisBuf(VisVertexOut pin, VisPrimPsInFast primIn) : SV_Target0 {
    return primIn.visId;
}

// =============================================================================
// 2. FILTERED MESH SHADER (Opaque/Transparent Split & Alpha-Cutout Discard)
// =============================================================================

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void msMeshletEmitFiltered(uint gtid : SV_GroupThreadID,
                           uint3 gid : SV_GroupID,
                           OutputVertices<VisVertexOut, 64> outVerts,
                           OutputIndices<uint3, 64> outTris,
                           OutputPrimitives<VisPrimOutFiltered, 64> outPrims) {
    ByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersSrv];
    uint drawCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
    uint passBase   = (gPush.passIndex == 0u) ? 0u : min(counters.Load(0), gFrame.counts.y);
    uint maxAvail   = (passBase < gFrame.counts.y) ? (gFrame.counts.y - passBase) : 0u;
    uint totalDraw  = min(counters.Load(drawCntOff), maxAvail);
    uint itemIdx    = gid.y * kMeshDispatchDimX + gid.x;
    bool validItem  = (itemIdx < totalDraw);

    StructuredBuffer<DrawMeshlet>     drawList     = ResourceDescriptorHeap[gPush.drawMeshletsSrv];
    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    DrawMeshlet     dm   = validItem ? drawList[passBase + itemIdx] : drawList[0];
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

        bool cull = false;
        uint alphaMatId = kInvalidVisId;

        uint passFilter = gPush.pad & 3u;     // 0=all, 1=opaque only, 2=transparent only
        bool wantCutout = (gPush.pad & 4u) != 0u;
        if (passFilter != 0u || wantCutout) {
            uint triMatSlot    = (packed >> 24u) & 0xFFu;
            uint resolvedMatId = kInvalidVisId;
            if ((inst.flagsAndMaterial & kGpuInstanceOverrideMeshMats) == 0u &&
                triMatSlot != 0u && gFrame.bindless3.y != kInvalidVisId && (triMatSlot - 1u) < mesh.matTableCount) {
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

        if (!cull) {
            // Two-sided rendering for transparent surfaces (glass walls/bottles show inside & outside!)
            if (passFilter == 2u) {
                float4 c0 = sClipPos[i0], c1 = sClipPos[i1], c2 = sClipPos[i2];
                if (c0.w <= 0.0f && c1.w <= 0.0f && c2.w <= 0.0f) cull = true;
            } else {
                cull = cullVisTriangle(sClipPos[i0], sClipPos[i1], sClipPos[i2], inst, mesh, (gPush.pad & 8u) == 0u);
            }
        }

        VisPrimOutFiltered po;
        uint visX = (dm.instanceIdx + 1u) | ((passFilter == 2u) ? kVisTransparentBit : 0u);
        po.visId    = uint2(visX, (dm.localMeshlet << 8u) | (gtid & 0xFFu));
        po.alphaMat = alphaMatId;
        po.cull     = cull;
        outPrims[gtid] = po;
    }
}

[shader("pixel")]
uint2 psVisBufFiltered(VisVertexOut pin, VisPrimPsInFiltered primIn) : SV_Target0 {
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

[shader("pixel")]
uint2 psVisBufCutout(VisVertexOut pin, VisPrimPsInFiltered primIn, float3 bary : SV_Barycentrics) : SV_Target0 {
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
        float3 lP    = transformPointUvProj(mesh, v0.pos * bary.x + v1.pos * bary.y + v2.pos * bary.z);
        float3 lN    = transformNormalUvProj(mesh, normalize(unpackOctNormal(v0.octNormal) * bary.x +
                                                             unpackOctNormal(v1.octNormal) * bary.y +
                                                             unpackOctNormal(v2.octNormal) * bary.z));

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

// =============================================================================
// 3. TRUE MULTI-LAYER WBOIT TRANSPARENCY (McGuire & Bavoil, DepthWrite OFF)
// =============================================================================

struct WboitPsOut {
    float4 accum  : SV_Target0; // Additive (ONE, ONE): rgb = pre-mult weighted radiance, a = alpha * w
    float  reveal : SV_Target1; // Multiplicative (ZERO, INV_SRC_COLOR): outputs alpha -> buffer holds prod(1 - alpha_i)
};

[shader("pixel")]
WboitPsOut psVisBufWboit(VisVertexOut pin, VisPrimPsInFiltered primIn, float3 bary : SV_Barycentrics) {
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
    uint packedTri  = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + localTri];
    uint i0 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + (packedTri & kTriIdxMask)];
    uint i1 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 8u) & kTriIdxMask)];
    uint i2 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 16u) & kTriIdxMask)];
    uint triMatSlot = (packedTri >> 24u) & 0xFFu;

    GpuVertex v0 = vertices[mesh.vertexBase + i0];
    GpuVertex v1 = vertices[mesh.vertexBase + i1];
    GpuVertex v2 = vertices[mesh.vertexBase + i2];

    float3 localP = v0.pos * bary.x + v1.pos * bary.y + v2.pos * bary.z;
    float3 posGpu = transformPointGpuOrigin(inst, localP);
    float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;

    float3 localN = normalize(unpackOctNormal(v0.octNormal) * bary.x +
                              unpackOctNormal(v1.octNormal) * bary.y +
                              unpackOctNormal(v2.octNormal) * bary.z);
    float3 worldN = transformNormalWorld(inst, localN);
    float3 V;
    if (isOrthoCamera()) {
        float2 uv = pin.pos.xy * gFrame.viewportSize.zw;
        float2 pixelNdc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
        float4 pNear = mul(gFrame.invViewProjCameraRel, float4(pixelNdc, 1.0f, 1.0f));
        float4 pFar  = mul(gFrame.invViewProjCameraRel, float4(pixelNdc, 0.01f, 1.0f));
        V = normalize(pNear.xyz / pNear.w - pFar.xyz / pFar.w);
    } else {
        V = normalize(-posRel);
    }
    if (dot(worldN, V) < 0.0f) worldN = -worldN;

    FrameMaterialParams mat;
    mat.isClosed = (mesh.lod1CountAndFlags & kMeshClosedSolidFlag) != 0u;
    float  ao       = 1.0f;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);

    uint resolvedMatId = kInvalidVisId;
    if ((inst.flagsAndMaterial & kGpuInstanceOverrideMeshMats) == 0u &&
        triMatSlot != 0u && gFrame.bindless3.y != kInvalidVisId && (triMatSlot - 1u) < mesh.matTableCount) {
        StructuredBuffer<uint> meshMatTable = ResourceDescriptorHeap[gFrame.bindless3.y];
        resolvedMatId = meshMatTable[mesh.matTableBase + (triMatSlot - 1u)];
    } else if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u) {
        resolvedMatId = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
    }

    float  coverage = 1.0f;
    if (resolvedMatId != kInvalidVisId && gFrame.bindless3.x != kInvalidVisId && resolvedMatId < gFrame.bindless3.z) {
        StructuredBuffer<GpuMaterial> materials = ResourceDescriptorHeap[gFrame.bindless3.x];
        GpuMaterial gm = materials[resolvedMatId];
        mat.base         = gm.baseColorAndEmissive.rgb;
        mat.rough        = clamp(gm.surfaceParams.x, 0.02f, 1.0f);
        mat.metal        = saturate(gm.surfaceParams.y);
        mat.transmission = saturate(1.0f - gm.surfaceParams.z);
        mat.ior          = max(gm.opticalParams.x, 1.0f);
        mat.sss          = saturate(gm.opticalParams.y);
        if (gm.baseColorAndEmissive.a > 0.0f) emissive = mat.base * gm.baseColorAndEmissive.a;

        if ((gm.flags.x & 1u) != 0u) {
            bool   hasUv  = (mesh.lod1CountAndFlags & kMeshHasAuthoredUvFlag) != 0u;
            float2 aUv    = v0.uv * bary.x + v1.uv * bary.y + v2.uv * bary.z;
            float2 uvDx   = ddx(aUv);
            float2 uvDy   = ddy(aUv);
            float3 projP  = transformPointUvProj(mesh, localP);
            float3 lPDx   = transformVecUvProj(mesh, ddx(localP));
            float3 lPDy   = transformVecUvProj(mesh, ddy(localP));
            float3 projN  = transformNormalUvProj(mesh, localN);
            bool sharedAlpha = (gm.mapSrv0.y != kInvalidVisId && gm.mapSrv0.y == gm.mapSrv0.x && gm.channels.x == 3u);
            if (gm.mapSrv0.x != kInvalidVisId) {
                float4 cs = sampleBindlessColor(gm.mapSrv0.x, hasUv, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                mat.base *= cs.rgb;
                if (gm.alphaNormalParams.x == 3.0f && !sharedAlpha) {
                    coverage *= cs.a;
                }
            }
            if (gm.mapSrv0.y != kInvalidVisId && gm.alphaNormalParams.x != 1.0f) {
                float4 os = sampleBindlessRaw(gm.mapSrv0.y, hasUv, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                coverage *= mapChannel(os, gm.channels.x);
            }
            if (coverage <= 1e-4f) discard;
            if (gm.mapSrv0.z != kInvalidVisId) {
                float4 es = sampleBindlessColor(gm.mapSrv0.z, hasUv, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                emissive = es.rgb * max(gm.baseColorAndEmissive.a, 1.0f);
            }
            if (gm.mapSrv0.w != kInvalidVisId && (gm.mapSrv1.x == kInvalidVisId || gm.mapSrv1.y == kInvalidVisId)) {
                float4 mr = sampleBindlessRaw(gm.mapSrv0.w, hasUv, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                if (gm.mapSrv1.x == kInvalidVisId) mat.rough = clamp(mat.rough * mr.g, 0.02f, 1.0f);
                if (gm.mapSrv1.y == kInvalidVisId) mat.metal = saturate(mat.metal * mr.b);
            }
            if (gm.mapSrv1.x != kInvalidVisId) {
                float4 rs = sampleBindlessRaw(gm.mapSrv1.x, hasUv, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                mat.rough = clamp(mat.rough * mapChannel(rs, gm.channels.y), 0.02f, 1.0f);
            }
            if (gm.mapSrv1.y != kInvalidVisId) {
                float4 ms = sampleBindlessRaw(gm.mapSrv1.y, hasUv, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                mat.metal = saturate(mat.metal * mapChannel(ms, gm.channels.z));
            }
            float bumpStrength = max(gm.surfaceParams.w, gm.alphaNormalParams.z);
            if (gm.mapSrv1.z != kInvalidVisId && bumpStrength > 0.001f) {
                worldN = sampleBindlessNormal(gm.mapSrv1.z, worldN, hasUv, aUv, uvDx, uvDy,
                                              projP, lPDx, lPDy, projN, ddx(posRel), ddy(posRel),
                                              bumpStrength, gm.alphaNormalParams.w);
            }
            if (hasUv && gm.mapSrv1.w != kInvalidVisId) {
                float4 aos = sampleBindlessRaw(gm.mapSrv1.w, true, aUv, uvDx, uvDy, projP, lPDx, lPDy, projN);
                ao = lerp(1.0f, mapChannel(aos, gm.channels.w), gm.opticalParams.w);
            }
        }
    } else {
        float4 baseCol = unpackRgba8(inst.colorRgba8);
        mat.base         = srgbToLinear(baseCol.rgb);
        mat.rough        = clamp(float((inst.flagsAndMaterial >> 8u) & 0xFFu) / 255.0f, 0.02f, 1.0f);
        mat.metal        = saturate(float((inst.flagsAndMaterial >> 16u) & 0xFFu) / 255.0f);
        mat.ior          = 1.5f;
        mat.transmission = 0.85f;
        mat.sss          = 0.0f;
    }

    float3 lit = evalStudioLighting(mat, posGpu, worldN, V, ao, emissive);
    float3 col = agxToneMap(lit);

    // Analytic wireframe/isoparm overlay on transparent surfaces when in SolidWire/SolidIsoparms
    uint mode = gFrame.counts.z;
    if (mode == 1u || mode == 8u) {
        bool isIso = (mode == 8u);
        float3 ddxB = ddx(bary);
        float3 ddyB = ddy(bary);
        float3 grad = sqrt(ddxB * ddxB + ddyB * ddyB);
        float3 dPx  = abs(bary) / max(grad, float3(1e-6f, 1e-6f, 1e-6f));
        if (isIso && (packedTri & kTriHasEdgeMaskBit) != 0u) {
            if ((packedTri & kTriEdgeBcBit) == 0u) dPx.x = 1e6f;
            if ((packedTri & kTriEdgeCaBit) == 0u) dPx.y = 1e6f;
            if ((packedTri & kTriEdgeAbBit) == 0u) dPx.z = 1e6f;
        }
        float minEdge = min(min(dPx.x, dPx.y), dPx.z);
        float wireA = (1.0f - smoothstep(0.45f, 1.35f, minEdge)) * 0.55f;
        col = lerp(col, float3(0.86f, 0.90f, 0.95f), wireA);
    }

    float NoV = saturate(dot(worldN, V));
    float f0 = pow((mat.ior - 1.0f) / (mat.ior + 1.0f), 2.0f);
    float fresnel = f0 + (1.0f - f0) * pow(1.0f - NoV, 5.0f);
    // Preserve unattenuated Fresnel specular on covered glass while texture alpha coverage cleanly modulates alpha.
    float glassAlpha = (mat.transmission > 0.01f) ? clamp((1.0f - mat.transmission) + fresnel * 0.72f, 0.04f, 0.96f) : 1.0f;
    float alpha = saturate(glassAlpha * coverage);

    // McGuire-Bavoil Reverse-Z depth weight (larger depthRevZ = closer to camera -> stronger weight)
    float zRev = saturate(pin.pos.z);
    float w = clamp(alpha * max(1e-2f, 3000.0f * (zRev * zRev * zRev)), 1e-2f, 3000.0f);

    WboitPsOut o;
    o.accum  = float4(col * alpha * w, alpha * w);
    o.reveal = alpha;
    return o;
}

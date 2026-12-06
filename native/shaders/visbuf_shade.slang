#include "visbuf_lighting.slang"
#include "shared/frame_curvature.slang"

// Single-pass Visibility Buffer Shading Compute Shader + WBOIT Composite:
// - Unified Shared Slang PBR GGX + Multi-Scattering + Smart Glass / Smart SSS + AgX (SYNC-003)
// - Full 20-parameter Frame Materials + SM 6.6 Bindless Textures + Per-Triangle K.faces masks
// - Authored face-varying UV & exact Frame Cubic Triplanar UV projection with analytic SampleGrad
// - Exact analytic perspective-correct barycentrics & physical-pixel wireframe derivatives
// - Live Weingarten Surface Curvature heatmap mode (isolated branch — zero register bloat on 500k Solid!)
// - Per-vertex Soft Selection surface heatmap (works on meshes of ANY vertex count!)
// - Stationary Transform Background Cache (shades only moving pixels during drag!)
// - Exact per-pixel Motion Vectors (DLSS-RR ready!) & Analytic Reverse-Z CAD World Grid

struct BaryDeriv {
    float3 lambda;
    float3 ddx;
    float3 ddy;
};

inline BaryDeriv computeBarycentrics(float4 c0, float4 c1, float4 c2, float2 pixelNdc, float2 invScreenHalf) {
    float3 invW = 1.0f / float3(c0.w, c1.w, c2.w);
    float2 ndc0 = c0.xy * invW.x;
    float2 ndc1 = c1.xy * invW.y;
    float2 ndc2 = c2.xy * invW.z;

    float invDet = rcp(determinant(float2x2(ndc2 - ndc1, ndc0 - ndc1)));
    float3 ddx_ = float3(ndc1.y - ndc2.y, ndc2.y - ndc0.y, ndc0.y - ndc1.y) * invDet * invW;
    float3 ddy_ = float3(ndc2.x - ndc1.x, ndc0.x - ndc2.x, ndc1.x - ndc0.x) * invDet * invW;

    float ddxSum = dot(ddx_, float3(1, 1, 1));
    float ddySum = dot(ddy_, float3(1, 1, 1));

    float2 deltaV = pixelNdc - ndc0;
    float interpInvW = invW.x + deltaV.x * ddxSum + deltaV.y * ddySum;
    float interpW = rcp(max(abs(interpInvW), 1e-12f)) * (interpInvW < 0.0f ? -1.0f : 1.0f);

    BaryDeriv res;
    res.lambda.x = interpW * (invW.x + deltaV.x * ddx_.x + deltaV.y * ddy_.x);
    res.lambda.y = interpW * (0.0f   + deltaV.x * ddx_.y + deltaV.y * ddy_.y);
    res.lambda.z = interpW * (0.0f   + deltaV.x * ddx_.z + deltaV.y * ddy_.z);

    float2 scale = invScreenHalf * 2.0f;
    res.ddx = (ddx_ * interpW - res.lambda * (ddxSum * interpW)) * scale.x;
    res.ddy = (ddy_ * interpW - res.lambda * (ddySum * interpW)) * (-scale.y);
    return res;
}

inline float3 evalCurvatureColor(float3 p0, float3 p1, float3 p2,
                                 float3 n0, float3 n1, float3 n2,
                                 GpuInstanceData inst,
                                 GpuMeshDesc mesh,
                                 float3 worldN, float3 V,
                                 bool gaussianMode) {
    CurvTriII triII = curvTriII(p0, p1, p2, n0, n1, n2, 1e-12f, 1.0f);
    float bendWorld  = 0.0f;
    float gaussWorld = 0.0f;
    float detScale   = 1.0f;
    if (triII.valid != 0u) {
        float3 eig = curvEigen2(triII.e, triII.f, triII.g);
        float3 a0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
        float3 a1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
        float3 a2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
        float3 c0m = cross(a1, a2);
        float3 c1m = cross(a2, a0);
        float3 c2m = cross(a0, a1);
        float det = dot(a0, c0m);
        float invDet = abs(det) > 1e-20f ? (1.0f / det) : 1.0f;
        detScale = pow(max(abs(det), 1e-20f), 1.0f / 3.0f);
        float2 wm = curvTransformMetrics(eig.x, eig.y, eig.z, triII.nT, a0, a1, a2, c0m * invDet, c1m * invDet, c2m * invDet);
        bendWorld  = wm.x;
        gaussWorld = wm.y;
    }
    float shadeMod = 0.65f + 0.35f * saturate(dot(worldN, V));
    // Web-parity 95th-percentile histogram normalization and common unsigned curvature heatmap
    float baseInvMax = gaussianMode ? mesh.curvGaussInvMax : mesh.curvBendInvMax;
    float invMax = (baseInvMax > 0.0f) ? (baseInvMax * detScale) : 1.0f;
    float v = gaussianMode ? gaussWorld : bendWorld;
    return curvHeatmap(saturate(v * invMax)) * shadeMod;
}

inline float3 blendWorldGrid(float3 baseColor, float2 pixelCenter, float sceneDepthRevZ) {
    if ((gFrame.bindless3.w & kFrameFlagHideGrid) != 0u) return baseColor;

    float2 uv  = pixelCenter * gFrame.viewportSize.zw;
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    float4 pNear = mul(gFrame.invViewProjCameraRel, float4(ndc, 1.0f, 1.0f));
    float4 pFar  = mul(gFrame.invViewProjCameraRel, float4(ndc, 0.01f, 1.0f));
    float3 nearP = pNear.xyz / pNear.w;
    float3 farP  = pFar.xyz / pFar.w;
    float3 rayDir = normalize(farP - nearP);

    if (isOrthoCamera()) {
        if (sceneDepthRevZ > 0.0f) return baseColor;
        uint vk = cameraViewKind();
        float3 camWorld = gFrame.cameraWorldPosFrac.xyz;
        float3 pPlane = camWorld + nearP;
        float2 coord2 = (vk == 1u) ? pPlane.xz : ((vk == 2u) ? pPlane.zy : pPlane.xy);
        float pxWorld    = max((2.0f / max(gFrame.projParams.y, 1e-6f)) * gFrame.viewportSize.w, 1e-9f);
        float pxWorldCss = pxWorld * cameraDpiScale();

        // Exact index.html orthoGridData formula: major = 10^ceil(log10(120 * pw)), minor = major / 10
        // (minor spacing stays in [12, 120) CSS px; major spacing stays in [120, 1200) CSS px).
        float majorExp  = ceil(log10(max(120.0f * pxWorldCss, 1e-9f)));
        float majorStep = pow(10.0f, majorExp);
        float minorStep = majorStep * 0.1f;

        float2 gMin = abs(frac(coord2 / minorStep + 0.5f) - 0.5f) * (minorStep / pxWorld);
        float  lMin = 1.0f - saturate(min(gMin.x, gMin.y));
        float2 gMaj = abs(frac(coord2 / majorStep + 0.5f) - 0.5f) * (majorStep / pxWorld);
        float  lMaj = 1.0f - saturate(min(gMaj.x, gMaj.y));

        const float kMinorShade = 0.19f * (20.0f / 29.0f); // Exact index.html .19 * frameViewportGridScale
        const float kMajorShade = 0.28f * (20.0f / 29.0f); // Exact index.html frameOrthoMajorGrid
        float3 col = baseColor;
        col = lerp(col, float3(kMinorShade, kMinorShade, kMinorShade), lMin);
        col = lerp(col, float3(kMajorShade, kMajorShade, kMajorShade), lMaj);

        // Positive 1000mm (1.0m) orthographic axes matching index.html orthoGridData
        float axA = (coord2.x >= 0.0f && coord2.x <= 1.0f) ? (1.0f - saturate(abs(coord2.y) / (pxWorld * 1.15f))) : 0.0f;
        float axB = (coord2.y >= 0.0f && coord2.y <= 1.0f) ? (1.0f - saturate(abs(coord2.x) / (pxWorld * 1.15f))) : 0.0f;
        float3 colA = (vk == 2u) ? float3(0.24f, 0.38f, 0.60f) : float3(0.60f, 0.23f, 0.23f);
        float3 colB = (vk == 1u) ? float3(0.24f, 0.38f, 0.60f) : float3(0.23f, 0.48f, 0.28f);
        col = lerp(col, colA, axA * 0.85f);
        col = lerp(col, colB, axB * 0.85f);
        return col;
    }

    float camY = gFrame.cameraWorldPosFrac.y;
    if (abs(rayDir.y) < 1e-5f) return baseColor;
    float t = -camY / rayDir.y;
    if (t <= 0.0f) return baseColor;

    float3 hitRel = rayDir * t;
    float4 hitClip = mul(gFrame.viewProjCameraRel, float4(hitRel, 1.0f));
    float  gridRevZ = hitClip.z / hitClip.w;

    if (gridRevZ < sceneDepthRevZ) return baseColor;

    float2 worldXZ = gFrame.cameraWorldPosFrac.xz + hitRel.xz;
    float dist = length(hitRel);
    float fade = saturate(1.0f - dist / 450.0f);
    fade *= fade;
    if (fade <= 0.001f) return baseColor;

    float pxWorld = max(dist * gFrame.viewportSize.w * 2.0f * tan(gFrame.prevCameraOffsetGpuOrigin.w * 0.5f), 1e-7f);

    float2 g1  = abs(frac(worldXZ - 0.5f) - 0.5f) / pxWorld;
    float  l1  = 1.0f - saturate(min(g1.x, g1.y));
    float2 g10 = abs(frac(worldXZ * 0.1f - 0.5f) - 0.5f) / (pxWorld * 0.1f);
    float  l10 = 1.0f - saturate(min(g10.x, g10.y));

    float3 col = baseColor;
    col = lerp(col, float3(0.145f, 0.152f, 0.159f), l1 * 0.45f * fade * saturate(1.0f - pxWorld * 2.0f));
    col = lerp(col, float3(0.185f, 0.193f, 0.202f), l10 * 0.72f * fade);

    float axX = 1.0f - saturate(abs(worldXZ.y) / (pxWorld * 1.25f));
    float axZ = 1.0f - saturate(abs(worldXZ.x) / (pxWorld * 1.25f));
    col = lerp(col, float3(0.75f, 0.25f, 0.25f), axX * 0.88f * fade);
    col = lerp(col, float3(0.30f, 0.50f, 0.85f), axZ * 0.88f * fade);
    return col;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csVisBufShade(uint3 dtid : SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= uint(gFrame.viewportSize.x) || px.y >= uint(gFrame.viewportSize.y)) return;

    Texture2D<uint2>    visBuf    = ResourceDescriptorHeap[gFrame.bindless1.w];
    Texture2D<float>    depthBuf  = ResourceDescriptorHeap[gFrame.bindless2.x];
    RWTexture2D<float4> colorOut  = ResourceDescriptorHeap[gFrame.bindless2.y];
    RWTexture2D<float2> motionOut = ResourceDescriptorHeap[gFrame.bindless2.z];

    uint2 vis = visBuf.Load(int3(px, 0));
    float depthRevZ = depthBuf.Load(int3(px, 0));
    float2 pixelCenter = float2(px) + 0.5f;
    float2 uv = pixelCenter * gFrame.viewportSize.zw;

    float3 bg = float3(16.0f / 255.0f, 16.0f / 255.0f, 16.0f / 255.0f);

    bool transCompositePass = (gFrame.bindless3.w & kFrameFlagTransComposite) != 0u;
    bool bgCacheReusePass   = (gFrame.bindless3.w & kFrameFlagTransformBgCache) != 0u;
    bool isTransPixel       = (vis.x & kVisTransparentBit) != 0u;
    uint rawVisX            = vis.x & 0x7FFFFFFFu;

    if (transCompositePass) {
        if (rawVisX == 0u || !isTransPixel) return;
    } else if (rawVisX == 0u) {
        if (bgCacheReusePass) return; // Stationary background cache already holds shaded background & grid!
        float3 col = blendWorldGrid(bg, pixelCenter, 0.0f);
        colorOut[px]  = float4(col, 1.0f);
        motionOut[px] = float2(0.0f, 0.0f);
        return;
    }

    uint instIdx      = rawVisX - 1u;
    uint localMeshlet = vis.y >> 8u;
    uint localTri     = vis.y & 0xFFu;

    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    GpuInstanceData inst = instances[instIdx];
    if (bgCacheReusePass && (inst.flagsAndMaterial & kEntityMoving) == 0u) return;

    GpuMeshDesc mesh = meshes[inst.meshIndex];
    GpuMeshlet  ml   = meshlets[mesh.meshletBase + localMeshlet];

    uint packedTri  = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + localTri];
    uint i0         = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + (packedTri & kTriIdxMask)];
    uint i1         = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 8u) & kTriIdxMask)];
    uint i2         = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 16u) & kTriIdxMask)];
    uint triMatSlot = (packedTri >> 24u) & 0xFFu;

    GpuVertex v0 = vertices[mesh.vertexBase + i0];
    GpuVertex v1 = vertices[mesh.vertexBase + i1];
    GpuVertex v2 = vertices[mesh.vertexBase + i2];

    float3 p0Gpu = transformPointGpuOrigin(inst, v0.pos);
    float3 p1Gpu = transformPointGpuOrigin(inst, v1.pos);
    float3 p2Gpu = transformPointGpuOrigin(inst, v2.pos);

    float3 p0Rel = p0Gpu - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 p1Rel = p1Gpu - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 p2Rel = p2Gpu - gFrame.cameraOffsetGpuOrigin.xyz;

    float4 c0 = mul(gFrame.viewProjCameraRel, float4(p0Rel, 1.0f));
    float4 c1 = mul(gFrame.viewProjCameraRel, float4(p1Rel, 1.0f));
    float4 c2 = mul(gFrame.viewProjCameraRel, float4(p2Rel, 1.0f));

    float2 pixelNdc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    BaryDeriv bd = computeBarycentrics(c0, c1, c2, pixelNdc, gFrame.viewportSize.zw);

    float3 posGpu = p0Gpu * bd.lambda.x + p1Gpu * bd.lambda.y + p2Gpu * bd.lambda.z;
    float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;

    float3 prevPosRel = posGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
    float4 prevClip = mul(gFrame.prevViewProjCameraRel, float4(prevPosRel, 1.0f));
    float2 prevNdc  = prevClip.xy / max(abs(prevClip.w), 1e-6f);
    float2 prevUv   = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
    float2 motionUv = prevUv - uv;

    float3 n0 = unpackOctNormal(v0.octNormal);
    float3 n1 = unpackOctNormal(v1.octNormal);
    float3 n2 = unpackOctNormal(v2.octNormal);
    float3 localN = normalize(n0 * bd.lambda.x + n1 * bd.lambda.y + n2 * bd.lambda.z);
    float3 worldN = transformNormalWorld(inst, localN);
    float3 V;
    if (isOrthoCamera()) {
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
    if (triMatSlot != 0u && gFrame.bindless3.y != kInvalidVisId && (triMatSlot - 1u) < mesh.matTableCount) {
        StructuredBuffer<uint> meshMatTable = ResourceDescriptorHeap[gFrame.bindless3.y];
        resolvedMatId = meshMatTable[mesh.matTableBase + (triMatSlot - 1u)];
    } else if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u) {
        resolvedMatId = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
    }

    if (resolvedMatId != kInvalidVisId && gFrame.bindless3.x != kInvalidVisId && resolvedMatId < gFrame.bindless3.z) {
        StructuredBuffer<GpuMaterial> materials = ResourceDescriptorHeap[gFrame.bindless3.x];
        GpuMaterial gm = materials[resolvedMatId];

        mat.base         = gm.baseColorAndEmissive.rgb;
        mat.rough        = clamp(gm.surfaceParams.x, 0.02f, 1.0f);
        mat.metal        = saturate(gm.surfaceParams.y);
        mat.transmission = saturate(1.0f - gm.surfaceParams.z);
        mat.ior          = max(gm.opticalParams.x, 1.0f);
        mat.sss          = saturate(gm.opticalParams.y);

        float emmStrength = gm.baseColorAndEmissive.a;
        if (emmStrength > 0.0f) emissive = mat.base * emmStrength;

        if ((gm.flags.x & 1u) != 0u) {
            bool hasUv = (mesh.lod1CountAndFlags & kMeshHasAuthoredUvFlag) != 0u;
            float2 aUv  = v0.uv * bd.lambda.x + v1.uv * bd.lambda.y + v2.uv * bd.lambda.z;
            float2 uvDx = v0.uv * bd.ddx.x + v1.uv * bd.ddx.y + v2.uv * bd.ddx.z;
            float2 uvDy = v0.uv * bd.ddy.x + v1.uv * bd.ddy.y + v2.uv * bd.ddy.z;

            float3 localP   = v0.pos * bd.lambda.x + v1.pos * bd.lambda.y + v2.pos * bd.lambda.z;
            float3 localPDx = v0.pos * bd.ddx.x + v1.pos * bd.ddx.y + v2.pos * bd.ddx.z;
            float3 localPDy = v0.pos * bd.ddy.x + v1.pos * bd.ddy.y + v2.pos * bd.ddy.z;

            if (gm.mapSrv0.x != kInvalidVisId) {
                float4 cSample = sampleBindlessColor(gm.mapSrv0.x, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                mat.base *= cSample.rgb;
                if (gm.alphaNormalParams.x == 2.0f && cSample.a < gm.alphaNormalParams.y) {
                    mat.transmission = max(mat.transmission, 1.0f - cSample.a);
                } else if (gm.alphaNormalParams.x == 3.0f) {
                    mat.transmission = saturate(1.0f - (1.0f - mat.transmission) * cSample.a);
                }
            }
            if (gm.mapSrv0.y != kInvalidVisId) {
                float4 oSample = sampleBindlessRaw(gm.mapSrv0.y, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                float cov = mapChannel(oSample, gm.channels.x);
                mat.transmission = saturate(1.0f - (1.0f - mat.transmission) * cov);
            }
            if (gm.mapSrv0.z != kInvalidVisId) {
                float4 eSample = sampleBindlessColor(gm.mapSrv0.z, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                emissive = eSample.rgb * max(emmStrength, 1.0f);
            }
            if (gm.mapSrv0.w != kInvalidVisId && (gm.mapSrv1.x == kInvalidVisId || gm.mapSrv1.y == kInvalidVisId)) {
                float4 mr = sampleBindlessRaw(gm.mapSrv0.w, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                if (gm.mapSrv1.x == kInvalidVisId) mat.rough = clamp(mat.rough * mr.g, 0.02f, 1.0f);
                if (gm.mapSrv1.y == kInvalidVisId) mat.metal = saturate(mat.metal * mr.b);
            }
            if (gm.mapSrv1.x != kInvalidVisId) {
                float4 rSample = sampleBindlessRaw(gm.mapSrv1.x, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                mat.rough = clamp(mat.rough * mapChannel(rSample, gm.channels.y), 0.02f, 1.0f);
            }
            if (gm.mapSrv1.y != kInvalidVisId) {
                float4 mSample = sampleBindlessRaw(gm.mapSrv1.y, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                mat.metal = saturate(mat.metal * mapChannel(mSample, gm.channels.z));
            }
            float bumpStrength = max(gm.surfaceParams.w, gm.alphaNormalParams.z);
            if (gm.mapSrv1.z != kInvalidVisId && bumpStrength > 0.001f) {
                float3 wPDx = p0Rel * bd.ddx.x + p1Rel * bd.ddx.y + p2Rel * bd.ddx.z;
                float3 wPDy = p0Rel * bd.ddy.x + p1Rel * bd.ddy.y + p2Rel * bd.ddy.z;
                worldN = sampleBindlessNormal(gm.mapSrv1.z, worldN, hasUv, aUv, uvDx, uvDy,
                                              localP, localPDx, localPDy, localN, wPDx, wPDy,
                                              bumpStrength, gm.alphaNormalParams.w);
            }
            if (gm.mapSrv1.w != kInvalidVisId) {
                float4 aoSample = sampleBindlessRaw(gm.mapSrv1.w, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                ao = lerp(1.0f, mapChannel(aoSample, gm.channels.w), gm.opticalParams.w);
            }
        }
    } else {
        float4 baseCol   = unpackRgba8(inst.colorRgba8);
        float  roughness = float((inst.flagsAndMaterial >> 8u) & 0xFFu) / 255.0f;
        float  metallic  = float((inst.flagsAndMaterial >> 16u) & 0xFFu) / 255.0f;
        uint   matType   = (inst.flagsAndMaterial >> 24u) & 0xFFu;

        mat.base         = baseCol.rgb;
        mat.rough        = clamp(roughness, 0.02f, 1.0f);
        mat.metal        = saturate(metallic);
        mat.ior          = 1.5f;
        mat.transmission = (matType == 1u) ? 0.85f : 0.0f;
        mat.sss          = (matType == 2u) ? 0.85f : 0.0f;
    }

    uint mode = gFrame.counts.z;
    if (mode == 2u) {
        mat.base         = hashColor(instIdx * 131u + localMeshlet + 17u);
        mat.rough        = 0.45f;
        mat.metal        = 0.05f;
        mat.transmission = 0.0f;
        mat.sss          = 0.0f;
        emissive         = float3(0, 0, 0);
        ao               = 1.0f;
    }

    float3 lit = evalStudioLighting(mat, posGpu, worldN, V, ao, emissive);
    float3 col = agxToneMap(lit);

    if (mode == 11u) {
        colorOut[px]  = float4(blendWorldGrid(bg, pixelCenter, 0.0f), 1.0f);
        motionOut[px] = motionUv;
        return;
    }

    // Uniform-gated curvature branch: skipped across the entire wave on ordinary 500k Solid/Wire frames!
    if (mode == 4u || (gFrame.bindless3.w & kFrameFlagHasActiveCurv) != 0u) {
        bool entCurvBend  = (inst.flagsAndMaterial & kEntityCurvatureBend) != 0u;
        bool entCurvGauss = (inst.flagsAndMaterial & kEntityCurvatureGaussian) != 0u;
        bool triCurvAllowed = ((mesh.lod1CountAndFlags & kMeshHasCurvatureMaskFlag) == 0u) ||
                              ((packedTri & kTriCurvatureMaskBit) != 0u);
        if (mode == 4u || ((mode == 0u || mode == 1u || mode == 8u) && (entCurvBend || entCurvGauss) && triCurvAllowed)) {
            col = evalCurvatureColor(v0.pos, v1.pos, v2.pos, n0, n1, n2, inst, mesh, worldN, V, entCurvGauss && mode != 4u);
        }
    }

    // Per-vertex Soft Selection surface heatmap (uniform-gated: 0 cost when soft selection is inactive!)
    if ((gFrame.bindless3.w & kFrameFlagHasSoftSelection) != 0u &&
        (mesh.lod1CountAndFlags & kMeshHasSoftWeightsFlag) != 0u) {
        float w0 = float(v0.pad & 0xFFFFu) * (1.0f / 65535.0f);
        float w1 = float(v1.pad & 0xFFFFu) * (1.0f / 65535.0f);
        float w2 = float(v2.pad & 0xFFFFu) * (1.0f / 65535.0f);
        float sw = saturate(w0 * bd.lambda.x + w1 * bd.lambda.y + w2 * bd.lambda.z);
        if (sw > 0.005f) {
            float3 heat = (sw < 0.5f)
                ? lerp(float3(0.18f, 0.45f, 1.00f), float3(1.00f, 0.65f, 0.08f), sw * 2.0f)
                : lerp(float3(1.00f, 0.65f, 0.08f), float3(1.00f, 0.14f, 0.12f), (sw - 0.5f) * 2.0f);
            col = lerp(col, heat, saturate(0.22f + sw * 0.62f));
        }
    }

    // Pure Wireframe / Pure Isoparms: background + grid (true see-through edges rendered in dedicated 1px Line-List pass!)
    if (mode == 7u || mode == 9u) {
        colorOut[px]  = float4(blendWorldGrid(bg, pixelCenter, 0.0f), 1.0f);
        motionOut[px] = motionUv;
        return;
    }

    // Solid + Wire / Solid + Isoparms analytic edges (matches index.html polygonWireLayer contract:
    // chooses dark/light ink from unlit albedo, smoothly modulates displayed surface colour and
    // attenuates closely spaced triangles using physical-pixel barycentric derivatives!)
    if (mode == 1u || (mode == 8u && (packedTri & kTriHasEdgeMaskBit) == 0u)) {
        bool isIsoMode = (mode == 8u);
        float3 span   = max(abs(bd.ddx), abs(bd.ddy));
        float3 distPx = abs(bd.lambda) / max(span, float3(1e-20f, 1e-20f, 1e-20f));
        if (isIsoMode && (v0.edgeFlags | v1.edgeFlags | v2.edgeFlags) != 0u) {
            if ((v1.edgeFlags & v2.edgeFlags) == 0u) distPx.x = 2.0f;
            if ((v2.edgeFlags & v0.edgeFlags) == 0u) distPx.y = 2.0f;
            if ((v0.edgeFlags & v1.edgeFlags) == 0u) distPx.z = 2.0f;
        }
        float coverage = saturate(2.5f - 2.0f * min(distPx.x, min(distPx.y, distPx.z)));
        if (coverage > 0.0f) {
            float frequency = max(span.x, max(span.y, span.z));
            float strength  = coverage * (1.0f - 0.55f * saturate(1.5f * frequency - 0.5f));
            const float3 kWireLuma = float3(0.2126f, 0.7152f, 0.0722f);
            bool   lightWire = dot(mat.base, kWireLuma) < 0.09f;
            float3 display   = saturate(col);
            float  luma      = dot(display, kWireLuma);
            float  ink       = lightWire ? 1.0f : 0.0f;
            float  amount    = (0.073f + 0.035f * luma) / max(abs(ink - luma), 0.2f);
            float3 stroke    = lerp(display, float3(ink, ink, ink), amount);
            col = lerp(col, stroke, strength);
        }
    } else if (mode == 3u) {
        col = float3(abs(motionUv) * 25.0f, 0.08f);
    }

    col = blendWorldGrid(col, pixelCenter, depthRevZ);

    colorOut[px]  = float4(col, 1.0f);
    motionOut[px] = motionUv;
}

// =============================================================================
// WBOIT Composite Compute Shader (blends multi-layer wboitAccum + wboitReveal over colorOut)
// =============================================================================

struct WboitCompositePush {
    uint accumSrv;
    uint revealSrv;
    uint colorUav;
    uint pad;
};
ConstantBuffer<WboitCompositePush> gWboitPush : register(b0);

[shader("compute")]
[numthreads(8, 8, 1)]
void csWboitComposite(uint3 dtid : SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= uint(gFrame.viewportSize.x) || px.y >= uint(gFrame.viewportSize.y)) return;

    Texture2D<float4>   accumTex  = ResourceDescriptorHeap[gWboitPush.accumSrv];
    Texture2D<float>    revealTex = ResourceDescriptorHeap[gWboitPush.revealSrv];
    RWTexture2D<float4> colorOut  = ResourceDescriptorHeap[gWboitPush.colorUav];

    float reveal = revealTex.Load(int3(px, 0));
    if (reveal >= 0.9999f) return;

    float4 accum = accumTex.Load(int3(px, 0));
    float3 avgColor = accum.rgb / max(accum.a, 1e-4f);
    float3 dstColor = colorOut[px].rgb;
    float3 blended  = avgColor * (1.0f - reveal) + dstColor * reveal;
    colorOut[px] = float4(blended, 1.0f);
}

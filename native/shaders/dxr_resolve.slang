#include "common.slang"

// DXR Path Tracer Post-Processing:
// 1. csPtAtrousDenoise: Edge-stopping 5x5 A-Trous spatial denoiser for Progressive Fallback at low SPP (1..16 spp)
// 2. csPtResolveOverlay: AgX tonemapping (shared/frame_pbr.slang) + Modeling Overlays
//    (Render+Wire analytic wireframe, Selection/Hover rim, CAD World Grid) directly over Path Traced / DLSS-RR output
//    without ever restarting accumulation on cursor movement!

struct ResolvePush {
    uint  hdrInputSrv;       // DLSS-RR denoised HDR OR Progressive/A-Trous HDR
    uint  normalRoughSrv;
    uint  ptDepthSrv;
    uint  diffAlbedoSrv;
    uint  dstUav;            // A-Trous output OR final targets.colorTex (R8G8B8A8_UNORM)
    uint  inW;
    uint  inH;
    uint  outW;
    uint  outH;
    uint  stepSize;          // A-Trous step (1, 2, 4) or overlay flags in Resolve: bit0=wire, bit1=grid
    uint  accumSamples;      // Current progressive sample count (0 if DLSS-RR active)
    uint  flags;             // bit0 = applyExposure/AgX, bit1 = showWire, bit2 = showGrid
};

[[vk::push_constant]] ConstantBuffer<ResolvePush> gRes : register(b0);

// --- Exact perspective-correct barycentrics for Render+Wire overlay (matches visbuf_shade.slang) ---
struct PtBaryDeriv {
    float3 lambda;
    float3 ddx;
    float3 ddy;
};

inline PtBaryDeriv ptComputeBarycentrics(float4 c0, float4 c1, float4 c2, float2 pixelNdc, float2 invScreenHalf) {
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

    PtBaryDeriv res;
    res.lambda.x = interpW * (invW.x + deltaV.x * ddx_.x + deltaV.y * ddy_.x);
    res.lambda.y = interpW * (0.0f   + deltaV.x * ddx_.y + deltaV.y * ddy_.y);
    res.lambda.z = interpW * (0.0f   + deltaV.x * ddx_.z + deltaV.y * ddy_.z);

    float2 scale = invScreenHalf * 2.0f;
    res.ddx = (ddx_ * interpW - res.lambda * (ddxSum * interpW)) * scale.x;
    res.ddy = (ddy_ * interpW - res.lambda * (ddySum * interpW)) * (-scale.y);
    return res;
}

inline float3 ptBlendWorldGrid(float3 baseColor, float2 pixelCenter, float sceneDepthRevZ) {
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
        float pxWorld = max((2.0f / max(gFrame.projParams.y, 1e-6f)) * gFrame.viewportSize.w, 1e-5f);

        float targetStep = max(pxWorld * 24.0f, 1e-4f);
        float exp10 = floor(log2(targetStep) / log2(10.0f));
        float minorStep = pow(10.0f, exp10);
        float majorStep = minorStep * 10.0f;

        float2 gMin = abs(frac(coord2 / minorStep - 0.5f) - 0.5f) * (minorStep / pxWorld);
        float  lMin = 1.0f - saturate(min(gMin.x, gMin.y));
        float2 gMaj = abs(frac(coord2 / majorStep - 0.5f) - 0.5f) * (majorStep / pxWorld);
        float  lMaj = 1.0f - saturate(min(gMaj.x, gMaj.y));

        float3 col = baseColor;
        col = lerp(col, float3(0.45f, 0.48f, 0.51f), lMin * 0.12f);
        col = lerp(col, float3(0.45f, 0.48f, 0.51f), lMaj * 0.24f);

        float axA = 1.0f - saturate(abs(coord2.y) / (pxWorld * 1.15f));
        float axB = 1.0f - saturate(abs(coord2.x) / (pxWorld * 1.15f));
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

    float pxWorld = max(dist * gFrame.viewportSize.w * 2.0f * tan(gFrame.prevCameraOffsetGpuOrigin.w * 0.5f), 1e-4f);
    float2 g1  = abs(frac(worldXZ - 0.5f) - 0.5f) / pxWorld;
    float  l1  = 1.0f - saturate(min(g1.x, g1.y));
    float2 g10 = abs(frac(worldXZ * 0.1f - 0.5f) - 0.5f) / (pxWorld * 0.1f);
    float  l10 = 1.0f - saturate(min(g10.x, g10.y));

    float3 col = baseColor;
    col = lerp(col, float3(0.24f, 0.26f, 0.29f), l1 * 0.25f * fade * saturate(1.0f - pxWorld * 2.0f));
    col = lerp(col, float3(0.34f, 0.37f, 0.42f), l10 * 0.45f * fade);

    float axX = 1.0f - saturate(abs(worldXZ.y) / (pxWorld * 1.4f));
    float axZ = 1.0f - saturate(abs(worldXZ.x) / (pxWorld * 1.4f));
    col = lerp(col, float3(0.85f, 0.25f, 0.28f), axX * 0.78f * fade);
    col = lerp(col, float3(0.24f, 0.48f, 0.90f), axZ * 0.78f * fade);
    return col;
}

// --- Edge-Stopping 5x5 A-Trous Spatial Denoiser (Progressive Fallback for 1..16 spp) ---
[shader("compute")]
[numthreads(8, 8, 1)]
void csPtAtrousDenoise(uint3 dtid : SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= gRes.inW || px.y >= gRes.inH) return;

    Texture2D<float4>   srcTex    = ResourceDescriptorHeap[gRes.hdrInputSrv];
    Texture2D<float4>   normTex   = ResourceDescriptorHeap[gRes.normalRoughSrv];
    Texture2D<float>    depthTex  = ResourceDescriptorHeap[gRes.ptDepthSrv];
    Texture2D<float4>   albedoTex = ResourceDescriptorHeap[gRes.diffAlbedoSrv];
    RWTexture2D<float4> dstTex    = ResourceDescriptorHeap[gRes.dstUav];

    float4 center = srcTex.Load(int3(px, 0));
    float  cDepth = depthTex.Load(int3(px, 0));
    if (cDepth <= 1e-6f || gRes.accumSamples >= 24u) {
        dstTex[px] = center;
        return;
    }

    float4 cNR   = normTex.Load(int3(px, 0));
    float3 cNorm = cNR.xyz;
    float3 cAlb  = albedoTex.Load(int3(px, 0)).rgb;
    float  cLum  = frameLuminance(center.rgb);

    // Filter strength tapers off smoothly as progressive samples accumulate toward ground truth
    float sigmaColor = lerp(0.55f, 0.08f, saturate(float(gRes.accumSamples - 1u) / 20.0f));
    const float kernel[3] = {1.0f, 2.0f / 3.0f, 1.0f / 6.0f};
    int step = int(max(gRes.stepSize, 1u));

    float3 sumCol = center.rgb;
    float  sumW   = 1.0f;

    [unroll]
    for (int dy = -2; dy <= 2; ++dy) {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int2 sp = clamp(int2(px) + int2(dx, dy) * step, int2(0, 0), int2(int(gRes.inW) - 1, int(gRes.inH) - 1));
            float sDepth = depthTex.Load(int3(sp, 0));
            if (sDepth <= 1e-6f) continue;

            float4 sNR   = normTex.Load(int3(sp, 0));
            float3 sCol  = srcTex.Load(int3(sp, 0)).rgb;
            float3 sAlb  = albedoTex.Load(int3(sp, 0)).rgb;

            float wDepth = exp(-abs(cDepth - sDepth) / max(cDepth * 0.04f, 1e-5f));
            float wNorm  = pow(max(0.0f, dot(cNorm, sNR.xyz)), 48.0f);
            float wAlb   = exp(-dot(cAlb - sAlb, cAlb - sAlb) * 18.0f);
            float wLum   = exp(-abs(cLum - frameLuminance(sCol)) / max(sigmaColor * (1.0f + cLum), 1e-4f));
            float w      = kernel[abs(dx)] * kernel[abs(dy)] * wDepth * wNorm * wAlb * wLum;

            sumCol += sCol * w;
            sumW   += w;
        }
    }

    dstTex[px] = float4(sumCol / max(sumW, 1e-5f), center.a);
}

// --- Final AgX Tonemap + Modeling Overlay Compositor (Wireframe / Selection Rim / World Grid) ---
[shader("compute")]
[numthreads(8, 8, 1)]
void csPtResolveOverlay(uint3 dtid : SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= gRes.outW || px.y >= gRes.outH) return;

    Texture2D<float4>   hdrTex   = ResourceDescriptorHeap[gRes.hdrInputSrv];
    RWTexture2D<float4> colorOut = ResourceDescriptorHeap[gRes.dstUav];

    float2 pixelCenter = float2(px) + 0.5f;
    float2 uv          = pixelCenter / float2(float(gRes.outW), float(gRes.outH));

    // Exact 1:1 Load when output matches HDR buffer, bilinear when upscaling fallback
    float3 hdr;
    if (gRes.inW == gRes.outW && gRes.inH == gRes.outH) {
        hdr = hdrTex.Load(int3(px, 0)).rgb;
    } else {
        hdr = hdrTex.SampleLevel(gSampLinearClamp, uv, 0.0f).rgb;
    }

    if (any(isnan(hdr)) || any(isinf(hdr))) hdr = float3(0.0f, 0.0f, 0.0f);
    float3 col = agxToneMap(max(hdr, float3(0.0f, 0.0f, 0.0f)));

    bool showWire = (gRes.flags & 2u) != 0u;
    bool showGrid = (gRes.flags & 4u) != 0u;
    bool showIso  = (gRes.flags & 8u) != 0u;

    // Composite Modeling Overlays from VisBuf + Depth without restarting Path Tracer accumulation!
    if (gFrame.bindless1.w != kInvalidVisId && gFrame.bindless2.x != kInvalidVisId) {
        Texture2D<uint2> visBuf   = ResourceDescriptorHeap[gFrame.bindless1.w];
        Texture2D<float> depthBuf = ResourceDescriptorHeap[gFrame.bindless2.x];

        uint2 vis = visBuf.Load(int3(px, 0));
        float depthRevZ = depthBuf.Load(int3(px, 0));
        uint rawVisX = vis.x & 0x7FFFFFFFu;

        if (rawVisX != 0u) {
            uint instIdx      = rawVisX - 1u;
            uint localMeshlet = vis.y >> 8u;
            uint localTri     = vis.y & 0xFFu;

            StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
            GpuInstanceData inst = instances[instIdx];

            bool isSelected = (inst.flagsAndMaterial & kEntitySelected) != 0u;
            bool isHovered  = (inst.flagsAndMaterial & kEntityHovered)  != 0u;

            if (showWire || showIso || isSelected || isHovered) {
                StructuredBuffer<GpuMeshDesc> meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
                StructuredBuffer<GpuVertex>   vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
                StructuredBuffer<GpuMeshlet>  meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
                StructuredBuffer<uint>        meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
                StructuredBuffer<uint>        meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

                GpuMeshDesc mesh = meshes[inst.meshIndex];
                GpuMeshlet  ml   = meshlets[mesh.meshletBase + localMeshlet];
                uint packedTri   = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + localTri];
                uint i0 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + (packedTri & kTriIdxMask)];
                uint i1 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 8u) & kTriIdxMask)];
                uint i2 = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + ((packedTri >> 16u) & kTriIdxMask)];

                GpuVertex v0 = vertices[mesh.vertexBase + i0];
                GpuVertex v1 = vertices[mesh.vertexBase + i1];
                GpuVertex v2 = vertices[mesh.vertexBase + i2];

                float3 p0Rel = transformPointGpuOrigin(inst, v0.pos) - gFrame.cameraOffsetGpuOrigin.xyz;
                float3 p1Rel = transformPointGpuOrigin(inst, v1.pos) - gFrame.cameraOffsetGpuOrigin.xyz;
                float3 p2Rel = transformPointGpuOrigin(inst, v2.pos) - gFrame.cameraOffsetGpuOrigin.xyz;

                float4 c0 = mul(gFrame.viewProjCameraRel, float4(p0Rel, 1.0f));
                float4 c1 = mul(gFrame.viewProjCameraRel, float4(p1Rel, 1.0f));
                float4 c2 = mul(gFrame.viewProjCameraRel, float4(p2Rel, 1.0f));

                float2 pixelNdc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
                PtBaryDeriv bd = ptComputeBarycentrics(c0, c1, c2, pixelNdc, gFrame.viewportSize.zw);

                if (showWire || showIso) {
                    float3 span   = max(abs(bd.ddx), abs(bd.ddy));
                    float3 distPx = abs(bd.lambda) / max(span, float3(1e-20f, 1e-20f, 1e-20f));
                    bool   isClassifiedCage = false;
                    if (showIso && !showWire) {
                        if ((packedTri & kTriHasEdgeMaskBit) != 0u) {
                            isClassifiedCage = true;
                            if ((packedTri & kTriEdgeBcBit) == 0u) distPx.x = 2.0f;
                            if ((packedTri & kTriEdgeCaBit) == 0u) distPx.y = 2.0f;
                            if ((packedTri & kTriEdgeAbBit) == 0u) distPx.z = 2.0f;
                        } else if ((v0.edgeFlags | v1.edgeFlags | v2.edgeFlags) != 0u) {
                            isClassifiedCage = true;
                            if ((v1.edgeFlags & v2.edgeFlags) == 0u) distPx.x = 2.0f;
                            if ((v2.edgeFlags & v0.edgeFlags) == 0u) distPx.y = 2.0f;
                            if ((v0.edgeFlags & v1.edgeFlags) == 0u) distPx.z = 2.0f;
                        }
                    }
                    float coverage = saturate(2.5f - 2.0f * min(distPx.x, min(distPx.y, distPx.z)));
                    if (coverage > 0.0f) {
                        if (isClassifiedCage) {
                            col = lerp(col, float3(0.18095f, 0.3542f, 0.4158f), coverage);
                        } else {
                            float frequency = max(span.x, max(span.y, span.z));
                            float alpha     = coverage * (1.0f - 0.55f * saturate(1.5f * frequency - 0.5f)) * 0.46f;
                            col = lerp(col, float3(0.05f, 0.06f, 0.08f), alpha);
                        }
                    }
                }

                if (isSelected || isHovered) {
                    float3 posRel = p0Rel * bd.lambda.x + p1Rel * bd.lambda.y + p2Rel * bd.lambda.z;
                    float3 n0 = unpackOctNormal(v0.octNormal);
                    float3 n1 = unpackOctNormal(v1.octNormal);
                    float3 n2 = unpackOctNormal(v2.octNormal);
                    float3 worldN = transformNormalWorld(inst, normalize(n0 * bd.lambda.x + n1 * bd.lambda.y + n2 * bd.lambda.z));
                    float3 V = normalize(-posRel);
                    if (dot(worldN, V) < 0.0f) worldN = -worldN;
                    float rim = pow(1.0f - saturate(dot(worldN, V)), 2.6f);
                    if (isSelected) col = lerp(col, float3(0.26f, 0.78f, 1.0f), 0.035f + rim * 0.34f);
                    else            col = lerp(col, float3(1.0f, 0.78f, 0.28f), 0.025f + rim * 0.22f);
                }
            }
        }

        if (showGrid) {
            col = ptBlendWorldGrid(col, pixelCenter, depthRevZ);
        }
    }

    colorOut[px] = float4(col, 1.0f);
}

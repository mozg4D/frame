#include "common.slang"

// DXR Path Tracer Post-Processing:
// 1. csPtAtrousDenoise: Albedo-demodulated 3-pass (step=1,2,4) B-spline 5x5 A-Trous spatial denoiser
//    with exact 3D plane-distance, normal, roughness & luminance edge-stopping (1..24 spp progressive fallback)
// 2. csPtResolveOverlay: AgX tonemapping (shared/frame_pbr.slang) + Modeling Overlays
//    (Render+Wire / Render+Iso analytic wireframe, CAD World Grid) + 8-bit anti-banding IGN dither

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
    uint  stepSize;          // A-Trous step (1, 2, 4)
    uint  accumSamples;      // Current progressive sample count (0 if DLSS-RR active)
    uint  flags;             // A-Trous: bit0=demodulate, bit1=remodulate | Resolve: bit0=AgX, bit1=wire, bit2=grid, bit3=iso
};

[[vk::push_constant]] ConstantBuffer<ResolvePush> gRes : register(b0);

inline float3 ptReconstructPosRel(int2 p, float revZ, float2 invSize) {
    float2 uv  = (float2(p) + 0.5f) * invSize;
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 w   = mul(gFrame.invViewProjCameraRel, float4(ndc, revZ, 1.0f));
    return w.xyz / max(abs(w.w), 1e-7f);
}

// --- Albedo-Demodulated 3D Plane-Distance 5x5 B-Spline A-Trous Spatial Denoiser ---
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
    if (cDepth <= 1e-6f || gRes.accumSamples > 24u) {
        dstTex[px] = center;
        return;
    }

    bool demodIn  = (gRes.flags & 1u) != 0u;
    bool remodOut = (gRes.flags & 2u) != 0u;

    float2 invRes = float2(1.0f / float(max(gRes.inW, 1u)), 1.0f / float(max(gRes.inH, 1u)));
    float4 cNR    = normTex.Load(int3(px, 0));
    float3 cNorm  = cNR.xyz;
    float  cRough = cNR.w;
    float3 cAlb   = albedoTex.Load(int3(px, 0)).rgb;
    float3 cMod   = cAlb + float3(0.06f, 0.06f, 0.06f);
    float3 cVal   = demodIn ? (center.rgb / cMod) : center.rgb;
    float  cLum   = frameLuminance(cVal);
    float3 cPos   = ptReconstructPosRel(int2(px), cDepth, invRes);
    float  cScale = max(isOrthoCamera() ? (2.0f / max(gFrame.projParams.y, 1e-4f)) : length(cPos), 1e-3f);

    // Filter strength tapers smoothly toward unbiased ground truth as progressive SPP rises
    float tSpp       = saturate(float(gRes.accumSamples - 1u) / 22.0f);
    float sigmaColor = lerp(0.85f, 0.12f, tSpp);
    float invPlane   = 1.0f / max(cScale * lerp(0.016f, 0.006f, tSpp), 1e-5f);
    const float kernel[3] = {3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 16.0f};
    int step = int(max(gRes.stepSize, 1u));

    float  centerK = kernel[0] * kernel[0];
    float3 sumCol  = cVal * centerK;
    float  sumW    = centerK;

    [unroll]
    for (int dy = -2; dy <= 2; ++dy) {
        [unroll]
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int2 sp = clamp(int2(px) + int2(dx, dy) * step, int2(0, 0), int2(int(gRes.inW) - 1, int(gRes.inH) - 1));
            float sDepth = depthTex.Load(int3(sp, 0));
            if (sDepth <= 1e-6f) continue;

            float4 sNR  = normTex.Load(int3(sp, 0));
            float3 sAlb = albedoTex.Load(int3(sp, 0)).rgb;
            float3 sRaw = srcTex.Load(int3(sp, 0)).rgb;
            float3 sVal = demodIn ? (sRaw / (sAlb + float3(0.06f, 0.06f, 0.06f))) : sRaw;
            float3 sPos = ptReconstructPosRel(sp, sDepth, invRes);

            float planeDist = abs(dot(cNorm, sPos - cPos)) * invPlane;
            float wPlane    = exp(-planeDist);
            float wNorm     = pow(max(0.0f, dot(cNorm, sNR.xyz)), 48.0f);
            float wRough    = exp(-abs(cRough - sNR.w) * 6.0f);
            float wAlb      = exp(-dot(cAlb - sAlb, cAlb - sAlb) * 16.0f);
            float wLum      = exp(-abs(cLum - frameLuminance(sVal)) / max(sigmaColor * (0.35f + cLum), 1e-4f));
            float w         = kernel[abs(dx)] * kernel[abs(dy)] * wPlane * wNorm * wRough * wAlb * wLum;

            sumCol += sVal * w;
            sumW   += w;
        }
    }

    float3 outVal = sumCol / max(sumW, 1e-5f);
    if (remodOut) outVal *= cMod;
    dstTex[px] = float4(outVal, center.a);
}

// --- Final AgX Tonemap + Modeling Overlay Compositor (Wireframe / Isoparms / World Grid) ---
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
    float3 hdr = (gRes.inW == gRes.outW && gRes.inH == gRes.outH)
        ? hdrTex.Load(int3(px, 0)).rgb
        : hdrTex.SampleLevel(gSampLinearClamp, uv, 0.0f).rgb;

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

        bool ptNearOccluded = false;
        if (gRes.ptDepthSrv != kInvalidVisId) {
            Texture2D<float> ptDepthTex = ResourceDescriptorHeap[gRes.ptDepthSrv];
            float ptDepth = (gRes.inW == gRes.outW && gRes.inH == gRes.outH)
                ? ptDepthTex.Load(int3(px, 0))
                : ptDepthTex.SampleLevel(gSampLinearClamp, uv, 0.0f);
            if (ptDepth >= 0.9999f && depthRevZ < 0.995f) {
                ptNearOccluded = true;
            }
        }

        if (rawVisX != 0u && !ptNearOccluded && (showWire || showIso)) {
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
            GpuMeshDesc     mesh = meshes[inst.meshIndex];
            GpuMeshlet      ml   = meshlets[mesh.meshletBase + localMeshlet];
            uint packedTri       = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + localTri];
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
            BaryDeriv bd = computeBarycentrics(c0, c1, c2, pixelNdc, gFrame.viewportSize.zw);

            float3 span   = max(abs(bd.ddx), abs(bd.ddy));
            float3 distPx = abs(bd.lambda) / max(span, float3(1e-20f, 1e-20f, 1e-20f));
            bool   hasCageMask = ((packedTri & kTriHasEdgeMaskBit) != 0u) || ((v0.edgeFlags | v1.edgeFlags | v2.edgeFlags) != 0u);
            float  cageCov = 0.0f;
            if (hasCageMask && (showIso || showWire)) {
                float3 cDist = distPx;
                if ((packedTri & kTriHasEdgeMaskBit) != 0u) {
                    if ((packedTri & kTriEdgeBcBit) == 0u) cDist.x = 2.0f;
                    if ((packedTri & kTriEdgeCaBit) == 0u) cDist.y = 2.0f;
                    if ((packedTri & kTriEdgeAbBit) == 0u) cDist.z = 2.0f;
                } else {
                    if ((v1.edgeFlags & v2.edgeFlags) == 0u) cDist.x = 2.0f;
                    if ((v2.edgeFlags & v0.edgeFlags) == 0u) cDist.y = 2.0f;
                    if ((v0.edgeFlags & v1.edgeFlags) == 0u) cDist.z = 2.0f;
                }
                cageCov = saturate(2.5f - 2.0f * min(cDist.x, min(cDist.y, cDist.z)));
            }
            if (showWire || !hasCageMask) {
                Texture2D<float4> diffAlbTex = ResourceDescriptorHeap[gRes.diffAlbedoSrv];
                float3 albSample = (gRes.inW == gRes.outW && gRes.inH == gRes.outH)
                    ? diffAlbTex.Load(int3(px, 0)).rgb
                    : diffAlbTex.SampleLevel(gSampLinearClamp, uv, 0.0f).rgb;
                col = applyPlainWireStroke(col, albSample, distPx, span);
            }
            if (cageCov > 0.0f) {
                float3 baseSrgb = float3(0.5f, 0.5f, 0.5f);
                if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u && gFrame.bindless3.x != kInvalidVisId) {
                    uint mid = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
                    if (mid < gFrame.bindless3.z) {
                        StructuredBuffer<GpuMaterial> mats = ResourceDescriptorHeap[gFrame.bindless3.x];
                        baseSrgb = pow(saturate(mats[mid].baseColorAndEmissive.rgb), float3(1.0f / 2.2f, 1.0f / 2.2f, 1.0f / 2.2f));
                    }
                } else {
                    baseSrgb = unpackRgba8(inst.colorRgba8).rgb;
                }
                float3 isoCol = frameUnshadedLineTint(baseSrgb, inst.entityRaw);
                if ((inst.flagsAndMaterial & kEntitySelected) != 0u) {
                    isoCol = frameSelectedLineTint(isoCol);
                }
                col = lerp(col, isoCol, cageCov);
            }
        }

        if (showGrid && !ptNearOccluded) {
            col = blendWorldGrid(col, pixelCenter, depthRevZ, false);
        }
    }

    colorOut[px] = float4(applyDisplayDither8(col, px), 1.0f);
}

#include "common.slang"
#include "shared/frame_curvature.slang"

// Single-pass Visibility Buffer Shading Compute Shader:
// - Unified Shared Slang PBR GGX + Multi-Scattering + Smart Glass / Smart SSS + AgX (SYNC-003)
// - Full 20-parameter Frame Materials + SM 6.6 Bindless Textures + Per-Triangle K.faces masks
// - Authored face-varying UV & exact Frame Cubic Triplanar UV projection with analytic SampleGrad
// - Exact analytic perspective-correct barycentrics & physical-pixel wireframe derivatives
// - Live Weingarten Surface Curvature heatmap mode (shared/frame_curvature.slang)
// - Exact per-pixel Motion Vectors (DLSS-RR ready!)
// - Analytic Reverse-Z CAD World Grid & XYZ Axes

struct BaryDeriv {
    float3 lambda;
    float3 ddx;
    float3 ddy;
};

// Exact perspective-correct barycentrics + screen-space derivatives in NDC space (Schultz / Hable VisBuf derivation)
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

    // Convert derivatives from NDC units to 1-pixel steps
    float2 scale = invScreenHalf * 2.0f; // 2/W, -2/H
    res.ddx = (ddx_ * interpW - res.lambda * (ddxSum * interpW)) * scale.x;
    res.ddy = (ddy_ * interpW - res.lambda * (ddySum * interpW)) * (-scale.y);
    return res;
}

// --- Frame Cubic Triplanar UV Projection (exact match to index.html lines 35535-35547) ---
inline float3 cubeWeights(float3 n) {
    float3 a = abs(normalize(n));
    float m = max(a.x, max(a.y, a.z));
    float3 w = smoothstep(float3(m - 0.025f, m - 0.025f, m - 0.025f), float3(m, m, m), a);
    return w / max(w.x + w.y + w.z, 1e-6f);
}

inline float2 cubeAxisUV(float3 p, float3 n, uint axis) {
    if (axis == 0u) return float2(n.x < 0.0f ? p.z : -p.z, -p.y) + 0.5f;
    if (axis == 1u) return float2(p.x, n.y < 0.0f ? -p.z : p.z) + 0.5f;
    return float2(n.z < 0.0f ? -p.x : p.x, -p.y) + 0.5f;
}

inline float2 cubeAxisUVDeriv(float3 dp, float3 n, uint axis) {
    if (axis == 0u) return float2(n.x < 0.0f ? dp.z : -dp.z, -dp.y);
    if (axis == 1u) return float2(dp.x, n.y < 0.0f ? -dp.z : dp.z);
    return float2(n.z < 0.0f ? -dp.x : dp.x, -dp.y);
}

inline float3 srgbToLinear(float3 c) {
    return pow(max(c, float3(0.0f, 0.0f, 0.0f)), float3(2.2f, 2.2f, 2.2f));
}

inline float mapChannel(float4 s, uint ch) {
    if (ch == 0u) return s.r;
    if (ch == 1u) return s.g;
    if (ch == 2u) return s.b;
    if (ch == 3u) return s.a;
    return dot(s.rgb, float3(0.299f, 0.587f, 0.114f)) * s.a;
}

inline float4 sampleBindlessRaw(uint srvIdx, bool hasUv, float2 uv, float2 uvDdx, float2 uvDdy,
                                float3 localP, float3 localPDdx, float3 localPDdy, float3 localN) {
    Texture2D<float4> tex = ResourceDescriptorHeap[srvIdx];
    if (hasUv) {
        return tex.SampleGrad(gSampLinearWrap, uv, uvDdx, uvDdy);
    }
    float3 w = cubeWeights(localN);
    float4 acc = float4(0, 0, 0, 0);
    [unroll]
    for (uint axis = 0u; axis < 3u; ++axis) {
        float wa = (axis == 0u) ? w.x : ((axis == 1u) ? w.y : w.z);
        if (wa > 0.0005f) {
            float2 cuv = cubeAxisUV(localP, localN, axis);
            float2 cdx = cubeAxisUVDeriv(localPDdx, localN, axis);
            float2 cdy = cubeAxisUVDeriv(localPDdy, localN, axis);
            acc += tex.SampleGrad(gSampLinearWrap, cuv, cdx, cdy) * wa;
        }
    }
    return acc;
}

inline float4 sampleBindlessColor(uint srvIdx, bool hasUv, float2 uv, float2 uvDdx, float2 uvDdy,
                                  float3 localP, float3 localPDdx, float3 localPDdy, float3 localN) {
    float4 s = sampleBindlessRaw(srvIdx, hasUv, uv, uvDdx, uvDdy, localP, localPDdx, localPDdy, localN);
    return float4(srgbToLinear(s.rgb), s.a);
}

inline float3 perturbWorldNormal(float3 N, float3 pDdx, float3 pDdy, float2 uvDdx, float2 uvDdy, float3 q, float strength) {
    float det = uvDdx.x * uvDdy.y - uvDdx.y * uvDdy.x;
    if (abs(det) < 1e-12f) return N;
    float invDet = rcp(det);
    float3 t = (pDdx * uvDdy.y - pDdy * uvDdx.y) * invDet;
    float3 b = (pDdy * uvDdx.x - pDdx * uvDdy.x) * invDet;
    float3 tang = t - N * dot(N, t);
    if (dot(tang, tang) < 1e-20f) return N;
    float3 T = normalize(tang);
    float3 B = cross(N, T) * (dot(cross(N, T), b) > 0.0f ? 1.0f : -1.0f);
    return normalize(T * (q.x * strength) + B * (q.y * strength) + N * q.z);
}

inline float3 sampleBindlessNormal(uint srvIdx, float3 worldN, bool hasUv,
                                   float2 uv, float2 uvDdx, float2 uvDdy,
                                   float3 localP, float3 localPDdx, float3 localPDdy, float3 localN,
                                   float3 worldPDdx, float3 worldPDdy,
                                   float strength, float normalY) {
    Texture2D<float4> tex = ResourceDescriptorHeap[srvIdx];
    if (hasUv) {
        float3 q = (tex.SampleGrad(gSampLinearWrap, uv, uvDdx, uvDdy).rgb * 2.0f - 1.0f) * float3(1.0f, normalY, 1.0f);
        return perturbWorldNormal(worldN, worldPDdx, worldPDdy, uvDdx, uvDdy, q, strength);
    }
    float3 w = cubeWeights(localN);
    float3 res = float3(0, 0, 0);
    [unroll]
    for (uint axis = 0u; axis < 3u; ++axis) {
        float wa = (axis == 0u) ? w.x : ((axis == 1u) ? w.y : w.z);
        if (wa > 0.0005f) {
            float2 cuv = cubeAxisUV(localP, localN, axis);
            float2 cdx = cubeAxisUVDeriv(localPDdx, localN, axis);
            float2 cdy = cubeAxisUVDeriv(localPDdy, localN, axis);
            float3 q = (tex.SampleGrad(gSampLinearWrap, cuv, cdx, cdy).rgb * 2.0f - 1.0f) * float3(1.0f, -normalY, 1.0f);
            res += perturbWorldNormal(worldN, worldPDdx, worldPDdy, cdx, cdy, q, strength) * wa;
        }
    }
    float len2 = dot(res, res);
    return len2 > 1e-12f ? (res * rsqrt(len2)) : worldN;
}

inline float3 evalStudioLighting(FrameMaterialParams mat, float3 posGpu, float3 N, float3 V, float ao, float3 emissive) {
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), mat.base, mat.metal);
    float3 R = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.001f);

    float3 total = float3(0.0f, 0.0f, 0.0f);
    uint lightCount = min(gFrame.bindless4.y, 16u);
    if (lightCount > 0u && gFrame.bindless4.x != kInvalidVisId) {
        StructuredBuffer<GpuSceneLight> lights = ResourceDescriptorHeap[gFrame.bindless4.x];
        for (uint li = 0u; li < lightCount; ++li) {
            GpuSceneLight gl = lights[li];
            if (gl.params.y < 0.5f) continue;
            float3 L;
            float atten = 1.0f;
            if (gl.posOrDirGpuOrigin.w < 0.5f) {
                L = normalize(gl.posOrDirGpuOrigin.xyz);
            } else {
                float3 toL = gl.posOrDirGpuOrigin.xyz - posGpu;
                float dist2 = max(dot(toL, toL), 1e-4f);
                L = toL * rsqrt(dist2);
                atten = rcp(1.0f + dist2 * 0.25f);
            }
            total += evalBrdfDirect(mat, N, V, L) * (gl.colorAndIntensity.rgb * gl.colorAndIntensity.w * atten);
        }
    } else {
        // Default 3 studio directional lights (Key warm, Rim cool, Fill subtle) using shared Frame BRDF
        const float3 L0 = normalize(float3( 0.55f,  0.78f,  0.42f));
        const float3 C0 = float3(2.35f, 2.28f, 2.18f);
        const float3 L1 = normalize(float3(-0.72f,  0.35f, -0.58f));
        const float3 C1 = float3(0.82f, 0.96f, 1.25f);
        const float3 L2 = normalize(float3( 0.10f, -0.85f,  0.45f));
        const float3 C2 = float3(0.32f, 0.35f, 0.40f);

        float3 dirs[3] = {L0, L1, L2};
        float3 cols[3] = {C0, C1, C2};
        [unroll]
        for (int i = 0; i < 3; ++i) {
            total += evalBrdfDirect(mat, N, V, dirs[i]) * cols[i];
        }
    }

    // Hemisphere / HDRI Environment diffuse + specular reflection (with Smart Glass Fresnel when transmissive)
    uint envWord = gFrame.bindless4.w;
    float3 envDiff = float3(0.0f, 0.0f, 0.0f);
    float3 envSpec = float3(0.0f, 0.0f, 0.0f);
    if (envWord == 0xFFFFFFFEu) {
        // Environment OFF: minimal studio bounce only so scene lights drive shading cleanly
        envDiff = float3(0.015f, 0.017f, 0.020f) * ao;
        envSpec = float3(0.012f, 0.014f, 0.018f) * ao;
    } else if (envWord < 0xFFFFFFFEu) {
        // Equirectangular HDRI / Image environment map (hardware mip sampling by roughness!)
        Texture2D<float4> envTex = ResourceDescriptorHeap[envWord];
        float2 uvD = float2(atan2(N.z, N.x) * (0.5f / FRAME_PI) + 0.5f, acos(clamp(N.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        float2 uvS = float2(atan2(R.z, R.x) * (0.5f / FRAME_PI) + 0.5f, acos(clamp(R.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        envDiff = envTex.SampleLevel(gSampLinearWrap, uvD, 5.0f).rgb * 0.65f * ao;
        envSpec = envTex.SampleLevel(gSampLinearWrap, uvS, mat.rough * 5.5f).rgb * (0.45f + 0.55f * ao);
    } else {
        float hemi = N.y * 0.5f + 0.5f;
        envDiff = lerp(float3(0.11f, 0.12f, 0.14f), float3(0.34f, 0.38f, 0.44f), hemi) * ao;
        float specHemi = saturate(R.y * 0.5f + 0.5f);
        envSpec = lerp(float3(0.08f, 0.09f, 0.11f), float3(0.52f, 0.58f, 0.68f), pow(specHemi, 2.0f)) * (0.35f + 0.65f * ao);
    }
    float3 Fenv = F0 + (max(float3(1.0f - mat.rough, 1.0f - mat.rough, 1.0f - mat.rough), F0) - F0) * pow(1.0f - NdotV, 5.0f);
    if (mat.transmission > 0.01f) {
        float fg = evalSmartGlassFresnel(NdotV, mat.ior, true, mat.isClosed);
        float3 transTint = lerp(float3(0.20f, 0.24f, 0.29f), mat.base, 0.35f) * (1.0f - fg);
        total += lerp(
            (1.0f - mat.metal) * mat.base * envDiff + Fenv * envSpec * (1.0f - mat.rough * 0.65f),
            transTint * (1.0f - mat.metal) + float3(fg, fg, fg) * envSpec * 1.4f,
            mat.transmission);
    } else {
        total += (1.0f - mat.metal) * mat.base * envDiff + Fenv * envSpec * (1.0f - mat.rough * 0.65f);
    }

    return total + emissive;
}

inline float3 blendWorldGrid(float3 baseColor, float2 pixelCenter, float sceneDepthRevZ) {
    float2 uv  = pixelCenter * gFrame.viewportSize.zw;
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    float4 pNear = mul(gFrame.invViewProjCameraRel, float4(ndc, 1.0f, 1.0f));
    float4 pFar  = mul(gFrame.invViewProjCameraRel, float4(ndc, 0.01f, 1.0f));
    float3 nearP = pNear.xyz / pNear.w;
    float3 farP  = pFar.xyz / pFar.w;
    float3 rayDir = normalize(farP - nearP);

    if (isOrthoCamera()) {
        // Adaptive Orthographic CAD Grid on canonical plane (Top: XZ, Front: YZ, Right: XY)
        // Drawn behind geometry (where sceneDepthRevZ == 0) for ultra-clean orthographic readability!
        if (sceneDepthRevZ > 0.0f) return baseColor;
        uint vk = cameraViewKind();
        float3 camWorld = gFrame.cameraWorldPosFrac.xyz;
        float3 pPlane = camWorld + nearP;
        float2 coord2 = (vk == 1u) ? pPlane.xz : ((vk == 2u) ? pPlane.zy : pPlane.xy);
        float pxWorld = max((2.0f / max(gFrame.projParams.y, 1e-6f)) * gFrame.viewportSize.w, 1e-5f);

        // Adaptive power-of-10 minor/major grid spacing (~14..140 px per cell)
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

    Texture2D<uint2>   visBuf    = ResourceDescriptorHeap[gFrame.bindless1.w];
    Texture2D<float>   depthBuf  = ResourceDescriptorHeap[gFrame.bindless2.x];
    RWTexture2D<float4> colorOut = ResourceDescriptorHeap[gFrame.bindless2.y];
    RWTexture2D<float2> motionOut = ResourceDescriptorHeap[gFrame.bindless2.z];

    uint2 vis = visBuf.Load(int3(px, 0));
    float depthRevZ = depthBuf.Load(int3(px, 0));
    float2 pixelCenter = float2(px) + 0.5f;
    float2 uv = pixelCenter * gFrame.viewportSize.zw;

    // Exact Frame HTML viewport background #101010 (16/255)
    float3 bg = float3(16.0f / 255.0f, 16.0f / 255.0f, 16.0f / 255.0f);

    bool transCompositePass = (gFrame.bindless3.w & 1u) != 0u;
    bool isTransPixel       = (vis.x & kVisTransparentBit) != 0u;
    uint rawVisX            = vis.x & 0x7FFFFFFFu;

    if (transCompositePass) {
        if (rawVisX == 0u || !isTransPixel) return; // Keep opaque shaded colorOut[px] untouched!
    } else if (rawVisX == 0u) {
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
    GpuMeshDesc     mesh = meshes[inst.meshIndex];
    GpuMeshlet      ml   = meshlets[mesh.meshletBase + localMeshlet];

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

    // Motion vector in UV space (ready for DLSS Ray Reconstruction / Super Resolution!)
    float3 prevPosRel = posGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
    float4 prevClip = mul(gFrame.prevViewProjCameraRel, float4(prevPosRel, 1.0f));
    float2 prevNdc  = prevClip.xy / max(abs(prevClip.w), 1e-6f);
    float2 prevUv   = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
    float2 motionUv = prevUv - uv;

    // Interpolate local & world normal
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
    if (dot(worldN, V) < 0.0f) worldN = -worldN; // Two-sided CAD safety

    // Resolve material: per-triangle K.faces mask -> instance materialId -> fast inline 500k path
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
        if (emmStrength > 0.0f) {
            emissive = mat.base * emmStrength;
        }

        if ((gm.flags.x & 1u) != 0u) {
            bool hasUv = (mesh.lod1CountAndFlags & kMeshHasAuthoredUvFlag) != 0u;
            float2 aUv  = v0.uv * bd.lambda.x + v1.uv * bd.lambda.y + v2.uv * bd.lambda.z;
            float2 uvDx = v0.uv * bd.ddx.x + v1.uv * bd.ddx.y + v2.uv * bd.ddx.z;
            float2 uvDy = v0.uv * bd.ddy.x + v1.uv * bd.ddy.y + v2.uv * bd.ddy.z;

            float3 localP   = v0.pos * bd.lambda.x + v1.pos * bd.lambda.y + v2.pos * bd.lambda.z;
            float3 localPDx = v0.pos * bd.ddx.x + v1.pos * bd.ddx.y + v2.pos * bd.ddx.z;
            float3 localPDy = v0.pos * bd.ddy.x + v1.pos * bd.ddy.y + v2.pos * bd.ddy.z;

            // Color map (slot 0)
            if (gm.mapSrv0.x != kInvalidVisId) {
                float4 cSample = sampleBindlessColor(gm.mapSrv0.x, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                mat.base *= cSample.rgb;
                if (gm.alphaNormalParams.x == 2.0f && cSample.a < gm.alphaNormalParams.y) {
                    mat.transmission = max(mat.transmission, 1.0f - cSample.a);
                } else if (gm.alphaNormalParams.x == 3.0f) {
                    mat.transmission = saturate(1.0f - (1.0f - mat.transmission) * cSample.a);
                }
            }
            // Opacity map (slot 1)
            if (gm.mapSrv0.y != kInvalidVisId) {
                float4 oSample = sampleBindlessRaw(gm.mapSrv0.y, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                float cov = mapChannel(oSample, gm.channels.x);
                mat.transmission = saturate(1.0f - (1.0f - mat.transmission) * cov);
            }
            // Emission map (slot 2)
            if (gm.mapSrv0.z != kInvalidVisId) {
                float4 eSample = sampleBindlessColor(gm.mapSrv0.z, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                emissive = eSample.rgb * max(emmStrength, 1.0f);
            }
            // Combined MetalRough map (slot 3: G=rough, B=metal)
            if (gm.mapSrv0.w != kInvalidVisId && (gm.mapSrv1.x == kInvalidVisId || gm.mapSrv1.y == kInvalidVisId)) {
                float4 mr = sampleBindlessRaw(gm.mapSrv0.w, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                if (gm.mapSrv1.x == kInvalidVisId) mat.rough = clamp(mat.rough * mr.g, 0.02f, 1.0f);
                if (gm.mapSrv1.y == kInvalidVisId) mat.metal = saturate(mat.metal * mr.b);
            }
            // Separate Roughness map (slot 4)
            if (gm.mapSrv1.x != kInvalidVisId) {
                float4 rSample = sampleBindlessRaw(gm.mapSrv1.x, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                mat.rough = clamp(mat.rough * mapChannel(rSample, gm.channels.y), 0.02f, 1.0f);
            }
            // Separate Metallic map (slot 5)
            if (gm.mapSrv1.y != kInvalidVisId) {
                float4 mSample = sampleBindlessRaw(gm.mapSrv1.y, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                mat.metal = saturate(mat.metal * mapChannel(mSample, gm.channels.z));
            }
            // Normal map & Height Bump (slot 6)
            float bumpStrength = max(gm.surfaceParams.w, gm.alphaNormalParams.z);
            if (gm.mapSrv1.z != kInvalidVisId && bumpStrength > 0.001f) {
                float3 wPDx = p0Rel * bd.ddx.x + p1Rel * bd.ddx.y + p2Rel * bd.ddx.z;
                float3 wPDy = p0Rel * bd.ddy.x + p1Rel * bd.ddy.y + p2Rel * bd.ddy.z;
                worldN = sampleBindlessNormal(gm.mapSrv1.z, worldN, hasUv, aUv, uvDx, uvDy,
                                              localP, localPDx, localPDy, localN, wPDx, wPDy,
                                              bumpStrength, gm.alphaNormalParams.w);
            }
            // AO map (slot 7)
            if (gm.mapSrv1.w != kInvalidVisId) {
                float4 aoSample = sampleBindlessRaw(gm.mapSrv1.w, hasUv, aUv, uvDx, uvDy, localP, localPDx, localPDy, localN);
                ao = lerp(1.0f, mapChannel(aoSample, gm.channels.w), gm.opticalParams.w);
            }
        }
    } else {
        // Fast inline 500k procedural material path (zero extra buffer reads!)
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
        // Meshlet visualization mode (proves 64-tri meshlets & GPU culling!)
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

    // Viewport Smart Glass / Alpha Transparency:
    // In transparent composite pass, blends directly over real shaded opaque geometry already in colorOut[px]!
    if (mat.transmission > 0.01f && mode != 2u && mode != 3u && mode != 4u && mode != 7u && mode != 9u && mode != 11u) {
        float3 bgThru = transCompositePass ? colorOut[px].rgb : blendWorldGrid(bg, pixelCenter, 0.0f);
        float NoV = saturate(dot(worldN, V));
        float f0 = pow((mat.ior - 1.0f) / (mat.ior + 1.0f), 2.0f);
        float fresnel = f0 + (1.0f - f0) * pow(1.0f - NoV, 5.0f);
        float glassAlpha = saturate((1.0f - mat.transmission) + fresnel * 0.85f);
        col = lerp(bgThru * lerp(float3(1, 1, 1), pow(saturate(mat.base), float3(0.45f, 0.45f, 0.45f)), 0.35f), col, glassAlpha);
    }

    // Surface=Off, Lines=Off (grid, axes & helpers only!)
    if (mode == 11u) {
        colorOut[px]  = float4(blendWorldGrid(bg, pixelCenter, 0.0f), 1.0f);
        motionOut[px] = motionUv;
        return;
    }

    // Per-entity / per-face CurvatureTag shading (active directly inside Solid/SolidWire/SolidIsoparms, or global Curvature mode 4!)
    bool entCurvBend  = (inst.flagsAndMaterial & kEntityCurvatureBend) != 0u;
    bool entCurvGauss = (inst.flagsAndMaterial & kEntityCurvatureGaussian) != 0u;
    bool triCurvAllowed = ((mesh.lod1CountAndFlags & kMeshHasCurvatureMaskFlag) == 0u) ||
                          ((packedTri & kTriCurvatureMaskBit) != 0u);
    bool doPerEntityCurv = (mode == 0u || mode == 1u || mode == 8u) && (entCurvBend || entCurvGauss) && triCurvAllowed;

    if (mode == 4u || doPerEntityCurv) {
        CurvTriII triII = curvTriII(v0.pos, v1.pos, v2.pos, n0, n1, n2, 1e-12f, 1.0f);
        float bendWorld  = 0.0f;
        float gaussWorld = 0.0f;
        float gaussSign  = 0.0f;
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
            float2 wm = curvTransformMetrics(eig.x, eig.y, eig.z, triII.nT, a0, a1, a2, c0m * invDet, c1m * invDet, c2m * invDet);
            bendWorld  = wm.x;
            gaussWorld = wm.y;
            float kProd = eig.x * eig.y;
            gaussSign = (kProd > 1e-8f) ? 1.0f : ((kProd < -1e-8f) ? -1.0f : 0.0f);
        }
        float shadeMod = 0.65f + 0.35f * saturate(dot(worldN, V));
        if (entCurvGauss && mode != 4u) {
            float mag = 1.0f - exp(-gaussWorld * 0.45f);
            float3 flatCol   = float3(0.16f, 0.68f, 0.52f);
            float3 saddleCol = float3(0.18f, 0.36f, 0.96f);
            float3 domeCol   = float3(1.00f, 0.36f, 0.14f);
            float3 gCol = (gaussSign < 0.0f) ? lerp(flatCol, saddleCol, mag) : lerp(flatCol, domeCol, mag);
            col = gCol * shadeMod;
        } else {
            col = curvHeatmap(1.0f - exp(-bendWorld * 0.45f)) * shadeMod;
        }
    }

    // Helper: compute edge distance for full Wire or clean CAD Isoparms (exact per-triangle edge bits, zero false diagonals!)
    bool isIsoMode = (mode == 8u || mode == 9u);
    float3 grad = sqrt(bd.ddx * bd.ddx + bd.ddy * bd.ddy);
    float3 distPx = abs(bd.lambda) / max(grad, float3(1e-6f, 1e-6f, 1e-6f));
    float3 isoDist = distPx;
    if (isIsoMode) {
        if ((packedTri & kTriHasEdgeMaskBit) != 0u) {
            if ((packedTri & kTriEdgeBcBit) == 0u) isoDist.x = 1e6f;
            if ((packedTri & kTriEdgeCaBit) == 0u) isoDist.y = 1e6f;
            if ((packedTri & kTriEdgeAbBit) == 0u) isoDist.z = 1e6f;
        } else {
            bool hasClassified = ((v0.edgeFlags | v1.edgeFlags | v2.edgeFlags) != 0u);
            if (hasClassified) {
                if ((v1.edgeFlags & v2.edgeFlags) == 0u) isoDist.x = 1e6f;
                if ((v2.edgeFlags & v0.edgeFlags) == 0u) isoDist.y = 1e6f;
                if ((v0.edgeFlags & v1.edgeFlags) == 0u) isoDist.z = 1e6f;
            }
        }
    }

    // Pure Wireframe or Pure Isoparms mode (Surface=Off, Lines=Wire|Isoparms)
    if (mode == 7u || mode == 9u) {
        float3 bgWithGrid = blendWorldGrid(bg, pixelCenter, 0.0f);
        float3 dUse = isIsoMode ? isoDist : distPx;
        float minEdge = min(min(dUse.x, dUse.y), dUse.z);
        float wireCov = 1.0f - smoothstep(0.45f, 1.45f, minEdge);
        float3 baseSrgb = pow(saturate(mat.base), float3(1.0f / 2.2f, 1.0f / 2.2f, 1.0f / 2.2f));
        float chroma = max(baseSrgb.r, max(baseSrgb.g, baseSrgb.b)) - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
        float3 partTint = (chroma > 0.08f) ? lerp(float3(0.48f, 0.52f, 0.58f), baseSrgb, 0.65f)
                                           : lerp(float3(0.48f, 0.52f, 0.58f), hashColor(inst.entityRaw + 19u), 0.45f);
        if ((inst.flagsAndMaterial & kEntitySelected) != 0u) partTint = float3(0.36f, 0.84f, 1.0f);
        else if ((inst.flagsAndMaterial & kEntityHovered) != 0u) partTint = float3(1.0f, 0.80f, 0.34f);
        col = lerp(bgWithGrid, partTint, wireCov * 0.92f);
        colorOut[px]  = float4(col, 1.0f);
        motionOut[px] = motionUv;
        return;
    }

    // Solid + Wire or Solid + Isoparms mode (analytic physical-pixel barycentric derivatives — zero extra geometry pass!)
    if (mode == 1u || mode == 8u) {
        float3 dUse = isIsoMode ? isoDist : distPx;
        float minEdge = min(min(dUse.x, dUse.y), dUse.z);
        float triScale = isIsoMode ? 1.0f
                                   : saturate(min(min(rcp(max(grad.x, 1e-5f)), rcp(max(grad.y, 1e-5f))), rcp(max(grad.z, 1e-5f))) * 0.14f);
        float wireAlpha = (1.0f - smoothstep(0.45f, 1.35f, minEdge)) * (isIsoMode ? 0.68f : 0.55f) * triScale;
        float luma = dot(col, float3(0.299f, 0.587f, 0.114f));
        float3 wireColor = luma > 0.45f ? float3(0.06f, 0.07f, 0.09f) : float3(0.86f, 0.90f, 0.95f);
        col = lerp(col, wireColor, wireAlpha);
    } else if (mode == 3u) {
        col = float3(abs(motionUv) * 25.0f, 0.08f);
    }

    // Selection & Hover presentation (subtle Frame accent rim preserving live material editing)
    if ((inst.flagsAndMaterial & kEntitySelected) != 0u) {
        float rim = pow(1.0f - saturate(dot(worldN, V)), 2.6f);
        col = lerp(col, float3(0.26f, 0.78f, 1.0f), 0.04f + rim * 0.36f);
    } else if ((inst.flagsAndMaterial & kEntityHovered) != 0u) {
        float rim = pow(1.0f - saturate(dot(worldN, V)), 2.8f);
        col = lerp(col, float3(1.0f, 0.78f, 0.28f), 0.03f + rim * 0.24f);
    }

    // Composite world grid over geometry where grid is closer than surface
    col = blendWorldGrid(col, pixelCenter, depthRevZ);

    colorOut[px]  = float4(col, 1.0f);
    motionOut[px] = motionUv;
}

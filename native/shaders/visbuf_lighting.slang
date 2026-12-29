#pragma once

#include "common.slang"

// Shared Frame VisBuf & WBOIT triplanar/authored texture sampling & studio/HDRI PBR IBL helpers.
// Pure math delegated to shared/frame_pbr.slang and shared/frame_viewport_math.slang.

inline float3 cubeWeights(float3 n) { return frameCubeWeights(n); }
inline float2 cubeAxisUV(float3 p, float3 n, uint axis) { return frameCubeAxisUV(p, n, axis); }
inline float2 cubeAxisUVDeriv(float3 dp, float3 n, uint axis) { return frameCubeAxisUVDeriv(dp, n, axis); }
inline float3 srgbToLinear(float3 c) { return frameSrgbToLinear(c); }
inline float  mapChannel(float4 s, uint ch) { return frameMapChannel(s, ch); }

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
    return framePerturbWorldNormal(N, pDdx, pDdy, uvDdx, uvDdy, q, strength);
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

// Match the two adjacent roughness levels of the Solid cubemap analytically.
// The visibility buffer already has a world-space normal and the active lobes.
inline float studioReflection(float cosine, float sharpness, float rough) {
    float spread = rough * rough;
    float sharp = rcp(rcp(sharpness) + spread * spread * 2.0f);
    float q = max(0.0f, sharp * (1.0f - cosine));
    float flat2 = (q * 0.9064025f) * (q * 0.9064025f);
    return lerp(exp(-flat2 * flat2), exp(-q), smoothstep(0.0f, 0.7f, rough)) * sharp * 0.15915494f;
}

inline float3 evalViewportColor(FrameMaterialParams mat, float3 posGpu, float3 N, float3 V, float ao, float3 emissive) {
    float r0 = (mat.ior - 1.0f) / max(1e-4f, mat.ior + 1.0f);
    float3 F0 = lerp(float3(r0 * r0, r0 * r0, r0 * r0), mat.base, mat.metal);
    float3 R = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.001f);
    uint envWord = gFrame.bindless4.w;
    const bool studio = envWord == 0xFFFFFFFFu;
    float3 diffuse = float3(0.0f);
    float3 specular = float3(0.0f);
    float mip = mat.rough * 8.0f;
    if (studio) {
        diffuse = float3(0.1475f + 0.1125f * N.y * 0.65f * (1.0f - mat.sss));
        specular = float3(0.1475f + 0.1125f * R.y * (1.0f - mat.rough * 0.5f));
    }

    float3 total = float3(0.0f, 0.0f, 0.0f);
    uint lightCount = gFrame.bindless4.y;
    if (lightCount > 0u && gFrame.bindless4.x != kInvalidVisId) {
        StructuredBuffer<GpuSceneLight> lights = ResourceDescriptorHeap[gFrame.bindless4.x];
        for (uint li = 0u; li < lightCount; ++li) {
            GpuSceneLight gl = lights[li];
            if (gl.params.y < 0.5f) continue;
            float3 L;
            float atten = 1.0f;
            if (gl.posOrDirGpuOrigin.w < 0.5f) {
                L = normalize(gl.posOrDirGpuOrigin.xyz);
                if (studio) {
                    float cosine = dot(N, L);
                    float reflection = dot(R, L);
                    float3 energy = gl.colorAndIntensity.rgb * gl.params.z;
                    diffuse += energy * ((cosine * (1.0f - mat.sss) + sqrt(cosine * cosine + 0.0025f)) * 0.15915494f);
                    float lo = floor(mip) * 0.125f;
                    specular += energy * lerp(studioReflection(reflection, gl.params.y, lo),
                                              studioReflection(reflection, gl.params.y, lo + 0.125f), frac(mip));
                    continue;
                }
                // Incorporate Sunlight angular size (degrees in gl.params.x) into effective specular roughness
                float halfRad = max(0.0f, gl.params.x) * (FRAME_PI / 360.0f);
                FrameMaterialParams mAng = mat;
                mAng.rough = clamp(sqrt(mat.rough * mat.rough + sin(halfRad) * sin(halfRad) * 0.35f), 0.02f, 1.0f);
                total += evalBrdfDirect(mAng, N, V, L) * (gl.colorAndIntensity.rgb * gl.params.z);
            } else {
                float3 toL = gl.posOrDirGpuOrigin.xyz - posGpu;
                float dist2 = max(dot(toL, toL), 1e-4f);
                L = toL * rsqrt(dist2);
                atten = rcp(1.0f + dist2 * 0.25f);
                total += evalBrdfDirect(mat, N, V, L) * (gl.colorAndIntensity.rgb * gl.colorAndIntensity.w * atten);
            }
        }
    }
    if (studio) {
        float4 fit = mat.rough * float4(-1.0f, -0.0275f, -0.572f, 0.022f) + float4(1.0f, 0.0425f, 1.04f, -0.04f);
        float a = min(fit.x * fit.x, exp2(-9.28f * saturate(dot(N, V)))) * fit.x + fit.y;
        float2 ab = float2(-1.04f, 1.04f) * a + fit.zw;
        float3 spec = specular * max(float3(0.0f), F0 * ab.x + ab.y);
        float3 color = sqrt(max(float3(0.0f), total + mat.base * diffuse * (1.0f - mat.metal) + spec)) * ao + emissive;
        if (mat.transmission > 0.0f)
            color = lerp(color, sqrt(spec * ao + 0.04f) - 0.2f, mat.transmission);
        return color;
    }

    // GGX Prefiltered Specular + Cosine-Convolved Diffuse IBL for user equirectangular images
    float3 envDiff = float3(0.0f, 0.0f, 0.0f);
    float3 envSpec = float3(0.0f, 0.0f, 0.0f);
    if (envWord < 0xFFFFFFFEu) {
        Texture2D<float4> envTex = ResourceDescriptorHeap[envWord];
        uint envW = 1u, envH = 1u, envMips = 1u;
        envTex.GetDimensions(0, envW, envH, envMips);
        float maxSpecMip = max(float(envMips) - 2.0f, 1.0f);
        float irrMip     = max(float(envMips) - 1.0f, 0.0f);
        float2 uvD = float2(atan2(N.z, N.x) * (0.5f / FRAME_PI) + 0.5f, acos(clamp(N.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        float2 uvS = float2(atan2(R.z, R.x) * (0.5f / FRAME_PI) + 0.5f, acos(clamp(R.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        envDiff = envTex.SampleLevel(gSampLinearWrap, uvD, irrMip).rgb * 0.72f * ao;
        envSpec = envTex.SampleLevel(gSampLinearWrap, uvS, saturate(mat.rough) * maxSpecMip).rgb * (0.45f + 0.55f * ao);
    }
    float3 Fenv = F0 + (max(float3(1.0f - mat.rough, 1.0f - mat.rough, 1.0f - mat.rough), F0) - F0) * pow(1.0f - NdotV, 5.0f);
    if (mat.transmission > 0.01f) {
        float fg = evalSmartGlassFresnel(NdotV, mat.ior, true, mat.isClosed);
        float3 transTint = lerp(float3(1.0f, 1.0f, 1.0f), mat.base, 0.35f) * envDiff * (1.0f - fg);
        total += lerp(
            (1.0f - mat.metal) * mat.base * envDiff + Fenv * envSpec * (1.0f - mat.rough * 0.55f),
            transTint * (1.0f - mat.metal) + float3(fg, fg, fg) * envSpec * 1.4f,
            mat.transmission);
    } else {
        total += (1.0f - mat.metal) * mat.base * envDiff + Fenv * envSpec * (1.0f - mat.rough * 0.55f);
    }

    return agxToneMap(total + emissive);
}

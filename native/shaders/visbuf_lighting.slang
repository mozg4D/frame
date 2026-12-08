#pragma once

#include "common.slang"

// Shared Frame VisBuf & WBOIT triplanar/authored texture sampling & studio/HDRI PBR IBL helpers.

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
    c = max(c, float3(0.0f, 0.0f, 0.0f));
    float3 lo = c / 12.92f;
    float3 hi = pow((c + 0.055f) / 1.055f, float3(2.4f, 2.4f, 2.4f));
    return float3(c.x <= 0.04045f ? lo.x : hi.x,
                  c.y <= 0.04045f ? lo.y : hi.y,
                  c.z <= 0.04045f ? lo.z : hi.z);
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
    return normalize(T * (q.x * strength) + B * (q.y * strength) + N * max(0.05f, q.z));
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
    float r0 = (mat.ior - 1.0f) / max(1e-4f, mat.ior + 1.0f);
    float3 F0 = lerp(float3(r0 * r0, r0 * r0, r0 * r0), mat.base, mat.metal);
    float3 R = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.001f);
    uint envWord = gFrame.bindless4.w;
    // Bit 31 identifies the prefiltered default Studio SRV without changing the
    // FrameConstants layout. Off and user images must not create fallback lights.
    bool studio = envWord == 0xFFFFFFFFu ||
                  (envWord < 0xFFFFFFFEu && (envWord & 0x80000000u) != 0u);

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
                // Incorporate Sunlight angular size (degrees in gl.params.x) into effective specular roughness
                float halfRad = max(0.0f, gl.params.x) * (FRAME_PI / 360.0f);
                FrameMaterialParams mAng = mat;
                mAng.rough = clamp(sqrt(mat.rough * mat.rough + sin(halfRad) * sin(halfRad) * 0.35f), 0.02f, 1.0f);
                total += evalBrdfDirect(mAng, N, V, L) * (gl.colorAndIntensity.rgb * gl.colorAndIntensity.w * atten);
            } else {
                float3 toL = gl.posOrDirGpuOrigin.xyz - posGpu;
                float dist2 = max(dot(toL, toL), 1e-4f);
                L = toL * rsqrt(dist2);
                atten = rcp(1.0f + dist2 * 0.25f);
                total += evalBrdfDirect(mat, N, V, L) * (gl.colorAndIntensity.rgb * gl.colorAndIntensity.w * atten);
            }
        }
    } else if (studio) {
        // Default 3 studio directional lights (Key warm, Rim cool, Fill subtle) using shared Frame BRDF
        const float3 L0 = normalize(float3(-1.0f, 0.85f,  0.2f));
        const float3 C0 = float3(1.05f, 1.01f, 0.95f) * 2.85f;
        const float3 L1 = normalize(float3(0.75f, 0.65f, -0.45f));
        const float3 C1 = float3(0.92f, 0.97f, 1.06f) * 1.25f;
        const float3 L2 = normalize(float3(0.2f, 0.72f, 0.95f));
        const float3 C2 = float3(1.0f, 1.0f, 1.03f) * 1.45f;

        float3 dirs[3] = {L0, L1, L2};
        float3 cols[3] = {C0, C1, C2};
        [unroll]
        for (int i = 0; i < 3; ++i) {
            total += evalBrdfDirect(mat, N, V, dirs[i]) * cols[i];
        }
    }

    // GGX Prefiltered Specular + Cosine-Convolved Diffuse IBL Environment (Studio HDRI or User Equirectangular HDRI)
    float3 envDiff = float3(0.0f, 0.0f, 0.0f);
    float3 envSpec = float3(0.0f, 0.0f, 0.0f);
    if (envWord == 0xFFFFFFFEu) {
        // Off affects illumination, while the viewport owns its backdrop.
        envDiff = float3(0.0f, 0.0f, 0.0f);
        envSpec = float3(0.0f, 0.0f, 0.0f);
    } else if (envWord < 0xFFFFFFFEu) {
        Texture2D<float4> envTex = ResourceDescriptorHeap[envWord & 0x7FFFFFFFu];
        uint envW = 1u, envH = 1u, envMips = 1u;
        envTex.GetDimensions(0, envW, envH, envMips);
        float maxSpecMip = max(float(envMips) - 2.0f, 1.0f);
        float irrMip     = max(float(envMips) - 1.0f, 0.0f);
        float2 uvD = float2(atan2(N.z, N.x) * (0.5f / FRAME_PI) + 0.5f, acos(clamp(N.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        float2 uvS = float2(atan2(R.z, R.x) * (0.5f / FRAME_PI) + 0.5f, acos(clamp(R.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        envDiff = envTex.SampleLevel(gSampLinearWrap, uvD, irrMip).rgb * 0.72f * ao;
        envSpec = envTex.SampleLevel(gSampLinearWrap, uvS, saturate(mat.rough) * maxSpecMip).rgb * (0.45f + 0.55f * ao);
    } else {
        float hemi = N.y * 0.5f + 0.5f;
        envDiff = lerp(float3(0.11f, 0.12f, 0.14f), float3(0.34f, 0.38f, 0.44f), hemi) * ao;
        float specHemi = saturate(R.y * 0.5f + 0.5f);
        envSpec = lerp(float3(0.08f, 0.09f, 0.11f), float3(0.52f, 0.58f, 0.68f), pow(specHemi, 2.0f)) * (0.35f + 0.65f * ao);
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

    return total + emissive;
}

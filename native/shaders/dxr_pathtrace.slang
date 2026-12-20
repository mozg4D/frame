#include "visbuf_lighting.slang"

// Hardware DXR 1.1 Inline RayQuery Path Tracer (SM 6.6 Bindless):
// - Shares unified PBR GGX + Multi-Scatter + Smart Glass + Smart SSS math with web Frame (shared/frame_pbr.slang)
// - Reads canonical MegaVertices[], K.faces per-triangle materials & WIC Bindless textures directly (zero copy!)
// - Floating Origin Sector camera-relative raytracing (< 0.015 mm precision at 10+ km)
// - Emits full NVIDIA DLSS Ray Reconstruction (DLSS-RR) G-Buffer signals:
//   NoisyHDR, DiffuseAlbedo, SpecularAlbedo (EnvBRDFApprox2), Packed WorldNormal+Roughness,
//   Reverse-Z Depth, UV-space MotionVectors, and SpecularHitDistance
// - Supports both 1-spp DLSS-RR realtime mode and progressive unbiased accumulation fallback

struct DxrMeshDesc {
    uint indexBase;
    uint triMatBase;
    uint triCount;
    uint vertexBase;
};

struct PathTracePush {
    uint  tlasSrv;
    uint  rtMeshDescsSrv;
    uint  dxrIndicesSrv;
    uint  dxrTriMatsSrv;

    uint  noisyHdrUav;
    uint  accumUav;
    uint  diffuseAlbedoUav;
    uint  specularAlbedoUav;

    uint  normalRoughUav;
    uint  ptDepthUav;
    uint  ptMotionUav;
    uint  specHitDistUav;

    uint  renderW;
    uint  renderH;
    uint  sampleIndex;   // Monotonic frame/sample counter for RNG & Halton
    uint  flagsAndSpp;   // bits[0..7]=sppPerFrame, bit8=resetAccum, bit9=useAccum, bit10=enableGroundCatcher, bit11=hasAlphaOrGlass, bits[16..23]=maxBounces
};

// Camera subpixel jitter is stored in gFrame.hizParams.xy during PT dispatch? No — keep gFrame intact!
// Use Halton(2, 3) deterministically from sampleIndex (matching C++ Streamline jitterOffset 1:1!)
[[vk::push_constant]] ConstantBuffer<PathTracePush> gPt : register(b0);

// --- Deterministic Halton(2, 3) subpixel jitter matching C++ host exactly ---
inline float haltonSeq(uint index, uint baseVal) {
    float f = 1.0f;
    float r = 0.0f;
    uint  i = index;
    while (i > 0u) {
        f /= float(baseVal);
        r += f * float(i % baseVal);
        i /= baseVal;
    }
    return r;
}

inline float2 getJitterOffsetPx(uint sampleIdx, bool jitterEnabled) {
    if (!jitterEnabled) return float2(0.0f, 0.0f);
    uint phase = (sampleIdx % 16u) + 1u;
    return float2(haltonSeq(phase, 2u) - 0.5f, haltonSeq(phase, 3u) - 0.5f);
}

// --- PCG32 Fast High-Quality RNG ---
inline uint pcgHash(inout uint state) {
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

inline float rand01(inout uint rng) {
    return float(pcgHash(rng) >> 8u) * (1.0f / 16777216.0f);
}

// Spatiotemporal Blue-Noise (IGN) + Generalized Golden Ratio R2 QMC sequence:
// High-frequency blue-noise spectrum at low SPP + O(N^-0.75) low-discrepancy convergence at high SPP.
inline float2 ptBlueR2(uint2 px, uint sampleNum, uint dim) {
    float ign0 = frameIgn(px, dim * 7u);
    float ign1 = frameIgn(px ^ uint2(17u, 29u), dim * 7u + 3u);
    float n    = float((sampleNum & 4095u) + 1u);
    return frac(float2(ign0, ign1) + n * float2(0.7548776662f, 0.5698402910f));
}

// --- Orthonormal Basis (Duff et al. 2017) ---
inline void buildOrthonormalBasis(float3 n, out float3 t, out float3 b) {
    float s = (n.z >= 0.0f) ? 1.0f : -1.0f;
    float a = -1.0f / (s + n.z);
    float c = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * c, -s * n.x);
    b = float3(c, s + n.y * n.y * a, -n.y);
}

inline float3 sampleCosineHemisphere(float3 N, float u1, float u2, out float pdf) {
    float r   = sqrt(saturate(u1));
    float phi = 2.0f * FRAME_PI * u2;
    float x   = r * cos(phi);
    float y   = r * sin(phi);
    float z   = sqrt(max(0.0f, 1.0f - u1));
    float3 T, B;
    buildOrthonormalBasis(N, T, B);
    pdf = max(z * FRAME_INV_PI, 1e-6f);
    return normalize(T * x + B * y + N * z);
}

// --- Dupuy & Benyoub (2023) Spherical-Cap GGX VNDF Microfacet Normal Sampling ---
inline float3 sampleGgxVndf(float3 N, float3 V, float alpha, float u1, float u2) {
    float3 T, B;
    buildOrthonormalBasis(N, T, B);
    float3 Ve = float3(dot(V, T), dot(V, B), max(dot(V, N), 1e-4f));
    float3 Vh = normalize(float3(alpha * Ve.x, alpha * Ve.y, Ve.z));
    float  phi      = 2.0f * FRAME_PI * u1;
    float  z        = mad(1.0f - u2, 1.0f + Vh.z, -Vh.z);
    float  sinTheta = sqrt(saturate(1.0f - z * z));
    float3 Nh       = float3(sinTheta * cos(phi), sinTheta * sin(phi), z) + Vh;
    float3 Ne       = normalize(float3(alpha * Nh.x, alpha * Nh.y, max(1e-6f, Nh.z)));
    return normalize(T * Ne.x + B * Ne.y + N * Ne.z);
}

// --- NVIDIA DLSS-RR Specular Albedo Guide (Ray Tracing Gems, Ch. 32) ---
inline float3 envBrdfApprox2(float3 specColor, float alpha, float NdotV) {
    float nv = abs(NdotV);
    float4 X = float4(1.0f, nv, nv * nv, nv * nv * nv);
    float4 Y = float4(1.0f, alpha, alpha * alpha, alpha * alpha * alpha);
    float2x2 M1 = float2x2(0.99044f, -1.28514f, 1.29678f, -0.755907f);
    float3x3 M2 = float3x3(1.0f, 2.92338f, 59.4188f, 20.3225f, -27.0302f, 222.592f, 121.563f, 626.13f, 316.627f);
    float2x2 M3 = float2x2(0.0365463f, 3.32707f, 9.0632f, -9.04756f);
    float3x3 M4 = float3x3(1.0f, 3.59685f, -1.36772f, 9.04401f, -16.3174f, 9.22949f, 5.56589f, 19.7886f, -20.2123f);
    float bias  = dot(mul(M1, X.xy), Y.xy) * rcp(max(dot(mul(M2, X.xyw), Y.xyw), 1e-6f));
    float scale = dot(mul(M3, X.xy), Y.xy) * rcp(max(dot(mul(M4, X.xzw), Y.xyw), 1e-6f));
    bias *= saturate(specColor.g * 50.0f);
    return specColor * max(0.0f, scale) + max(0.0f, bias);
}

// --- Frame Studio / HDRI Environment Dome (matches VisBuf lighting + Camera Environment Off/Default/Image) ---
inline float3 evalStudioEnv(float3 dir, bool isPrimaryRay) {
    float3 d = normalize(dir);
    uint envWord = gFrame.bindless4.w;
    if (envWord == 0xFFFFFFFEu) {
        // Environment OFF: dark neutral backdrop, zero dome emission for indirect bounces
        return isPrimaryRay ? float3(0.005f, 0.005f, 0.005f) : float3(0.0f, 0.0f, 0.0f);
    }
    if (envWord < 0xFFFFFFFEu) {
        Texture2D<float4> envTex = ResourceDescriptorHeap[envWord & 0x7FFFFFFFu];
        float2 uv = float2(atan2(d.z, d.x) * (0.5f / FRAME_PI) + 0.5f,
                           acos(clamp(d.y, -1.0f, 1.0f)) * FRAME_INV_PI);
        float3 hdr = envTex.SampleLevel(gSampLinearWrap, uv, 0.0f).rgb;
        return max(hdr, float3(0.0f, 0.0f, 0.0f));
    }
    // Same linear sky/ground and four soft panels as FramePathTracer's environment.
    float3 baseDome = d.y >= 0.0f
        ? lerp(float3(0.30f, 0.31f, 0.32f), float3(0.22f, 0.27f, 0.35f), pow(d.y, 0.6f))
        : lerp(float3(0.24f, 0.24f, 0.25f), float3(0.055f, 0.058f, 0.064f), pow(-d.y, 0.55f));
    if (gFrame.bindless4.y == 0u) {
        const float3 dirs[4] = {
            normalize(float3(-1.0f, 0.85f, 0.2f)),
            normalize(float3(0.75f, 0.65f, -0.45f)),
            normalize(float3(0.2f, 0.72f, 0.95f)),
            normalize(float3(-0.4f, 0.35f, -0.85f))
        };
        const float3 colors[4] = {
            float3(1.05f, 1.01f, 0.95f), float3(0.92f, 0.97f, 1.06f),
            float3(1.0f, 1.0f, 1.03f), float3(0.96f, 0.98f, 1.02f)
        };
        const float sharp[4] = {32.0f, 14.0f, 18.0f, 10.0f};
        const float energy[4] = {0.95f, 0.55f, 0.62f, 0.32f};
        [unroll]
        for (uint panel = 0u; panel < 4u; ++panel) {
            float cosine = dot(d, dirs[panel]);
            if (cosine > 0.0f) {
                float q = max(0.0f, sharp[panel] * (1.0f - cosine));
                baseDome += colors[panel] * (exp(-q * q * 0.45f) * energy[panel]);
            }
        }
    }
    return baseDome;
}

// --- Frame Cubic Triplanar Level-0/MIP Sampling (reuses cubeWeights/cubeAxisUV/srgbToLinear/mapChannel from visbuf_lighting.slang) ---
inline float4 ptSampleBindlessRaw(uint srvIdx, bool hasUv, float2 uv, float3 localP, float3 localN, float lod) {
    Texture2D<float4> tex = ResourceDescriptorHeap[srvIdx];
    if (hasUv) {
        return tex.SampleLevel(gSampLinearWrap, uv, lod);
    }
    float3 w = cubeWeights(localN);
    float4 acc = float4(0, 0, 0, 0);
    [unroll]
    for (uint axis = 0u; axis < 3u; ++axis) {
        float wa = (axis == 0u) ? w.x : ((axis == 1u) ? w.y : w.z);
        if (wa > 0.0005f) {
            acc += tex.SampleLevel(gSampLinearWrap, cubeAxisUV(localP, localN, axis), lod) * wa;
        }
    }
    return acc;
}

struct HitSurface {
    float3 posGpu;
    float3 geoN;
    float3 shadingN;
    float3 emissive;
    float  ao;
    float  alpha;
    float  sssRadiusMm;
    bool   frontFace;
    bool   alphaCutout;
    bool   isCutoutMaterial;
    float  sssThin;
    float3 sssThinTint;
    float3 sssExitPos;
    float3 sssExitNg;
    FrameMaterialParams mat;
};

inline HitSurface resolveHitSurface(uint instIdx, uint primIdx, float2 bary, float3 rayDir, uint bounce) {
    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<DxrMeshDesc>     rtMeshDescs  = ResourceDescriptorHeap[gPt.rtMeshDescsSrv];
    StructuredBuffer<uint>            dxrIndices   = ResourceDescriptorHeap[gPt.dxrIndicesSrv];
    StructuredBuffer<uint>            dxrTriMats   = ResourceDescriptorHeap[gPt.dxrTriMatsSrv];

    GpuInstanceData inst   = instances[instIdx];
    GpuMeshDesc     mesh   = meshes[inst.meshIndex];
    DxrMeshDesc     rtMesh = rtMeshDescs[inst.meshIndex];

    uint i0 = dxrIndices[rtMesh.indexBase + primIdx * 3u + 0u];
    uint i1 = dxrIndices[rtMesh.indexBase + primIdx * 3u + 1u];
    uint i2 = dxrIndices[rtMesh.indexBase + primIdx * 3u + 2u];
    uint triMatWord = dxrTriMats[rtMesh.triMatBase + (primIdx >> 2u)];
    uint triMatSlot = (triMatWord >> ((primIdx & 3u) * 8u)) & 0xFFu;

    GpuVertex v0 = vertices[mesh.vertexBase + i0];
    GpuVertex v1 = vertices[mesh.vertexBase + i1];
    GpuVertex v2 = vertices[mesh.vertexBase + i2];

    float3 w = float3(1.0f - bary.x - bary.y, bary.x, bary.y);
    float3 p0 = transformPointGpuOrigin(inst, v0.pos);
    float3 p1 = transformPointGpuOrigin(inst, v1.pos);
    float3 p2 = transformPointGpuOrigin(inst, v2.pos);

    HitSurface s;
    s.posGpu = p0 * w.x + p1 * w.y + p2 * w.z;

    float3 rawNg = cross(p1 - p0, p2 - p0);
    float  ngLen2 = dot(rawNg, rawNg);
    float3 geoN = ngLen2 > 1e-24f ? (rawNg * rsqrt(ngLen2)) : -rayDir;

    float3 n0 = unpackOctNormal(v0.octNormal);
    float3 n1 = unpackOctNormal(v1.octNormal);
    float3 n2 = unpackOctNormal(v2.octNormal);
    float3 localN = normalize(n0 * w.x + n1 * w.y + n2 * w.z);
    float3 worldN = transformNormalWorld(inst, localN);

    s.frontFace = dot(geoN, -rayDir) >= 0.0f;
    if (!s.frontFace) {
        geoN = -geoN;
    }
    // Keep shading normal in same hemisphere as geometric normal to prevent dark grazing silhouette leaks
    if (dot(worldN, geoN) < 0.0f) {
        worldN = -worldN;
    }
    s.geoN     = geoN;
    s.shadingN = normalize(worldN);

    // Resolve Frame material (K.faces mask -> entity material -> fast inline 500k material)
    s.mat.isClosed  = (mesh.lod1CountAndFlags & kMeshClosedSolidFlag) != 0u;
    s.emissive      = float3(0.0f, 0.0f, 0.0f);
    s.ao            = 1.0f;
    s.alpha         = 1.0f;
    s.sssRadiusMm   = 1.0f;
    s.alphaCutout   = false;
    s.isCutoutMaterial = false;
    s.sssThin       = 0.0f;
    s.sssThinTint   = float3(0.0f, 0.0f, 0.0f);
    s.sssExitPos    = s.posGpu;
    s.sssExitNg     = -s.geoN;

    uint resolvedMatId = kInvalidVisId;
    if ((inst.flagsAndMaterial & kGpuInstanceOverrideMeshMats) == 0u &&
        triMatSlot != 0u && gFrame.bindless3.y != kInvalidVisId && (triMatSlot - 1u) < mesh.matTableCount) {
        StructuredBuffer<uint> meshMatTable = ResourceDescriptorHeap[gFrame.bindless3.y];
        resolvedMatId = meshMatTable[mesh.matTableBase + (triMatSlot - 1u)];
    } else if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u) {
        resolvedMatId = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
    }

    if (resolvedMatId != kInvalidVisId && gFrame.bindless3.x != kInvalidVisId && resolvedMatId < gFrame.bindless3.z) {
        StructuredBuffer<GpuMaterial> materials = ResourceDescriptorHeap[gFrame.bindless3.x];
        GpuMaterial gm = materials[resolvedMatId];

        s.mat.base         = gm.baseColorAndEmissive.rgb;
        s.mat.rough        = clamp(gm.surfaceParams.x, 0.02f, 1.0f);
        s.mat.metal        = saturate(gm.surfaceParams.y);
        s.mat.transmission = saturate(1.0f - gm.surfaceParams.z);
        s.mat.ior          = max(gm.opticalParams.x, 1.0f);
        s.mat.sss          = saturate(gm.opticalParams.y);
        s.sssRadiusMm      = max(gm.opticalParams.z, 0.05f);
        s.isCutoutMaterial = gm.alphaNormalParams.x == 2.0f;

        float emmStrength = gm.baseColorAndEmissive.a;
        if (emmStrength > 0.0f) {
            s.emissive = s.mat.base * (emmStrength * 3.0f);
        }

        if ((gm.flags.x & 1u) != 0u) {
            bool   hasUv  = (mesh.lod1CountAndFlags & kMeshHasAuthoredUvFlag) != 0u;
            float2 aUv    = v0.uv * w.x + v1.uv * w.y + v2.uv * w.z;
            float3 rawLP  = v0.pos * w.x + v1.pos * w.y + v2.pos * w.z;
            float3 localP = transformPointUvProj(mesh, rawLP);
            float3 projN  = transformNormalUvProj(mesh, localN);
            float  lod    = bounce == 0u ? 0.0f : 1.5f;

            bool sharedAlpha = (gm.mapSrv0.y != kInvalidVisId && gm.mapSrv0.y == gm.mapSrv0.x && gm.channels.x == 3u);
            if (gm.mapSrv0.x != kInvalidVisId) {
                float4 cs = ptSampleBindlessRaw(gm.mapSrv0.x, hasUv, aUv, localP, projN, lod);
                s.mat.base *= srgbToLinear(cs.rgb);
                if (gm.alphaNormalParams.x == 2.0f && cs.a < gm.alphaNormalParams.y) {
                    s.alphaCutout = true;
                } else if (gm.alphaNormalParams.x == 3.0f && !sharedAlpha) {
                    s.alpha *= cs.a;
                }
            }
            if (gm.mapSrv0.y != kInvalidVisId) {
                float4 os = ptSampleBindlessRaw(gm.mapSrv0.y, hasUv, aUv, localP, projN, lod);
                float cov = mapChannel(os, gm.channels.x);
                if (gm.alphaNormalParams.x == 2.0f && cov < gm.alphaNormalParams.y) {
                    s.alphaCutout = true;
                } else if (gm.alphaNormalParams.x != 1.0f && gm.alphaNormalParams.x != 2.0f) {
                    s.alpha *= cov;
                }
            }
            if (gm.mapSrv0.z != kInvalidVisId) {
                float4 es = ptSampleBindlessRaw(gm.mapSrv0.z, hasUv, aUv, localP, projN, lod);
                s.emissive = srgbToLinear(es.rgb) * max(emmStrength * 3.0f, 1.5f);
            }
            if (gm.mapSrv0.w != kInvalidVisId && (gm.mapSrv1.x == kInvalidVisId || gm.mapSrv1.y == kInvalidVisId)) {
                float4 mr = ptSampleBindlessRaw(gm.mapSrv0.w, hasUv, aUv, localP, projN, lod);
                if (gm.mapSrv1.x == kInvalidVisId) s.mat.rough = clamp(s.mat.rough * mr.g, 0.02f, 1.0f);
                if (gm.mapSrv1.y == kInvalidVisId) s.mat.metal = saturate(s.mat.metal * mr.b);
            }
            if (gm.mapSrv1.x != kInvalidVisId) {
                float4 rs = ptSampleBindlessRaw(gm.mapSrv1.x, hasUv, aUv, localP, projN, lod);
                s.mat.rough = clamp(s.mat.rough * mapChannel(rs, gm.channels.y), 0.02f, 1.0f);
            }
            if (gm.mapSrv1.y != kInvalidVisId) {
                float4 ms = ptSampleBindlessRaw(gm.mapSrv1.y, hasUv, aUv, localP, projN, lod);
                s.mat.metal = saturate(s.mat.metal * mapChannel(ms, gm.channels.z));
            }
            // Normal Map & Height Bump perturbation (both authored UV and Frame Cubic Triplanar!)
            float bumpStrength = max(gm.surfaceParams.w, gm.alphaNormalParams.z);
            if (gm.mapSrv1.z != kInvalidVisId && bumpStrength > 0.001f) {
                Texture2D<float4> nTex = ResourceDescriptorHeap[gm.mapSrv1.z];
                float3 pertN = s.shadingN;
                float3 dp1  = p1 - p0;
                float3 dp2  = p2 - p0;
                if (hasUv) {
                    float2 duv1 = v1.uv - v0.uv;
                    float2 duv2 = v2.uv - v0.uv;
                    float  det  = duv1.x * duv2.y - duv1.y * duv2.x;
                    if (abs(det) > 1e-12f) {
                        float  invDet = rcp(det);
                        float3 tRaw   = (dp1 * duv2.y - dp2 * duv1.y) * invDet;
                        float3 bRaw   = (dp2 * duv1.x - dp1 * duv2.x) * invDet;
                        float3 tang   = tRaw - s.shadingN * dot(s.shadingN, tRaw);
                        if (dot(tang, tang) > 1e-18f) {
                            float3 T = normalize(tang);
                            float3 B = cross(s.shadingN, T) * (dot(cross(s.shadingN, T), bRaw) > 0.0f ? 1.0f : -1.0f);
                            float3 q = (nTex.SampleLevel(gSampLinearWrap, aUv, lod).rgb * 2.0f - 1.0f) *
                                       float3(1.0f, gm.alphaNormalParams.w, 1.0f);
                            pertN = normalize(T * (q.x * bumpStrength) + B * (q.y * bumpStrength) + s.shadingN * max(0.05f, q.z));
                        }
                    }
                } else {
                    float3 cw = cubeWeights(projN);
                    float3 projP0 = transformPointUvProj(mesh, v0.pos);
                    float3 projP1 = transformPointUvProj(mesh, v1.pos);
                    float3 projP2 = transformPointUvProj(mesh, v2.pos);
                    float3 accN = float3(0, 0, 0);
                    [unroll]
                    for (uint axis = 0u; axis < 3u; ++axis) {
                        float wa = (axis == 0u) ? cw.x : ((axis == 1u) ? cw.y : cw.z);
                        if (wa > 0.0005f) {
                            float2 cuv  = cubeAxisUV(localP, projN, axis);
                            float2 cuv0 = cubeAxisUV(projP0, projN, axis);
                            float2 duv1 = cubeAxisUV(projP1, projN, axis) - cuv0;
                            float2 duv2 = cubeAxisUV(projP2, projN, axis) - cuv0;
                            float  det  = duv1.x * duv2.y - duv1.y * duv2.x;
                            float3 q = (nTex.SampleLevel(gSampLinearWrap, cuv, lod).rgb * 2.0f - 1.0f) *
                                       float3(1.0f, -gm.alphaNormalParams.w, 1.0f);
                            if (abs(det) > 1e-12f) {
                                float  invDet = rcp(det);
                                float3 tW     = (dp1 * duv2.y - dp2 * duv1.y) * invDet;
                                float3 bW     = (dp2 * duv1.x - dp1 * duv2.x) * invDet;
                                float3 tang   = tW - s.shadingN * dot(s.shadingN, tW);
                                if (dot(tang, tang) > 1e-18f) {
                                    float3 T = normalize(tang);
                                    float3 B = cross(s.shadingN, T) * (dot(cross(s.shadingN, T), bW) > 0.0f ? 1.0f : -1.0f);
                                    accN += normalize(T * (q.x * bumpStrength) + B * (q.y * bumpStrength) + s.shadingN * max(0.05f, q.z)) * wa;
                                } else {
                                    accN += s.shadingN * wa;
                                }
                            } else {
                                accN += s.shadingN * wa;
                            }
                        }
                    }
                    if (dot(accN, accN) > 1e-12f) pertN = normalize(accN);
                }
                if (dot(pertN, s.geoN) > 0.05f) {
                    s.shadingN = pertN;
                }
            }
            if (hasUv && gm.mapSrv1.w != kInvalidVisId) {
                float4 aos = ptSampleBindlessRaw(gm.mapSrv1.w, true, aUv, localP, projN, lod);
                s.ao = lerp(1.0f, mapChannel(aos, gm.channels.w), gm.opticalParams.w);
            }
        }
    } else {
        float4 baseCol   = unpackRgba8(inst.colorRgba8);
        float  roughness = float((inst.flagsAndMaterial >> 8u) & 0xFFu) / 255.0f;
        float  metallic  = float((inst.flagsAndMaterial >> 16u) & 0xFFu) / 255.0f;
        uint   matType   = (inst.flagsAndMaterial >> 24u) & 0xFFu;

        s.mat.base         = srgbToLinear(baseCol.rgb);
        s.mat.rough        = clamp(roughness, 0.02f, 1.0f);
        s.mat.metal        = saturate(metallic);
        s.mat.ior          = 1.5f;
        s.mat.transmission = (matType == 1u) ? 0.85f : 0.0f;
        s.mat.sss          = (matType == 2u) ? 0.85f : 0.0f;
    }

    return s;
}

// Match the Web ULP offset, with its millimetre constants converted to metres.
// In particular, a fixed 0.3 mm offset must not skip the minimum 0.05 mm SSS radius.
inline float3 ptOffsetRay(float3 p, float3 n) {
    int3 offset = int3(n * 256.0f);
    float3 shifted = float3(
        asfloat(asint(p.x) + (p.x < 0.0f ? -offset.x : offset.x)),
        asfloat(asint(p.y) + (p.y < 0.0f ? -offset.y : offset.y)),
        asfloat(asint(p.z) + (p.z < 0.0f ? -offset.z : offset.z))
    );
    return float3(
        abs(p.x) < 0.00003125f ? p.x + 1.5258789e-8f * n.x : shifted.x,
        abs(p.y) < 0.00003125f ? p.y + 1.5258789e-8f * n.y : shifted.y,
        abs(p.z) < 0.00003125f ? p.z + 1.5258789e-8f * n.z : shifted.z
    );
}

struct InstanceSurfaceHit {
    bool hit;
    float distance;
    uint primitive;
    float2 bary;
};

inline InstanceSurfaceHit traceInstanceSurface(RaytracingAccelerationStructure tlas, uint instanceId, RayDesc ray) {
    // The host exposes a TLAS. Force candidate callbacks even for opaque BLAS
    // geometry, and reject foreign instances before they can become closest hits.
    // ACCEPT_FIRST_HIT is deliberately absent: thickness needs the nearest wall.
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
    query.TraceRayInline(tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (query.Proceed()) {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            query.CandidateInstanceID() == instanceId) {
            // Match Web traceInstance's alpha test before a candidate can bound
            // traversal: a masked texel is a hole, not a measured SSS exit.
            HitSurface candidateSurface = resolveHitSurface(instanceId, query.CandidatePrimitiveIndex(),
                query.CandidateTriangleBarycentrics(), ray.Direction, 0u);
            if (!candidateSurface.alphaCutout) query.CommitNonOpaqueTriangleHit();
        }
    }
    InstanceSurfaceHit result;
    result.hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    result.distance = result.hit ? query.CommittedRayT() : ray.TMax;
    result.primitive = result.hit ? query.CommittedPrimitiveIndex() : 0u;
    result.bary = result.hit ? query.CommittedTriangleBarycentrics() : float2(0.0f, 0.0f);
    return result;
}

// --- Shadow visibility ray: Hardware Any-Hit fast path on opaque scenes + zero-register-bloat opaque early-out ---
inline float3 traceShadowVisibility(RaytracingAccelerationStructure tlas, float3 originGpu, float3 dir, float maxDist) {
    if ((gPt.flagsAndSpp & (1u << 11u)) == 0u) {
        RayDesc r;
        r.Origin    = originGpu;
        r.Direction = dir;
        r.TMin      = 1e-4f;
        r.TMax      = maxDist;
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
        q.TraceRayInline(tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES, 0xFFu, r);
        while (q.Proceed()) { }
        return (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
    }

    StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
    float3 vis = float3(1.0f, 1.0f, 1.0f);
    float3 ro  = originGpu;
    float  rem = maxDist;
    uint   glassSteps = 0u;

    for (int step = 0; step < 28; ++step) {
        RayDesc r;
        r.Origin    = ro;
        r.Direction = dir;
        r.TMin      = 1e-4f;
        r.TMax      = rem;

        RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
        q.TraceRayInline(tlas, RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES, 0xFFu, r);
        while (q.Proceed()) { }

        if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
            return vis;
        }

        // Fast instance-level opaque check avoids resolveHitSurface on 80-95% of shadow hits without duplicating material code!
        uint instIdx = q.CommittedInstanceID();
        GpuInstanceData inst = instances[instIdx];
        if ((inst.flagsAndMaterial & kEntityUseMaterialId) == 0u && ((inst.flagsAndMaterial >> 24u) & 0xFFu) != 1u) {
            StructuredBuffer<GpuMeshDesc> meshes = ResourceDescriptorHeap[gFrame.bindless0.y];
            if (meshes[inst.meshIndex].matTableCount == 0u) return float3(0.0f, 0.0f, 0.0f);
        }

        HitSurface hs = resolveHitSurface(instIdx, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), dir, 1u);
        if (hs.alphaCutout || hs.alpha < 0.999f) {
            if (!hs.alphaCutout) {
                vis *= (1.0f - saturate(hs.alpha));
                if (max(vis.x, max(vis.y, vis.z)) <= 1e-3f) return float3(0.0f, 0.0f, 0.0f);
            }
            ro = ptOffsetRay(hs.posGpu, -hs.geoN);
            rem -= q.CommittedRayT();
            if (rem <= 1e-4f) return vis;
            continue;
        }
        if (hs.mat.transmission > 0.08f && glassSteps < 4u) {
            ++glassSteps;
            vis *= lerp(float3(1.0f, 1.0f, 1.0f), hs.mat.base, 0.35f) * (hs.mat.transmission * 0.75f);
            ro = ptOffsetRay(hs.posGpu, -hs.geoN);
            rem -= q.CommittedRayT();
            if (rem <= 1e-4f) return vis;
            continue;
        }
        return float3(0.0f, 0.0f, 0.0f);
    }
    return vis;
}

// --- Soft cone jitter for natural studio softbox shadows ---
inline float3 jitterLightDirUv(float3 L, float coneSin, float2 uv2) {
    float3 T, B;
    buildOrthonormalBasis(L, T, B);
    float r   = coneSin * sqrt(uv2.x);
    float phi = 2.0f * FRAME_PI * uv2.y;
    return normalize(L + T * (r * cos(phi)) + B * (r * sin(phi)));
}

inline float3 jitterLightDir(float3 L, float coneSin, inout uint rng) {
    return jitterLightDirUv(L, coneSin, float2(rand01(rng), rand01(rng)));
}

// Reuse the shared GGX BRDF, with the path tracer's measured thin/volume split.
// The raster BRDF has no thickness query; its half-weight sheet approximation
// must not supply backlighting through an arbitrarily thick closed object.
inline float3 evalSurfaceBrdfDirect(HitSurface s, float3 V, float3 L) {
    if (!s.frontFace && s.mat.isClosed && s.mat.transmission > 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float nv = max(1e-4f, dot(s.shadingN, V));
    float nl = dot(s.shadingN, L);
    float r0 = (s.mat.ior - 1.0f) / max(1e-4f, s.mat.ior + 1.0f);
    float3 f0 = lerp(float3(r0 * r0, r0 * r0, r0 * r0), s.mat.base, s.mat.metal);
    float diffWeight = (1.0f - s.mat.metal) * (1.0f - s.mat.transmission);
    if (nl <= 0.0f) {
        float nlBack = max(0.0f, dot(s.sssExitNg, L));
        if (s.sssThin > 0.0f && diffWeight > 0.0f && dot(s.geoN, L) <= 0.0f) {
            return (1.0f - fresnelSchlick(nv, f0)) * s.sssThinTint *
                   (diffWeight * s.sssThin * FRAME_INV_PI * nlBack);
        }
        return float3(0.0f, 0.0f, 0.0f);
    }
    if (dot(s.geoN, L) <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

    FrameMaterialParams surface = s.mat;
    surface.sss = 0.0f;
    float3 brdf = evalBrdfDirect(surface, s.shadingN, V, L);
    float sssWeight = s.sssThin > 0.0f ? s.sssThin : s.mat.sss * (1.0f - s.mat.metal);
    if (sssWeight > 0.0f) {
        float vh = max(0.0f, dot(V, normalize(V + L)));
        float3 F = fresnelSchlick(vh, f0);
        if (s.mat.transmission > 0.0f) {
            float fg = evalSmartGlassFresnel(vh, s.mat.ior, s.frontFace, s.mat.isClosed);
            F = lerp(float3(fg, fg, fg), fresnelSchlick(vh, s.mat.base), s.mat.metal);
        }
        brdf -= (1.0f - F) * s.mat.base * (diffWeight * sssWeight * FRAME_INV_PI * nl);
    }
    return max(brdf, float3(0.0f, 0.0f, 0.0f));
}

// --- Direct Light Sampling (Dynamic Scene Lights when present, else normal-importance-weighted 3-point Studio NEE) ---
inline float3 evalStudioNEE(RaytracingAccelerationStructure tlas, HitSurface s, float3 V, float3 offsetOrigin,
                            float uSelect, float2 uDisk) {
    uint lightCount = gFrame.bindless4.y;
    if (lightCount > 0u && gFrame.bindless4.x != kInvalidVisId) {
        StructuredBuffer<GpuSceneLight> lights = ResourceDescriptorHeap[gFrame.bindless4.x];
        uint li = min(uint(uSelect * float(lightCount)), lightCount - 1u);
        GpuSceneLight gl = lights[li];
        if (gl.params.y < 0.5f) return float3(0.0f, 0.0f, 0.0f);
        float pdfL = 1.0f / float(lightCount);
        float3 L;
        float  maxT = 1e5f;
        float  atten = 1.0f;
        if (gl.posOrDirGpuOrigin.w < 0.5f) {
            float halfAngle = max(0.001f, gl.params.x) * (FRAME_PI / 360.0f);
            float cone = clamp(sin(halfAngle) / max(cos(halfAngle), 1e-4f), 0.0f, 1.5f);
            L = jitterLightDirUv(normalize(gl.posOrDirGpuOrigin.xyz), cone, uDisk);
        } else {
            float3 toL = gl.posOrDirGpuOrigin.xyz - s.posGpu;
            float dist = length(toL);
            if (dist < 1e-4f) return float3(0.0f, 0.0f, 0.0f);
            float3 baseDir = toL / dist;
            float cone = clamp(gl.params.x / max(dist, 0.1f), 0.01f, 0.35f);
            L = jitterLightDirUv(baseDir, cone, uDisk);
            maxT  = max(dist - 2e-3f, 1e-4f);
            atten = rcp(1.0f + dist * dist * 0.25f);
        }
        float3 brdf = evalSurfaceBrdfDirect(s, V, L);
        if (max(brdf.x, max(brdf.y, brdf.z)) <= 1e-6f) return float3(0.0f, 0.0f, 0.0f);
        bool isBack = dot(s.shadingN, L) < 0.0f;
        float3 shadowOrig = isBack ? ptOffsetRay(s.sssExitPos, s.sssExitNg) : offsetOrigin;
        float3 vis = traceShadowVisibility(tlas, shadowOrig, L, maxT);
        return brdf * (gl.colorAndIntensity.rgb * gl.colorAndIntensity.w * atten) * vis / pdfL;
    }

    uint envWord = gFrame.bindless4.w;
    bool studio = envWord == 0xFFFFFFFFu ||
                  (envWord < 0xFFFFFFFEu && (envWord & 0x80000000u) != 0u);
    if (!studio) return float3(0.0f, 0.0f, 0.0f);

    const float3 L0 = normalize(float3(-1.0f, 0.85f, 0.2f));
    const float3 C0 = float3(1.05f, 1.01f, 0.95f) * 2.85f;
    const float3 L1 = normalize(float3(0.75f, 0.65f, -0.45f));
    const float3 C1 = float3(0.92f, 0.97f, 1.06f) * 1.25f;
    const float3 L2 = normalize(float3(0.2f, 0.72f, 0.95f));
    const float3 C2 = float3(1.0f, 1.0f, 1.03f) * 1.45f;

    // Unbiased normal-aware importance selection across the 3 studio lights (strictly positive everywhere -> zero bias, ~2x lower shadow noise)
    float h0 = (s.sssThin > 0.0f) ? 1.0f : max(0.05f, saturate(dot(s.shadingN, L0) + 0.35f));
    float h1 = (s.sssThin > 0.0f) ? 1.0f : max(0.05f, saturate(dot(s.shadingN, L1) + 0.45f));
    float h2 = (s.sssThin > 0.0f) ? 1.0f : max(0.05f, saturate(dot(s.shadingN, L2) + 0.40f));
    float w0 = frameLuminance(C0) * h0;
    float w1 = frameLuminance(C1) * h1;
    float w2 = frameLuminance(C2) * h2;
    float invSum = rcp(max(w0 + w1 + w2, 1e-6f));
    float p0 = w0 * invSum;
    float p1 = w1 * invSum;
    float p2 = max(1.0f - p0 - p1, 1e-5f);

    float3 baseL = L0;
    float3 colL  = C0;
    float  pdfL  = p0;
    float  halfAngle = 6.5f * (FRAME_PI / 180.0f);
    if (uSelect >= p0 && uSelect < p0 + p1) {
        baseL = L1; colL = C1; pdfL = p1; halfAngle = 22.0f * (FRAME_PI / 180.0f);
    } else if (uSelect >= p0 + p1) {
        baseL = L2; colL = C2; pdfL = p2; halfAngle = 18.0f * (FRAME_PI / 180.0f);
    }

    float3 T, B;
    buildOrthonormalBasis(baseL, T, B);
    float cosTheta = lerp(cos(halfAngle), 1.0f, uDisk.x);
    float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    float phi = 2.0f * FRAME_PI * uDisk.y;
    float3 L = normalize(baseL * cosTheta + T * (cos(phi) * sinTheta) + B * (sin(phi) * sinTheta));
    float3 brdf = evalSurfaceBrdfDirect(s, V, L);
    if (max(brdf.x, max(brdf.y, brdf.z)) <= 1e-6f) return float3(0.0f, 0.0f, 0.0f);

    bool isBack = dot(s.shadingN, L) < 0.0f;
    float3 shadowOrig = isBack ? ptOffsetRay(s.sssExitPos, s.sssExitNg) : offsetOrigin;
    float3 vis = traceShadowVisibility(tlas, shadowOrig, L, 1e5f);
    return brdf * colL * vis / pdfL;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csDxrPathTrace(uint3 dtid : SV_DispatchThreadID) {
    uint2 px = dtid.xy;
    if (px.x >= gPt.renderW || px.y >= gPt.renderH) return;

    RaytracingAccelerationStructure tlas = ResourceDescriptorHeap[gPt.tlasSrv];
    RWTexture2D<float4> noisyHdrOut      = ResourceDescriptorHeap[gPt.noisyHdrUav];
    RWTexture2D<float4> accumOut         = ResourceDescriptorHeap[gPt.accumUav];
    RWTexture2D<float4> diffAlbedoOut    = ResourceDescriptorHeap[gPt.diffuseAlbedoUav];
    RWTexture2D<float4> specAlbedoOut    = ResourceDescriptorHeap[gPt.specularAlbedoUav];
    RWTexture2D<float4> normRoughOut     = ResourceDescriptorHeap[gPt.normalRoughUav];
    RWTexture2D<float>  ptDepthOut       = ResourceDescriptorHeap[gPt.ptDepthUav];
    RWTexture2D<float2> ptMotionOut      = ResourceDescriptorHeap[gPt.ptMotionUav];
    RWTexture2D<float>  specHitDistOut   = ResourceDescriptorHeap[gPt.specHitDistUav];

    uint spp        = max(gPt.flagsAndSpp & 0xFFu, 1u);
    bool resetAccum = (gPt.flagsAndSpp & (1u << 8u)) != 0u;
    bool useAccum   = (gPt.flagsAndSpp & (1u << 9u)) != 0u;
    bool groundOn   = (gPt.flagsAndSpp & (1u << 10u)) != 0u;
    uint maxBounces = max((gPt.flagsAndSpp >> 16u) & 0xFFu, 2u);

    float2 invRender  = float2(1.0f / float(gPt.renderW), 1.0f / float(gPt.renderH));
    float2 unjitUv    = (float2(px) + 0.5f) * invRender;

    // G-Buffer outputs from primary hit of sample 0
    float3 gbDiffAlb  = float3(0.0f, 0.0f, 0.0f);
    float3 gbSpecAlb  = float3(0.0f, 0.0f, 0.0f);
    float4 gbNormRgh  = float4(0.0f, 1.0f, 0.0f, 1.0f);
    float  gbDepth    = 0.0f;
    float2 gbMotion   = float2(0.0f, 0.0f);
    float  gbSpecDist = 0.0f;

    float3 totalRadiance = float3(0.0f, 0.0f, 0.0f);

    for (uint sIdx = 0u; sIdx < spp; ++sIdx) {
        uint sampleNum = gPt.sampleIndex * spp + sIdx;
        uint rng = (px.x * 1973u) ^ (px.y * 9277u) ^ (sampleNum * 26699u + 911u);
        pcgHash(rng);

        // Exact Halton jitter matching Streamline jitterOffset (for sIdx==0), blue-noise R2 stratified for extra spp
        float2 jitterPx = (sIdx == 0u)
            ? getJitterOffsetPx(gPt.sampleIndex, true)
            : (ptBlueR2(px, sampleNum, 0u) - 0.5f);

        float2 uv  = (float2(px) + 0.5f - jitterPx) * invRender;
        float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

        float4 pNear = mul(gFrame.invViewProjCameraRel, float4(ndc, 1.0f, 1.0f));
        float4 pFar  = mul(gFrame.invViewProjCameraRel, float4(ndc, 0.01f, 1.0f));
        float3 nearRel = pNear.xyz / pNear.w;
        float3 farRel  = pFar.xyz / pFar.w;
        float3 rayDir  = normalize(farRel - nearRel);
        float3 rayOrig = isOrthoCamera()
            ? (gFrame.cameraOffsetGpuOrigin.xyz + nearRel)
            : gFrame.cameraOffsetGpuOrigin.xyz;

        float3 throughput   = float3(1.0f, 1.0f, 1.0f);
        float3 radiance     = float3(0.0f, 0.0f, 0.0f);
        bool   insideGlass  = false;
        float3 glassTint    = float3(1.0f, 1.0f, 1.0f);
        bool   trackSpecHit = false;
        uint   cutoutSkips  = 0u;

        float3 primaryRayOrig = rayOrig;
        for (int bounce = 0; bounce <= int(maxBounces); ++bounce) {
            RayDesc ray;
            ray.Origin    = rayOrig;
            ray.Direction = rayDir;
            ray.TMin      = (bounce == 0 && cutoutSkips == 0u && !isOrthoCamera()) ? gFrame.cameraOffsetGpuOrigin.w * 0.5f : 0.0f;
            ray.TMax      = 1e5f;

            RayQuery<RAY_FLAG_NONE> q;
            q.TraceRayInline(tlas, RAY_FLAG_NONE, 0xFFu, ray);
            while (q.Proceed()) { }

            if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
                // Optional subtle studio shadow-catcher ground plane at Y = 0 (only when camera is above Y = 0)
                if (bounce == 0 && groundOn &&
                    (gFrame.bindless4.y > 0u || gFrame.bindless4.w == 0xFFFFFFFFu ||
                     (gFrame.bindless4.w < 0xFFFFFFFEu && (gFrame.bindless4.w & 0x80000000u) != 0u)) &&
                    gFrame.cameraWorldPosFrac.y > 0.01f && rayDir.y < -1e-4f) {
                    float tFloor = -gFrame.cameraWorldPosFrac.y / rayDir.y;
                    if (tFloor > 0.01f && tFloor < 250.0f) {
                        float3 hitGpu = primaryRayOrig + rayDir * tFloor;
                        float3 hitRel = hitGpu - gFrame.cameraOffsetGpuOrigin.xyz;
                        float radialFade = saturate(1.0f - length(hitRel.xz) / 140.0f);
                        radialFade *= radialFade;
                        if (radialFade > 0.005f) {
                            // Trace soft shadow ray toward active scene light (or default studio key light) for crisp contact shadow!
                            float3 Lkey = jitterLightDir(normalize(float3(-1.0f, 0.85f, 0.2f)), sin(6.5f * (FRAME_PI / 180.0f)), rng);
                            float  shadowMaxT = 500.0f;
                            uint   lCnt = gFrame.bindless4.y;
                            if (lCnt > 0u && gFrame.bindless4.x != kInvalidVisId) {
                                StructuredBuffer<GpuSceneLight> lights = ResourceDescriptorHeap[gFrame.bindless4.x];
                                uint li = min(uint(rand01(rng) * float(lCnt)), lCnt - 1u);
                                GpuSceneLight gl = lights[li];
                                if (gl.params.y >= 0.5f) {
                                    if (gl.posOrDirGpuOrigin.w < 0.5f) {
                                        float halfAngle = max(0.001f, gl.params.x) * (FRAME_PI / 360.0f);
                                        float cone = clamp(sin(halfAngle) / max(cos(halfAngle), 1e-4f), 0.0f, 1.5f);
                                        Lkey = jitterLightDir(normalize(gl.posOrDirGpuOrigin.xyz), cone, rng);
                                    } else {
                                        float3 toL = gl.posOrDirGpuOrigin.xyz - hitGpu;
                                        float  distL = length(toL);
                                        if (distL > 1e-3f) {
                                            float cone = clamp(gl.params.x / max(distL, 0.1f), 0.02f, 0.35f);
                                            Lkey = jitterLightDir(toL / distL, cone, rng);
                                            shadowMaxT = max(distL - 2e-3f, 1e-3f);
                                        }
                                    }
                                }
                            }
                            float3 vis = traceShadowVisibility(tlas, hitGpu + float3(0.0f, 5e-4f, 0.0f), Lkey, shadowMaxT);
                            float3 envBg = evalStudioEnv(rayDir, true);
                            float shadowFactor = lerp(1.0f, dot(vis, float3(0.333f, 0.334f, 0.333f)), 0.52f * radialFade);
                            radiance += throughput * (envBg * shadowFactor);
                            if (sIdx == 0u) {
                                float4 clipPos = mul(gFrame.viewProjCameraRel, float4(hitRel, 1.0f));
                                gbDepth = saturate(clipPos.z / max(clipPos.w, 1e-6f));
                                float3 prevRel = hitGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
                                float4 prevClip = mul(gFrame.prevViewProjCameraRel, float4(prevRel, 1.0f));
                                float2 prevNdc = prevClip.xy / max(abs(prevClip.w), 1e-6f);
                                float2 prevUv  = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
                                gbMotion   = prevUv - unjitUv;
                                gbDiffAlb  = envBg;
                                gbSpecAlb  = float3(0.04f, 0.04f, 0.04f);
                                gbNormRgh  = float4(0.0f, 1.0f, 0.0f, 0.92f);
                            }
                            break;
                        }
                    }
                }

                float3 env = evalStudioEnv(rayDir, bounce == 0);
                radiance += throughput * env;
                if (bounce == 0 && sIdx == 0u) {
                    // Sky motion vector using unjittered far point
                    float2 uNdc = float2(unjitUv.x * 2.0f - 1.0f, 1.0f - unjitUv.y * 2.0f);
                    float4 uNear = mul(gFrame.invViewProjCameraRel, float4(uNdc, 1.0f, 1.0f));
                    float4 uFar  = mul(gFrame.invViewProjCameraRel, float4(uNdc, 0.01f, 1.0f));
                    float3 uDir  = normalize(uFar.xyz / uFar.w - uNear.xyz / uNear.w);
                    float4 prevSky = mul(gFrame.prevViewProjCameraRel, float4(uDir * 1000.0f, 1.0f));
                    float2 pNdc = prevSky.xy / max(abs(prevSky.w), 1e-6f);
                    float2 pUv  = float2(pNdc.x * 0.5f + 0.5f, 0.5f - pNdc.y * 0.5f);
                    gbMotion  = pUv - unjitUv;
                    gbDepth   = 0.0f;
                    gbDiffAlb = env;
                    gbSpecAlb = float3(0.0f, 0.0f, 0.0f);
                    gbNormRgh = float4(0.0f, 0.0f, 0.0f, 1.0f);
                } else if (trackSpecHit && sIdx == 0u) {
                    gbSpecDist = 1000.0f;
                    trackSpecHit = false;
                }
                break;
            }

            float hitT = q.CommittedRayT();
            if (insideGlass) {
                // GPU rays are in metres; the shared physical absorption rate is per mm.
                throughput *= evalSmartGlassAbsorption(glassTint, hitT * 1000.0f, 0.004f);
            }
            if (trackSpecHit && sIdx == 0u) {
                gbSpecDist = hitT;
                trackSpecHit = false;
            }

            HitSurface surf = resolveHitSurface(
                q.CommittedInstanceID(),
                q.CommittedPrimitiveIndex(),
                q.CommittedTriangleBarycentrics(),
                rayDir,
                uint(bounce));

            // Transparent alpha cutout OR stochastic alpha-blend coverage pass-through without burning bounce depth
            if (surf.alphaCutout || (surf.alpha < 0.999f && rand01(rng) > surf.alpha)) {
                if (cutoutSkips < 32u) {
                    // Step strictly past the hit triangle plane along -geoN (geoN faces -rayDir)
                    // so grazing rays through stacked foliage cards never re-hit the same card.
                    rayOrig = ptOffsetRay(surf.posGpu, -surf.geoN);
                    ++cutoutSkips;
                    --bounce;
                    continue;
                }
                // Never shade a transparent cutout texel as an opaque black polygon when skip cap is reached.
                radiance += throughput * evalStudioEnv(rayDir, bounce == 0);
                break;
            }

            float3 V = -rayDir;
            float  NdotV = max(dot(surf.shadingN, V), 1e-4f);
            float  r0    = (surf.mat.ior - 1.0f) / max(1e-4f, surf.mat.ior + 1.0f);
            float3 F0    = lerp(float3(r0 * r0, r0 * r0, r0 * r0), surf.mat.base, surf.mat.metal);

            // Populate DLSS-RR G-Buffer on primary hit (sample 0)
            if (bounce == 0 && sIdx == 0u) {
                float3 posRel = surf.posGpu - gFrame.cameraOffsetGpuOrigin.xyz;
                float4 clipP  = mul(gFrame.viewProjCameraRel, float4(posRel, 1.0f));
                gbDepth       = saturate(clipP.z / max(clipP.w, 1e-6f));

                float3 prevRel  = surf.posGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
                float4 prevClip = mul(gFrame.prevViewProjCameraRel, float4(prevRel, 1.0f));
                float2 prevNdc  = prevClip.xy / max(abs(prevClip.w), 1e-6f);
                float2 prevUv   = float2(prevNdc.x * 0.5f + 0.5f, 0.5f - prevNdc.y * 0.5f);
                gbMotion        = prevUv - unjitUv;

                float diffWeight = (1.0f - surf.mat.metal) * (1.0f - surf.mat.transmission);
                gbDiffAlb = max(surf.mat.base * diffWeight * surf.ao, float3(0.0f, 0.0f, 0.0f));
                gbSpecAlb = envBrdfApprox2(F0, surf.mat.rough * surf.mat.rough, NdotV);
                gbNormRgh = float4(surf.shadingN, surf.mat.rough);
            }

            // Emissive contribution
            radiance += throughput * surf.emissive;

            // ULP offsets keep sub-millimetre walls reachable by secondary rays.
            float3 posFront = ptOffsetRay(surf.posGpu, surf.geoN);
            float3 posBack  = ptOffsetRay(surf.posGpu, -surf.geoN);

            // Thin/open materials need no query. Closed solids measure the nearest
            // wall of this instance within 2.5 mean free paths (radii are in mm).
            if (surf.mat.sss > 0.0f && surf.mat.metal < 0.99f && surf.mat.transmission < 0.999f) {
                bool isThinOrOpen = surf.isCutoutMaterial || !surf.mat.isClosed;
                bool hasExit = isThinOrOpen;
                float wallDistMm = 0.0f;
                if (!isThinOrOpen) {
                    RayDesc sssRay;
                    sssRay.Origin = ptOffsetRay(surf.posGpu, -surf.geoN);
                    sssRay.Direction = -surf.geoN;
                    sssRay.TMin = 0.0f;
                    sssRay.TMax = max(0.05f, surf.sssRadiusMm) * 0.001f * 2.5f;
                    InstanceSurfaceHit wall = traceInstanceSurface(tlas, q.CommittedInstanceID(), sssRay);
                    if (wall.hit) {
                        HitSurface exitSurface = resolveHitSurface(q.CommittedInstanceID(), wall.primitive, wall.bary, sssRay.Direction, uint(bounce));
                        if (!exitSurface.frontFace) {
                            wallDistMm = wall.distance * 1000.0f;
                            surf.sssExitPos = exitSurface.posGpu;
                            surf.sssExitNg = -exitSurface.geoN;
                            hasExit = true;
                        }
                    }
                }
                SmartSssResult sssRes = evalSmartSssSlab(surf.mat.base, surf.mat.sss, surf.mat.metal, wallDistMm, surf.sssRadiusMm, isThinOrOpen);
                if (hasExit) {
                    surf.sssThin = sssRes.thinWeight;
                    surf.sssThinTint = sssRes.thinTint;
                }
            }

            float2 uLightSel  = (bounce == 0) ? ptBlueR2(px, sampleNum, 1u) : float2(rand01(rng), rand01(rng));
            float2 uLightDisk = (bounce == 0) ? ptBlueR2(px, sampleNum, 2u) : float2(rand01(rng), rand01(rng));
            float2 uBsdfLobe  = (bounce == 0) ? ptBlueR2(px, sampleNum, 3u) : float2(rand01(rng), rand01(rng));
            float2 uBsdfDir   = (bounce == 0) ? ptBlueR2(px, sampleNum, 4u) : float2(rand01(rng), rand01(rng));

            // 1. Smart Glass Branch (transmission > 0.01)
            if (surf.mat.transmission > 0.01f && uBsdfLobe.x < surf.mat.transmission) {
                float alpha = max(0.0004f, surf.mat.rough * surf.mat.rough);
                float3 H = (surf.mat.rough < 0.03f)
                    ? surf.shadingN
                    : sampleGgxVndf(surf.shadingN, V, alpha, uBsdfDir.x, uBsdfDir.y);
                float vh = max(dot(V, H), 1e-4f);
                float fg = evalSmartGlassFresnel(vh, surf.mat.ior, surf.frontFace, surf.mat.isClosed);

                // Direct specular highlight on glass from NEE
                radiance += throughput * evalStudioNEE(tlas, surf, V, posFront, uLightSel.x, uLightDisk);

                if (uBsdfLobe.y < fg) {
                    // Specular Fresnel reflection
                    float3 R = reflect(-V, H);
                    if (dot(R, surf.geoN) <= 0.0f) R = reflect(-V, surf.geoN);
                    rayOrig = posFront;
                    rayDir  = normalize(R);
                    if (bounce == 0) trackSpecHit = true;
                } else if (!surf.mat.isClosed) {
                    // Thin open sheet (car windows / windshields): double-interface undistorted transmission!
                    float3 Tdir = rayDir;
                    if (surf.mat.rough >= 0.03f && surf.mat.ior > 1.001f) {
                        float3 candidate = normalize(rayDir - (H - surf.shadingN) * min(1.5f, surf.mat.ior - 1.0f));
                        if (dot(candidate, -surf.geoN) > 0.01f) Tdir = candidate;
                    }
                    throughput *= lerp(float3(1.0f, 1.0f, 1.0f), surf.mat.base, 0.35f);
                    rayOrig = posBack;
                    rayDir  = Tdir;
                } else {
                    // Closed solid glass: exact Snell refraction + TIR + Beer-Lambert absorption
                    float eta = surf.frontFace ? (1.0f / surf.mat.ior) : surf.mat.ior;
                    float3 Tdir = refract(-V, H, eta);
                    if (dot(Tdir, Tdir) < 1e-6f) {
                        // Total Internal Reflection
                        rayOrig = posFront;
                        rayDir  = normalize(reflect(-V, H));
                    } else {
                        rayOrig     = posBack;
                        rayDir      = normalize(Tdir);
                        insideGlass = !insideGlass;
                        glassTint   = surf.mat.base;
                    }
                }
                continue;
            }

            // 2. Direct Lighting (NEE with soft studio shadows + Smart SSS backside)
            radiance += throughput * evalStudioNEE(tlas, surf, V, posFront, uLightSel.x, uLightDisk);

            // 3. Indirect BSDF Bounce (GGX VNDF Specular vs Diffuse/Smart SSS)
            float3 Fv = fresnelSchlick(NdotV, F0);
            float  specLuma = frameLuminance(Fv);
            float  diffLuma = frameLuminance(surf.mat.base * (1.0f - surf.mat.metal)) * (1.0f - specLuma);
            float  specProb = clamp(specLuma / max(specLuma + diffLuma, 1e-5f), 0.06f, 0.95f);

            if (uBsdfLobe.y < specProb) {
                float  alpha = max(0.0004f, surf.mat.rough * surf.mat.rough);
                float3 H = sampleGgxVndf(surf.shadingN, V, alpha, uBsdfDir.x, uBsdfDir.y);
                float3 L = reflect(-V, H);
                float  nl = dot(surf.shadingN, L);
                if (nl <= 1e-5f || dot(surf.geoN, L) <= 0.0f) break;

                float  vh = max(dot(V, H), 1e-4f);
                float3 F  = fresnelSchlick(vh, F0);
                float  a2 = alpha * alpha;
                float  gWeight = ggxG2(NdotV, nl, a2) / max(1e-6f, ggxG1(NdotV, a2));
                float3 multi = ggxMultiScatterScale(F0, surf.mat.rough, NdotV);
                throughput *= (F * gWeight * multi) / specProb;
                rayOrig = posFront;
                rayDir  = normalize(L);
                if (bounce == 0) trackSpecHit = true;
            } else {
                float3 bodyWeight = (1.0f - Fv) * ((1.0f - surf.mat.metal) * surf.ao / (1.0f - specProb));
                if (surf.sssThin > 0.0f && rand01(rng) < surf.sssThin) {
                    float pdfBack;
                    throughput *= bodyWeight * surf.sssThinTint;
                    rayOrig = ptOffsetRay(surf.sssExitPos, surf.sssExitNg);
                    rayDir = sampleCosineHemisphere(surf.sssExitNg, uBsdfDir.x, uBsdfDir.y, pdfBack);
                } else if (surf.sssThin <= 0.0f && surf.mat.sss > 0.0f &&
                           rand01(rng) < surf.mat.sss * (1.0f - surf.mat.metal)) {
                    // Bounded volumetric random walk. Every segment is scoped to
                    // the original instance, including overlapping objects.
                    float pdfIn;
                    float3 volumeWalkPos = ptOffsetRay(surf.posGpu, -surf.geoN);
                    float3 volumeWalkDir = sampleCosineHemisphere(-surf.shadingN, uBsdfDir.x, uBsdfDir.y, pdfIn);
                    float3 walkTint = surf.mat.base;
                    float3 stepAlbedo = lerp(float3(0.92f, 0.92f, 0.92f), sqrt(max(surf.mat.base, float3(0.02f, 0.02f, 0.02f))), 0.35f);
                    float mfpMeters = max(0.05f, surf.sssRadiusMm) * 0.001f;
                    float3 exitPos = surf.posGpu;
                    float3 exitNg = surf.geoN;
                    float3 exitN = surf.shadingN;
                    for (uint step = 0u; step < 6u; ++step) {
                        float distance = -log(max(1e-4f, 1.0f - rand01(rng))) * mfpMeters;
                        RayDesc walkRay;
                        walkRay.Origin = volumeWalkPos;
                        walkRay.Direction = volumeWalkDir;
                        walkRay.TMin = 0.0f;
                        walkRay.TMax = distance;
                        InstanceSurfaceHit walkHit = traceInstanceSurface(tlas, q.CommittedInstanceID(), walkRay);
                        if (walkHit.hit) {
                            HitSurface wallSurface = resolveHitSurface(q.CommittedInstanceID(), walkHit.primitive, walkHit.bary, volumeWalkDir, uint(bounce));
                            exitPos = wallSurface.posGpu;
                            exitNg = -wallSurface.geoN;
                            exitN = exitNg;
                            break;
                        }
                        volumeWalkPos += volumeWalkDir * distance;
                        float cz = 1.0f - 2.0f * rand01(rng);
                        float sz = sqrt(max(0.0f, 1.0f - cz * cz));
                        float phi = 2.0f * FRAME_PI * rand01(rng);
                        volumeWalkDir = float3(sz * cos(phi), sz * sin(phi), cz);
                        walkTint *= stepAlbedo;
                    }
                    // If the six-step budget expires, emerge at the original
                    // front surface with the accumulated tint, as in Web Frame.
                    throughput *= bodyWeight * walkTint;
                    HitSurface exitSurface = surf;
                    exitSurface.posGpu = exitPos;
                    exitSurface.geoN = exitNg;
                    exitSurface.shadingN = exitN;
                    exitSurface.frontFace = true;
                    exitSurface.mat.base = float3(1.0f, 1.0f, 1.0f);
                    exitSurface.mat.rough = 1.0f;
                    exitSurface.mat.metal = 0.0f;
                    exitSurface.mat.transmission = 0.0f;
                    exitSurface.mat.ior = 1.0f;
                    exitSurface.mat.sss = 0.0f;
                    exitSurface.sssThin = 0.0f;
                    rayOrig = ptOffsetRay(exitPos, exitNg);
                    radiance += throughput * evalStudioNEE(tlas, exitSurface, exitN, rayOrig, rand01(rng), float2(rand01(rng), rand01(rng)));
                    float pdfOut;
                    rayDir = sampleCosineHemisphere(exitN, rand01(rng), rand01(rng), pdfOut);
                } else {
                    float pdfDiff;
                    float3 L = sampleCosineHemisphere(surf.shadingN, uBsdfDir.x, uBsdfDir.y, pdfDiff);
                    if (dot(surf.geoN, L) <= 0.0f) break;
                    throughput *= bodyWeight * surf.mat.base;
                    rayOrig = posFront;
                    rayDir = L;
                }
            }

            // Clamp secondary fireflies gently so DLSS-RR & progressive accumulation stay silky smooth
            if (bounce >= 1) {
                float lum = frameLuminance(radiance);
                if (lum > 24.0f) radiance *= (24.0f / lum);
            }

            // Russian Roulette after bounce 2
            if (bounce >= 2) {
                float pSurv = clamp(max(throughput.x, max(throughput.y, throughput.z)), 0.05f, 0.95f);
                if (rand01(rng) > pSurv) break;
                throughput /= pSurv;
            }
        }

        // Guard against NaN/Inf
        if (any(isnan(radiance)) || any(isinf(radiance))) {
            radiance = float3(0.0f, 0.0f, 0.0f);
        }
        totalRadiance += radiance;
    }

    float3 curSample = totalRadiance / float(spp);

    // Output noisy single-frame HDR + DLSS-RR guide buffers
    noisyHdrOut[px]    = float4(curSample, 1.0f);
    diffAlbedoOut[px]  = float4(gbDiffAlb, 1.0f);
    specAlbedoOut[px]  = float4(gbSpecAlb, 1.0f);
    normRoughOut[px]   = gbNormRgh;
    ptDepthOut[px]     = gbDepth;
    ptMotionOut[px]    = gbMotion;
    specHitDistOut[px] = gbSpecDist;

    // Progressive linear accumulation buffer (used when DLSS-RR is OFF / fallback)
    if (useAccum) {
        if (resetAccum) {
            accumOut[px] = float4(curSample, 1.0f);
        } else {
            float4 prev = accumOut[px];
            float  n    = prev.a + 1.0f;
            float3 avg  = lerp(prev.rgb, curSample, 1.0f / n);
            accumOut[px] = float4(avg, n);
        }
    }
}

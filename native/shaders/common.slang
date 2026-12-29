#pragma once

#include "shared/frame_pbr.slang"
#include "shared/frame_viewport_math.slang"

// Shared Frame Native DX12 (SM 6.6 Bindless) shader structs & math.
// Every struct layout matches C++ static_assert sizes exactly.

struct FrameConstants {
    float4x4 viewProjCameraRel;      // 64B
    float4x4 invViewProjCameraRel;   // 64B
    float4x4 prevViewProjCameraRel;  // 64B
    float4x4 viewCameraRel;          // 64B
    float4x4 prevViewCameraRel;      // 64B (total 320B)

    float4   frustumPlanes[6];       // 96B (total 416B)

    float4   cameraOffsetGpuOrigin;     // xyz = camPos - gpuOrigin, w = nearPlane
    float4   prevCameraOffsetGpuOrigin; // xyz = prev (camPos - gpuOrigin), w = fovYRad
    float4   cameraWorldPosFrac;        // xyz = camPos wrapped for grid phase, w = timeSec
    float4   viewportSize;              // x = W, y = H, z = 1/W, w = 1/H
    float4   hizParams;                 // x = hizW, y = hizH, z = hizMips, w = enableHiZ
    float4   projParams;                // x = P00, y = P11, z = prevP00, w = prevP11 (total 512B)

    uint4    counts;                    // x = instanceCount, y = maxAmpItems, z = shadingMode, w = frameIdx
    uint4    bindless0;                 // x = instancesSrv, y = meshesSrv, z = verticesSrv, w = meshletsSrv
    uint4    bindless1;                 // x = meshletVertsSrv, y = meshletTrisSrv, z = hizSrv, w = visBufSrv
    uint4    bindless2;                 // x = depthSrv, y = colorOutUav, z = motionOutUav, w = pickPixelPacked
    uint4    bindless3;                 // x = materialsSrv, y = meshMatTableSrv, z = materialCount, w = flags
    uint4    bindless4;                 // x = lightsSrv, y = lightCount, z = viewFlags (bit0=isOrtho, bits1..2=viewKind), w = pad
    // Total = 608 bytes (padded cleanly for CBV)
};

struct GpuSceneLight {
    float4 posOrDirGpuOrigin; // xyz = direction toward light (w=0) or position relative to gpuOrigin (w=1)
    float4 colorAndIntensity; // rgb = linear color, w = intensity
    float4 params;            // x = radius, y = positive sharpness when enabled, zw = raster energy and path flux
};

ConstantBuffer<FrameConstants> gFrame : register(b1);

SamplerState gSampLinearClamp : register(s0);
SamplerState gSampPointClamp  : register(s1);
SamplerState gSampLinearWrap  : register(s2);
SamplerState gSampMinClamp    : register(s3);

struct GpuInstanceData {
    float4 r0;
    float4 r1;
    float4 r2;
    float4 sphereGpuOrigin; // xyz relative to gpuOrigin, w = world radius
    uint   meshIndex;
    uint   colorRgba8;
    uint   flagsAndMaterial;
    uint   entityRaw;
};

struct GpuMeshDesc {
    uint vertexBase;
    uint meshletBase;
    uint meshletCount;       // Exact LOD0 meshlet count
    uint meshletVertexBase;
    uint meshletTriangleBase;
    uint totalTriangles;
    uint lod1MeshletOffset;  // Mesh-local offset for compact silhouette LOD1
    uint lod1CountAndFlags;  // Low 16 bits = lod1MeshletCount; bit 27 = kMeshHasCustomUvProjFlag; bit 30 = kMeshHasAuthoredUvFlag; bit 31 = kMeshClosedSolidFlag
    uint matTableBase;       // Offset into meshMatTable[]
    uint matTableCount;
    float curvBendInvMax;    // 1 / 95th-percentile local Bend curvature (Web parity)
    float curvGaussInvMax;   // 1 / 95th-percentile local Gaussian sqrt(|K|) curvature
    float4 uvProjInvR0;      // 3x4 affine inverse of local uvProjectionMatrix
    float4 uvProjInvR1;
    float4 uvProjInvR2;
    float4 uvProjNormR0;     // 3x3 covector normal pullback matrix
    float4 uvProjNormR1;
    float4 uvProjNormR2;
};

struct GpuMaterial {
    float4 baseColorAndEmissive; // rgb = linear albedo, w = emissive (emm / 100)
    float4 surfaceParams;        // x = rough, y = metal, z = opacity (1 - opac/100), w = bump
    float4 opticalParams;        // x = ior, y = sss, z = sssRadius, w = aoStrength
    float4 alphaNormalParams;    // x = alphaMode, y = alphaCutoff, z = heightBump, w = normalY
    uint4  mapSrv0;              // x = color, y = opacity, z = emission, w = metalRough
    uint4  mapSrv1;              // x = rough, y = metal, z = normal, w = ao
    uint4  channels;             // x = opacityCh, y = roughCh, z = metalCh, w = aoCh
    uint4  flags;                // x bit0 = hasAnyMap
};

struct GpuVertex {
    float3 pos;
    uint   octNormal;
    float2 uv;
    uint   edgeFlags;
    uint   pad;
};

struct GpuMeshlet {
    uint   vertexOffset;
    uint   triangleOffset;
    uint   vertexCount;
    uint   triangleCount;
    float3 boundCenter;
    float  boundRadius;
    float3 coneAxis;
    float  coneCutoff;
};

// Compact surviving meshlet emitted directly to Direct Mesh Shader (MS+PS, zero Amplification Shader!)
struct DrawMeshlet {
    uint instanceIdx;
    uint localMeshlet;
};

// Chunk of up to 64 meshlets from a large hero mesh (>8 meshlets), culled by 64-lane csCullLargeMeshlets
struct LargeMeshItem {
    uint instanceIdx;
    uint mlStart;
    uint mlCount;
    uint pad;
};

struct PickResult {
    uint  entityRaw;
    uint  instanceIdx;
    uint  meshletAndTri;
    float depth;
    float3 hitPosCamRel;
    uint  hitValid;
};

struct UiQuad {
    float4 rectPx;       // x0, y0, x1, y1 in physical pixels
    float4 uvRect;       // u0, v0, u1, v1 (for text/image)
    float4 clipRectPx;   // x0, y0, x1, y1 scissor
    uint   colorRgba8;
    uint   borderRgba8;
    float  radiusPx;
    float  borderWidthPx;
    uint   kindAndTex;   // bits [0..7]: 0=SolidRect, 1=TextGlyph, 2=ColorPreview; bits [8..31]: srvIdx
    uint   pad0;
    uint   pad1;
    uint   pad2;
};

static const uint kEntityVisible           = 1u << 0;
static const uint kEntitySelected          = 1u << 1;
static const uint kEntityHovered           = 1u << 2;
static const uint kEntityMoving            = 1u << 3;
static const uint kEntityUseMaterialId          = 1u << 4;
static const uint kGpuInstanceOverrideMeshMats  = 1u << 5;
static const uint kEntityCurvatureBend          = 1u << 6;
static const uint kEntityCurvatureGaussian = 1u << 7;
static const uint kFrameFlagTransComposite    = 1u << 0;
static const uint kFrameFlagHasActiveCurv     = 1u << 1;
static const uint kFrameFlagHasSoftSelection  = 1u << 2;
static const uint kFrameFlagHideGrid          = 1u << 3;
static const uint kFrameFlagTransformBgCache  = 1u << 4;
static const uint kMeshHasCustomUvProjFlag    = 1u << 27;
static const uint kMeshHasSoftWeightsFlag     = 1u << 28;
static const uint kMeshHasCurvatureMaskFlag   = 1u << 29;
static const uint kMeshHasAuthoredUvFlag      = 1u << 30;
static const uint kMeshClosedSolidFlag        = 1u << 31;
static const uint kTriIdxMask              = 0x3Fu;
static const uint kTriEdgeBcBit            = 1u << 6;
static const uint kTriEdgeCaBit            = 1u << 7;
static const uint kTriEdgeAbBit            = 1u << 14;
static const uint kTriHasEdgeMaskBit       = 1u << 15;
static const uint kTriCurvatureMaskBit     = 1u << 22;
static const uint kVisTransparentBit       = 0x80000000u;
static const uint kInvalidVisId            = 0xFFFFFFFFu;
static const uint kMeshDispatchDimX        = 1024u;

// Large palettes append packed high bytes, or full slots above 65535 entries.
// LOD1 proxy triangles have no per-face material.
inline uint triangleMaterial(GpuMeshDesc mesh, uint flags, uint triangle, uint slot) {
    if ((flags & kGpuInstanceOverrideMeshMats) == 0u && gFrame.bindless3.y != kInvalidVisId &&
        (slot != 0u || mesh.matTableCount > 255u)) {
        StructuredBuffer<uint> table = ResourceDescriptorHeap[gFrame.bindless3.y];
        if (mesh.matTableCount > 255u && triangle < mesh.totalTriangles) {
            uint extra = mesh.matTableBase + mesh.matTableCount;
            if (mesh.matTableCount > 65535u) slot = table[extra + triangle];
            else {
                uint high = table[extra + (triangle >> 2u)];
                slot |= ((high >> ((triangle & 3u) * 8u)) & 255u) << 8u;
            }
        }
        if (slot != 0u && slot <= mesh.matTableCount) return table[mesh.matTableBase + slot - 1u];
    }
    return (flags & kEntityUseMaterialId) != 0u ? (flags >> 8u) & 0xFFFFFFu : kInvalidVisId;
}

inline float3 transformPointGpuOrigin(GpuInstanceData inst, float3 p) {
    return float3(
        dot(inst.r0.xyz, p) + inst.r0.w,
        dot(inst.r1.xyz, p) + inst.r1.w,
        dot(inst.r2.xyz, p) + inst.r2.w
    );
}

inline float3 transformPointUvProj(GpuMeshDesc mesh, float3 p) {
    if ((mesh.lod1CountAndFlags & kMeshHasCustomUvProjFlag) == 0u) return p;
    return float3(
        dot(mesh.uvProjInvR0.xyz, p) + mesh.uvProjInvR0.w,
        dot(mesh.uvProjInvR1.xyz, p) + mesh.uvProjInvR1.w,
        dot(mesh.uvProjInvR2.xyz, p) + mesh.uvProjInvR2.w
    );
}

inline float3 transformVecUvProj(GpuMeshDesc mesh, float3 v) {
    if ((mesh.lod1CountAndFlags & kMeshHasCustomUvProjFlag) == 0u) return v;
    return float3(
        dot(mesh.uvProjInvR0.xyz, v),
        dot(mesh.uvProjInvR1.xyz, v),
        dot(mesh.uvProjInvR2.xyz, v)
    );
}

inline float3 transformNormalUvProj(GpuMeshDesc mesh, float3 n) {
    if ((mesh.lod1CountAndFlags & kMeshHasCustomUvProjFlag) == 0u) return n;
    float3 r = float3(
        dot(mesh.uvProjNormR0.xyz, n),
        dot(mesh.uvProjNormR1.xyz, n),
        dot(mesh.uvProjNormR2.xyz, n)
    );
    float l2 = dot(r, r);
    return l2 > 1e-20f ? (r * rsqrt(l2)) : n;
}

inline float3 transformVectorWorld(GpuInstanceData inst, float3 v) {
    return float3(
        dot(inst.r0.xyz, v),
        dot(inst.r1.xyz, v),
        dot(inst.r2.xyz, v)
    );
}

inline float3 transformNormalWorld(GpuInstanceData inst, float3 n) {
    // Cofactor / inverse-transpose of 3x3 linear matrix handles non-uniform scale & shear accurately
    float3 c0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
    float3 c1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
    float3 c2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
    float3 r0 = cross(c1, c2);
    float3 r1 = cross(c2, c0);
    float3 r2 = cross(c0, c1);
    float det = dot(c0, r0);
    float signDet = det < 0.0f ? -1.0f : 1.0f;
    float3 wn = r0 * n.x + r1 * n.y + r2 * n.z;
    return normalize(wn * signDet);
}

inline float3 unpackOctNormal(uint packed) {
    return frameUnpackOctNormal16(packed);
}

inline float4 unpackRgba8(uint c) {
    return float4(
        float(c & 0xFFu),
        float((c >> 8) & 0xFFu),
        float((c >> 16) & 0xFFu),
        float((c >> 24) & 0xFFu)
    ) * (1.0f / 255.0f);
}

inline bool frustumTestSphere(float3 centerCamRel, float radius) {
    [unroll]
    for (int i = 0; i < 5; ++i) {
        float4 p = gFrame.frustumPlanes[i];
        if (dot(p.xyz, centerCamRel) + p.w < -radius) return false;
    }
    return true;
}

// Analytical perspective sphere screen-space AABB projection (Mara & McGuire 2013)
// View space is right-handed (-Z forward). Returns true if valid in front of near plane.
inline bool projectSphereToUv(float3 viewCenter, float radius, float P00, float P11, float nearPlane,
                              out float4 outUvRect, out float outNearestRevZ) {
    float z = -viewCenter.z; // Positive distance forward
    if (z - radius <= nearPlane) {
        outUvRect = float4(0.0f, 0.0f, 1.0f, 1.0f);
        outNearestRevZ = 1.0f;
        return false; // Straddles near plane -> cannot Hi-Z cull
    }

    float3 c = float3(viewCenter.x, viewCenter.y, z);
    float2 cx = float2(c.x, c.z);
    float  vx2 = dot(cx, cx) - radius * radius;
    float  vx = sqrt(max(vx2, 1e-6f));
    float  minX = (vx * c.x - radius * c.z) / (vx * c.z + radius * c.x);
    float  maxX = (vx * c.x + radius * c.z) / (vx * c.z - radius * c.x);

    float2 cy = float2(c.y, c.z);
    float  vy2 = dot(cy, cy) - radius * radius;
    float  vy = sqrt(max(vy2, 1e-6f));
    float  minY = (vy * c.y - radius * c.z) / (vy * c.z + radius * c.y);
    float  maxY = (vy * c.y + radius * c.z) / (vy * c.z - radius * c.y);

    // Handle silhouette crossing behind eye (denominator flip)
    if (vx * c.z + radius * c.x <= 0.0f) minX = -10.0f;
    if (vx * c.z - radius * c.x <= 0.0f) maxX =  10.0f;
    if (vy * c.z + radius * c.y <= 0.0f) minY = -10.0f;
    if (vy * c.z - radius * c.y <= 0.0f) maxY =  10.0f;

    // Convert NDC [-1, 1] to DX12 texture UV [0, 1] (top-left origin: V flips Y)
    float u0 = saturate(minX * P00 * 0.5f + 0.5f);
    float u1 = saturate(maxX * P00 * 0.5f + 0.5f);
    float v0 = saturate(0.5f - maxY * P11 * 0.5f);
    float v1 = saturate(0.5f - minY * P11 * 0.5f);

    outUvRect = float4(u0, v0, u1, v1);
    outNearestRevZ = saturate(nearPlane / max(z - radius, nearPlane));
    return true;
}

inline bool isOrthoCamera() {
    return (gFrame.bindless4.z & 1u) != 0u;
}

inline uint cameraViewKind() {
    return (gFrame.bindless4.z >> 1u) & 3u;
}

inline float cameraDpiScale() {
    uint fixed = gFrame.bindless4.z >> 16u;
    return (fixed > 0u) ? max(float(fixed) * (1.0f / 256.0f), 0.5f) : 1.0f;
}

inline bool isOccludedByHiZ(float3 centerCamRel, float radius, float4x4 viewMat, float4x4 viewProjMat, float P00, float P11, float nearPlane) {
    if (gFrame.hizParams.w < 0.5f || gFrame.bindless1.z == kInvalidVisId) return false;
    float3 viewPos = mul((float3x3)viewMat, centerCamRel);
    float4 uvRect;
    float nearestRevZ;
    if (isOrthoCamera()) {
        float3 camFwd = normalize(-viewMat[2].xyz);
        float3 pNear  = centerCamRel - camFwd * radius;
        float  zRev   = dot(viewProjMat[2].xyz, pNear) + viewProjMat[2].w;
        if (zRev >= 1.0f || zRev <= 0.0f) return false;
        float ndcX = viewPos.x * P00;
        float ndcY = viewPos.y * P11;
        float rx   = radius * abs(P00);
        float ry   = radius * abs(P11);
        uvRect = float4(
            saturate((ndcX - rx) * 0.5f + 0.5f),
            saturate(0.5f - (ndcY + ry) * 0.5f),
            saturate((ndcX + rx) * 0.5f + 0.5f),
            saturate(0.5f - (ndcY - ry) * 0.5f));
        nearestRevZ = saturate(zRev);
    } else {
        if (!projectSphereToUv(viewPos, radius, P00, P11, nearPlane, uvRect, nearestRevZ)) {
            return false;
        }
    }

    uint mipCount = max(uint(gFrame.hizParams.z), 1u);
    uint hizW     = max(uint(gFrame.hizParams.x), 1u);
    uint hizH     = max(uint(gFrame.hizParams.y), 1u);
    float2 rectSizePx = max((uvRect.zw - uvRect.xy) * float2(float(hizW), float(hizH)), float2(1.0f, 1.0f));
    float  maxDim     = max(rectSizePx.x, rectSizePx.y);
    uint   mip        = min(uint(ceil(log2(maxDim))), mipCount - 1u);

    uint  mipW = max(hizW >> mip, 1u);
    uint  mipH = max(hizH >> mip, 1u);
    uint2 maxC = uint2(mipW - 1u, mipH - 1u);
    uint2 tMin = min(uint2(floor(uvRect.xy * float2(float(mipW), float(mipH)))), maxC);
    uint2 tMax = min(uint2(floor(uvRect.zw * float2(float(mipW), float(mipH)))), maxC);
    // Guarantee the 2x2 corner fetches cover 100% of every overlapped texel (zero skipped middle texel!)
    if ((tMax.x - tMin.x > 1u || tMax.y - tMin.y > 1u) && (mip + 1u) < mipCount) {
        mip += 1u;
        mipW = max(hizW >> mip, 1u);
        mipH = max(hizH >> mip, 1u);
        maxC = uint2(mipW - 1u, mipH - 1u);
        tMin = min(uint2(floor(uvRect.xy * float2(float(mipW), float(mipH)))), maxC);
        tMax = min(uint2(floor(uvRect.zw * float2(float(mipW), float(mipH)))), maxC);
    }

    Texture2D<float> hizTex = ResourceDescriptorHeap[gFrame.bindless1.z];
    float d0 = hizTex.Load(int3(tMin.x, tMin.y, mip));
    float d1 = hizTex.Load(int3(tMax.x, tMin.y, mip));
    float d2 = hizTex.Load(int3(tMin.x, tMax.y, mip));
    float d3 = hizTex.Load(int3(tMax.x, tMax.y, mip));
    float minDepth = min(min(d0, d1), min(d2, d3));

    // In Reverse-Z, smaller depth means farther. Keep a tiny conservative margin against FP32 projection jitter.
    float testZ = isOrthoCamera() ? (nearestRevZ + 1e-4f) : (nearestRevZ * 1.0005f);
    return testZ < minDepth;
}

inline float3 hashColor(uint seed) {
    uint h = seed * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    float r = float(h & 0xFFu) / 255.0f;
    float g = float((h >> 8u) & 0xFFu) / 255.0f;
    float b = float((h >> 16u) & 0xFFu) / 255.0f;
    return lerp(float3(0.25f, 0.25f, 0.25f), float3(0.95f, 0.95f, 0.95f), float3(r, g, b));
}

// Interleaved Gradient Noise & 8-bit anti-banding dither (delegated to shared/frame_viewport_math.slang).
inline float3 applyDisplayDither8(float3 col, uint2 px) {
    return frameApplyDisplayDither8(col, px);
}

// Exact perspective-correct barycentrics & physical-pixel screen derivatives (shared by VisBufShade & PtResolve).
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

    float det = determinant(float2x2(ndc2 - ndc1, ndc0 - ndc1));
    float invDet = abs(det) > 1e-12f ? rcp(det) : 0.0f;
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

// Analytic orthographic CAD World Grid + positive 1m RGB axes (shared by VisBufShade & PtResolve, matches index.html orthoGridData).
inline float3 blendWorldGrid(float3 baseColor, float2 pixelCenter, float sceneDepthRevZ, bool checkHideFlag = true) {
    if (checkHideFlag && (gFrame.bindless3.w & kFrameFlagHideGrid) != 0u) return baseColor;
    if (!isOrthoCamera() || sceneDepthRevZ > 0.0f) return baseColor;

    float2 uv  = pixelCenter * gFrame.viewportSize.zw;
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);

    float4 pNear = mul(gFrame.invViewProjCameraRel, float4(ndc, 1.0f, 1.0f));
    float3 nearP = pNear.xyz / pNear.w;

    uint vk = cameraViewKind();
    float3 pPlane = gFrame.cameraWorldPosFrac.xyz + nearP;
    float2 coord2 = (vk == 1u) ? pPlane.xz : ((vk == 2u) ? pPlane.zy : pPlane.xy);
    float pxWorld    = max((2.0f / max(gFrame.projParams.y, 1e-6f)) * gFrame.viewportSize.w, 1e-9f);
    float pxWorldCss = pxWorld * cameraDpiScale();
    return frameOrthoGridBlend(baseColor, coord2, pxWorld, pxWorldCss, vk);
}

// Albedo-adaptive plain polygon wireframe modulation (delegated to shared/frame_viewport_math.slang).
inline float3 applyPlainWireStroke(float3 col, float3 unlitAlbedo, float3 distPx, float3 span) {
    return frameApplyPlainWireStroke(col, unlitAlbedo, distPx, span);
}
// agxToneMap() is provided by shared/frame_pbr.slang (exact match to index.html AgX + punchy look).

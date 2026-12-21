#include "common.slang"

// Native 1px Hardware Line-List Pipelines:
// 1) msMeshEdgeLines + psMeshEdgeLines:
//    - Direct Mesh Shader ([outputtopology("line")], 64 verts, 192 line prims) consuming DrawMeshlets[]!
//    - Lossless analytical meshlet-sphere & per-edge D3D12 16.8 zero-diamond-exit + homogeneous frustum culling!
//    - Pure Wireframe (mode 7) & Pure Isoparms (mode 9): DepthTest OFF -> true see-through front+back edges
//      with AGENTS.md part tint (material hue or stable object/occurrence hue, cyan selected, amber hovered).
//    - Solid + Classified Cage Isoparms (mode 8): Read-only Reverse-Z depth + incident-triangle visBuf certification
//      without Z-bias!
// 2) vsWorldLines + psWorldLines:
//    - Depth-tested 3D world-space line-list for loose/dangling SplinePatch spans, unselected cages & 3D helpers!

struct LineMeshPush {
    uint p0; // MeshEdge: drawMeshletsSrv | WorldLines: lineVertsSrv
    uint p1; // MeshEdge: countersSrv     | WorldLines: vertexCount
    uint p2; // MeshEdge: passIndex       | WorldLines: pad0
    uint p3; // MeshEdge: flags (bit0=iso, bit1=classifiedOnly, bit2=pureWire) | WorldLines: pad1
};
ConstantBuffer<LineMeshPush> gLinePush : register(b0);

struct LineVertOut {
    float4 pos    : SV_Position;
    float3 posRel : POSREL; // Camera-relative 3D point on line for exact geometric plane certification
};

struct LinePrimOut {
    nointerpolation uint  colorRgba8 : LINECOL;
    nointerpolation uint  instAndBit : INSTBIT; // low 31 bits = instIdx + 1, bit 31 = isClassified
    nointerpolation uint  triId      : TRIID;   // (localMeshlet << 8) | localTri for exact self-occlusion
    nointerpolation uint2 edgeVerts  : EDGEV;   // mesh-local vertex indices (vLocalA, vLocalB)
    bool                  cull       : SV_CullPrimitive;
};

struct LinePrimPsIn {
    nointerpolation uint  colorRgba8 : LINECOL;
    nointerpolation uint  instAndBit : INSTBIT;
    nointerpolation uint  triId      : TRIID;
    nointerpolation uint2 edgeVerts  : EDGEV;
};

inline uint packRgba8Unorm(float4 c) {
    uint r = uint(saturate(c.r) * 255.0f + 0.5f);
    uint g = uint(saturate(c.g) * 255.0f + 0.5f);
    uint b = uint(saturate(c.b) * 255.0f + 0.5f);
    uint a = uint(saturate(c.a) * 255.0f + 0.5f);
    return (r & 0xFFu) | ((g & 0xFFu) << 8u) | ((b & 0xFFu) << 16u) | ((a & 0xFFu) << 24u);
}

inline float3 hslHueToRgb(float hueDeg) {
    float h = frac(hueDeg / 360.0f) * 6.0f;
    float x = 1.0f - abs(fmod(h, 2.0f) - 1.0f);
    if (h < 1.0f) return float3(1.0f, x, 0.0f);
    if (h < 2.0f) return float3(x, 1.0f, 0.0f);
    if (h < 3.0f) return float3(0.0f, 1.0f, x);
    if (h < 4.0f) return float3(0.0f, x, 1.0f);
    if (h < 5.0f) return float3(x, 0.0f, 1.0f);
    return float3(1.0f, 0.0f, x);
}

inline uint resolvePartLineColor(GpuInstanceData inst, bool solidOverlay) {
    if (solidOverlay) {
        // Exact index.html surfaceCageColor steel-cyan over Solid surface
        return packRgba8Unorm(float4(0.18095f, 0.3542f, 0.4158f, 1.0f));
    }
    // Exact index.html `unshadedLineColor`:
    //   frameOrthoMajorGrid = 0.28 * (20 / 29), spread = 0.14,
    //   base = frameOrthoMajorGrid + 0.09 - spread * luma(hsl2rgb(hue, 1, 0.5))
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
    float cMax = max(baseSrgb.r, max(baseSrgb.g, baseSrgb.b));
    float cMin = min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    float delta = cMax - cMin;
    float hue = 0.0f;
    if (delta > 0.04f) {
        if (cMax == baseSrgb.r)      hue = 60.0f * fmod((baseSrgb.g - baseSrgb.b) / delta + 6.0f, 6.0f);
        else if (cMax == baseSrgb.g) hue = 60.0f * ((baseSrgb.b - baseSrgb.r) / delta + 2.0f);
        else                         hue = 60.0f * ((baseSrgb.r - baseSrgb.g) / delta + 4.0f);
    } else {
        uint seed = (inst.entityRaw + 1u) * 2654435761u;
        seed = (seed ^ (seed >> 16u)) * 0x85ebca6bu;
        hue = float((seed ^ (seed >> 13u)) % 360u);
    }
    float3 rgb = hslHueToRgb(hue);
    const float kTargetLuma = 0.28f * (20.0f / 29.0f) + 0.09f;
    const float kSpread = 0.14f;
    float base = kTargetLuma - kSpread * dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
    float3 tint = saturate(float3(base, base, base) + rgb * kSpread);
    return packRgba8Unorm(float4(tint, 1.0f));
}

// Keep groupshared footprint strictly 1280 B (sLineClip[64] + sLineVLocal[64]) for maximum Mesh Shader CTA occupancy!
groupshared float4 sLineClip[64];
groupshared uint   sLineVLocal[64];

// Exact homogeneous clip-frustum & D3D12 16.8 zero-diamond-exit culling:
// Rejects off-screen edges and sub-pixel edges guaranteed to cross 0 pixel-diamond boundaries (x +- y = k + 0.5).
inline bool cullLineSegment(float4 c0, float4 c1) {
    if ((c0.w <= 0.0f && c1.w <= 0.0f) ||
        (c0.x < -c0.w && c1.x < -c1.w) || (c0.x > c0.w && c1.x > c1.w) ||
        (c0.y < -c0.w && c1.y < -c1.w) || (c0.y > c0.w && c1.y > c1.w) ||
        (c0.z <  0.0f && c1.z <  0.0f) || (c0.z > c0.w && c1.z > c1.w)) {
        return true;
    }
    if (c0.w > 0.0f && c1.w > 0.0f) {
        float invW0 = rcp(c0.w);
        float invW1 = rcp(c1.w);
        float2 p0 = float2(c0.x * invW0 * 0.5f + 0.5f, 0.5f - c0.y * invW0 * 0.5f) * gFrame.viewportSize.xy;
        float2 p1 = float2(c1.x * invW1 * 0.5f + 0.5f, 0.5f - c1.y * invW1 * 0.5f) * gFrame.viewportSize.xy;
        float u0 = p0.x + p0.y + 0.5f, u1 = p1.x + p1.y + 0.5f;
        float v0 = p0.x - p0.y + 0.5f, v1 = p1.x - p1.y + 0.5f;
        if (floor(min(u0, u1) - 0.01f) == floor(max(u0, u1) + 0.01f) &&
            floor(min(v0, v1) - 0.01f) == floor(max(v0, v1) + 0.01f)) {
            return true;
        }
    }
    return false;
}

// Lossless whole-meshlet empty-diamond check: returns true ONLY when the entire projected bounding sphere
// of the meshlet is off-screen or strictly enclosed inside a single non-crossing pixel-diamond cell (0 fragments guaranteed).
inline bool isMeshletEmptyLineDiamond(GpuInstanceData inst, GpuMeshlet ml) {
    float3 c0m = float3(inst.r0.x, inst.r1.x, inst.r2.x);
    float3 c1m = float3(inst.r0.y, inst.r1.y, inst.r2.y);
    float3 c2m = float3(inst.r0.z, inst.r1.z, inst.r2.z);
    float  worldRad  = ml.boundRadius * sqrt(dot(c0m, c0m) + dot(c1m, c1m) + dot(c2m, c2m));
    float3 centerRel = transformPointGpuOrigin(inst, ml.boundCenter) - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 viewPos   = mul((float3x3)gFrame.viewCameraRel, centerRel);
    float4 uvRect;
    float  nearZ;
    if (isOrthoCamera()) {
        float rx = worldRad * abs(gFrame.projParams.x);
        float ry = worldRad * abs(gFrame.projParams.y);
        float nx = viewPos.x * gFrame.projParams.x;
        float ny = viewPos.y * gFrame.projParams.y;
        if (nx + rx < -1.0f || nx - rx > 1.0f || ny + ry < -1.0f || ny - ry > 1.0f) return true;
        float2 pMin = float2((nx - rx) * 0.5f + 0.5f, 0.5f - (ny + ry) * 0.5f) * gFrame.viewportSize.xy;
        float2 pMax = float2((nx + rx) * 0.5f + 0.5f, 0.5f - (ny - ry) * 0.5f) * gFrame.viewportSize.xy;
        return (floor(pMin.x + pMin.y + 0.48f) == floor(pMax.x + pMax.y + 0.52f)) &&
               (floor(pMin.x - pMax.y + 0.48f) == floor(pMax.x - pMin.y + 0.52f));
    }
    if (!projectSphereToUv(viewPos, worldRad, gFrame.projParams.x, gFrame.projParams.y, gFrame.cameraOffsetGpuOrigin.w, uvRect, nearZ)) {
        return false;
    }
    if (uvRect.z <= 0.0f || uvRect.x >= 1.0f || uvRect.w <= 0.0f || uvRect.y >= 1.0f) return true;
    if (uvRect.x > 0.0f && uvRect.z < 1.0f && uvRect.y > 0.0f && uvRect.w < 1.0f) {
        float2 pMin = uvRect.xy * gFrame.viewportSize.xy;
        float2 pMax = uvRect.zw * gFrame.viewportSize.xy;
        return (floor(pMin.x + pMin.y + 0.48f) == floor(pMax.x + pMax.y + 0.52f)) &&
               (floor(pMin.x - pMax.y + 0.48f) == floor(pMax.x - pMin.y + 0.52f));
    }
    return false;
}

[shader("mesh")]
[outputtopology("line")]
[numthreads(64, 1, 1)]
void msMeshEdgeLines(uint gtid : SV_GroupThreadID,
                     uint3 gid : SV_GroupID,
                     OutputVertices<LineVertOut, 64> outVerts,
                     OutputIndices<uint2, 192> outLines,
                     OutputPrimitives<LinePrimOut, 192> outPrims) {
    ByteAddressBuffer counters = ResourceDescriptorHeap[gLinePush.p1];
    uint drawCntOff = (gLinePush.p2 == 0u) ? 0u : 16u;
    uint passBase   = (gLinePush.p2 == 0u) ? 0u : min(counters.Load(0), gFrame.counts.y);
    uint maxAvail   = (passBase < gFrame.counts.y) ? (gFrame.counts.y - passBase) : 0u;
    uint totalDraw  = min(counters.Load(drawCntOff), maxAvail);
    uint itemIdx    = gid.y * kMeshDispatchDimX + gid.x;
    bool validItem  = (itemIdx < totalDraw);

    StructuredBuffer<DrawMeshlet>     drawList     = ResourceDescriptorHeap[gLinePush.p0];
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

    bool keepMl = validItem && !isMeshletEmptyLineDiamond(inst, ml);
    uint vCount = keepMl ? ml.vertexCount   : 0u;
    uint tCount = keepMl ? ml.triangleCount : 0u;
    SetMeshOutputCounts(vCount, tCount * 3u);

    if (gtid < vCount) {
        uint vLocal   = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + gtid];
        GpuVertex gv  = vertices[mesh.vertexBase + vLocal];
        float3 posGpu = transformPointGpuOrigin(inst, gv.pos);
        float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;
        float4 clip   = mul(gFrame.viewProjCameraRel, float4(posRel, 1.0f));
        LineVertOut vo;
        vo.pos    = clip;
        vo.posRel = posRel;
        outVerts[gtid]    = vo;
        sLineClip[gtid]   = clip;
        sLineVLocal[gtid] = vLocal;
    }

    GroupMemoryBarrierWithGroupSync();

    if (gtid < tCount) {
        uint packed = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + gtid];
        uint i0 = packed & kTriIdxMask;
        uint i1 = (packed >> 8u) & kTriIdxMask;
        uint i2 = (packed >> 16u) & kTriIdxMask;

        bool isoMode        = (gLinePush.p3 & 1u) != 0u;
        bool classifiedOnly = (gLinePush.p3 & 2u) != 0u;
        bool hasMask        = (packed & kTriHasEdgeMaskBit) != 0u;

        bool drawAb = true, drawBc = true, drawCa = true;
        if (classifiedOnly) {
            drawAb = hasMask && ((packed & kTriEdgeAbBit) != 0u);
            drawBc = hasMask && ((packed & kTriEdgeBcBit) != 0u);
            drawCa = hasMask && ((packed & kTriEdgeCaBit) != 0u);
        } else if (isoMode && hasMask) {
            drawAb = (packed & kTriEdgeAbBit) != 0u;
            drawBc = (packed & kTriEdgeBcBit) != 0u;
            drawCa = (packed & kTriEdgeCaBit) != 0u;
        }

        // Deduplicate intra-meshlet shared edges with zero shared memory: when !classifiedOnly and !hasMask,
        // interior shared edges appear in opposing winding (i_a < i_b vs i_a > i_b), wait: non-manifold or boundary
        // edges could have only one orientation! So keep 100% of boundary edges and cull ONLY exact zero-fragment segments!
        float4 c0 = sLineClip[i0];
        float4 c1 = sLineClip[i1];
        float4 c2 = sLineClip[i2];
        uint   v0L = sLineVLocal[i0];
        uint   v1L = sLineVLocal[i1];
        uint   v2L = sLineVLocal[i2];

        uint col8     = resolvePartLineColor(inst, classifiedOnly);
        uint instWord = (dm.instanceIdx + 1u) | (hasMask ? 0x80000000u : 0u);
        uint triWord  = (dm.localMeshlet << 8u) | (gtid & 0xFFu);

        uint baseP = gtid * 3u;
        outLines[baseP + 0u] = uint2(i0, i1);
        outLines[baseP + 1u] = uint2(i1, i2);
        outLines[baseP + 2u] = uint2(i2, i0);

        LinePrimOut p0; p0.colorRgba8 = col8; p0.instAndBit = instWord; p0.triId = triWord; p0.edgeVerts = uint2(v0L, v1L); p0.cull = !drawAb || cullLineSegment(c0, c1);
        LinePrimOut p1; p1.colorRgba8 = col8; p1.instAndBit = instWord; p1.triId = triWord; p1.edgeVerts = uint2(v1L, v2L); p1.cull = !drawBc || cullLineSegment(c1, c2);
        LinePrimOut p2; p2.colorRgba8 = col8; p2.instAndBit = instWord; p2.triId = triWord; p2.edgeVerts = uint2(v2L, v0L); p2.cull = !drawCa || cullLineSegment(c2, c0);

        outPrims[baseP + 0u] = p0;
        outPrims[baseP + 1u] = p1;
        outPrims[baseP + 2u] = p2;
    }
}

// Exact port of index.html NATIVE_LINE_VISIBILITY:
// Checks whether the visBuf triangle at a pixel is incident to the edge (shares both endpoints,
// or with fan=true shares one endpoint and is coplanar within Float32 scalar-triple-product roundoff).
inline bool lineIncidentVis(uint2 candVis,
                            uint lineInst,
                            uint lineTriId,
                            GpuMeshDesc lineMesh,
                            float3 aLocal,
                            float3 bLocal,
                            bool fan,
                            StructuredBuffer<GpuVertex> vertices,
                            StructuredBuffer<GpuMeshlet> meshlets,
                            StructuredBuffer<uint> meshletVerts,
                            StructuredBuffer<uint> meshletTris) {
    if ((candVis.x & 0x7FFFFFFFu) != lineInst) return false;
    if (candVis.y == lineTriId) return true;
    uint mlIdx  = candVis.y >> 8u;
    uint triIdx = candVis.y & 0xFFu;
    GpuMeshlet ml = meshlets[lineMesh.meshletBase + mlIdx];
    uint packed   = meshletTris[lineMesh.meshletTriangleBase + ml.triangleOffset + triIdx];
    uint i0 = meshletVerts[lineMesh.meshletVertexBase + ml.vertexOffset + (packed & kTriIdxMask)];
    uint i1 = meshletVerts[lineMesh.meshletVertexBase + ml.vertexOffset + ((packed >> 8u) & kTriIdxMask)];
    uint i2 = meshletVerts[lineMesh.meshletVertexBase + ml.vertexOffset + ((packed >> 16u) & kTriIdxMask)];
    float3 x = vertices[lineMesh.vertexBase + i0].pos;
    float3 y = vertices[lineMesh.vertexBase + i1].pos;
    float3 z = vertices[lineMesh.vertexBase + i2].pos;
    bool atA = all(aLocal == x) || all(aLocal == y) || all(aLocal == z);
    bool atB = all(bLocal == x) || all(bLocal == y) || all(bLocal == z);
    if (atA && atB) return true;
    if (!fan || (!atA && !atB)) return false;
    float3 origin    = atA ? aLocal : bLocal;
    float3 direction = (atA ? bLocal : aLocal) - origin;
    float3 u = x - origin;
    float3 v = y - origin;
    if (all(u == float3(0.0f, 0.0f, 0.0f))) u = z - origin;
    else if (all(v == float3(0.0f, 0.0f, 0.0f))) v = z - origin;
    float3 terms = abs(u.yzx * v.zxy) + abs(u.zxy * v.yzx);
    float  err   = dot(abs(direction), terms) * (8.0f / 8388608.0f);
    return abs(dot(direction, cross(u, v))) <= err;
}

// Exact port of index.html foreignVisible + contactVisible (ZERO Z-bias!):
// Reconstructs the occluding triangle's geometric plane in camera-relative space directly from visBuf
// and tests which side of that plane the 3D line fragment lies on relative to the camera.
inline bool lineForeignVisible(uint2 occVis,
                               float3 linePosRel,
                               GpuInstanceData lineInstData,
                               float3 aLocal,
                               float3 bLocal,
                               float lineZ,
                               int2 px,
                               StructuredBuffer<GpuInstanceData> instances,
                               StructuredBuffer<GpuMeshDesc> meshes,
                               StructuredBuffer<GpuVertex> vertices,
                               StructuredBuffer<GpuMeshlet> meshlets,
                               StructuredBuffer<uint> meshletVerts,
                               StructuredBuffer<uint> meshletTris) {
    uint occRawInst = occVis.x & 0x7FFFFFFFu;
    if (occRawInst == 0u) return true;
    uint occInstIdx = occRawInst - 1u;
    uint occMlIdx   = occVis.y >> 8u;
    uint occTriIdx  = occVis.y & 0xFFu;
    GpuInstanceData occInst = instances[occInstIdx];
    GpuMeshDesc     occMesh = meshes[occInst.meshIndex];
    GpuMeshlet      occMl   = meshlets[occMesh.meshletBase + occMlIdx];
    uint packed = meshletTris[occMesh.meshletTriangleBase + occMl.triangleOffset + occTriIdx];
    uint i0 = meshletVerts[occMesh.meshletVertexBase + occMl.vertexOffset + (packed & kTriIdxMask)];
    uint i1 = meshletVerts[occMesh.meshletVertexBase + occMl.vertexOffset + ((packed >> 8u) & kTriIdxMask)];
    uint i2 = meshletVerts[occMesh.meshletVertexBase + occMl.vertexOffset + ((packed >> 16u) & kTriIdxMask)];
    float3 t0 = transformPointGpuOrigin(occInst, vertices[occMesh.vertexBase + i0].pos) - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 t1 = transformPointGpuOrigin(occInst, vertices[occMesh.vertexBase + i1].pos) - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 t2 = transformPointGpuOrigin(occInst, vertices[occMesh.vertexBase + i2].pos) - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 rawN  = cross(t1 - t0, t2 - t0);
    float  nLen2 = dot(rawN, rawN);
    if (nLen2 <= 1e-30f) {
        Texture2D<float> depthBuf = ResourceDescriptorHeap[gFrame.bindless2.x];
        return lineZ > depthBuf.Load(int3(px, 0));
    }
    float3 N = rawN * rsqrt(nLen2);
    float  d = -dot(N, t0);
    float  side = dot(N, linePosRel) + d;
    float  err  = (dot(abs(N), abs(linePosRel)) + abs(d)) * (8.0f / 8388608.0f);
    if (abs(side) > err) {
        // Perspective camera is at camera-relative (0,0,0) -> plane(eye) = d.
        // Orthographic camera is at +infinity along -forward = gFrame.viewCameraRel[2].xyz.
        float camSide = isOrthoCamera() ? dot(N, gFrame.viewCameraRel[2].xyz) : d;
        return (side * camSide) > 0.0f;
    }
    // Coplanar contact: both line endpoints must lie on the visible occluding plane within Float32 roundoff.
    float3 pARel = transformPointGpuOrigin(lineInstData, aLocal) - gFrame.cameraOffsetGpuOrigin.xyz;
    float3 pBRel = transformPointGpuOrigin(lineInstData, bLocal) - gFrame.cameraOffsetGpuOrigin.xyz;
    float da = dot(N, pARel) + d;
    float db = dot(N, pBRel) + d;
    float ea = (dot(abs(N), abs(pARel)) + abs(d)) * (8.0f / 8388608.0f);
    float eb = (dot(abs(N), abs(pBRel)) + abs(d)) * (8.0f / 8388608.0f);
    return abs(da) <= ea && abs(db) <= eb;
}

[shader("pixel")]
float4 psMeshEdgeLines(LineVertOut pin, LinePrimPsIn primIn) : SV_Target0 {
    // In Solid+Isoparms / Solid+Wire classified overlay mode, certify visibility with exact
    // incident-triangle + geometric plane-side certification (ZERO Z-bias, parity with index.html!).
    if ((gLinePush.p3 & 2u) != 0u) {
        int2 px = int2(pin.pos.xy);
        Texture2D<uint2> visBuf = ResourceDescriptorHeap[gFrame.bindless1.w];
        uint2 vis      = visBuf.Load(int3(px, 0));
        uint  lineInst = primIn.instAndBit & 0x7FFFFFFFu;
        uint  pixInst  = vis.x & 0x7FFFFFFFu;
        if (pixInst != 0u && !(pixInst == lineInst && vis.y == primIn.triId)) {
            StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
            StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
            StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
            StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
            StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
            StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

            GpuInstanceData lineInstData = instances[lineInst - 1u];
            GpuMeshDesc     lineMesh     = meshes[lineInstData.meshIndex];
            float3 aLocal = vertices[lineMesh.vertexBase + primIn.edgeVerts.x].pos;
            float3 bLocal = vertices[lineMesh.vertexBase + primIn.edgeVerts.y].pos;

            bool sameOwner = (pixInst == lineInst);
            bool visible   = false;
            if (sameOwner && lineIncidentVis(vis, lineInst, primIn.triId, lineMesh, aLocal, bLocal, true,
                                             vertices, meshlets, meshletVerts, meshletTris)) {
                visible = true;
            } else if (!sameOwner) {
                visible = lineForeignVisible(vis, pin.posRel, lineInstData, aLocal, bLocal, pin.pos.z, px,
                                             instances, meshes, vertices, meshlets, meshletVerts, meshletTris);
            } else {
                // Same owner, non-incident face at px: allow 1px silhouette ONLY if a 4-neighbor is strictly
                // incident to this edge AND the line point is strictly in front of the occluding face at px.
                bool planeOk = lineForeignVisible(vis, pin.posRel, lineInstData, aLocal, bLocal, pin.pos.z, px,
                                                  instances, meshes, vertices, meshlets, meshletVerts, meshletTris);
                if (planeOk) {
                    int2 vpMax = int2(gFrame.viewportSize.xy);
                    int2 offsets[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
                    [unroll]
                    for (int k = 0; k < 4; ++k) {
                        int2 q = px + offsets[k];
                        if (q.x >= 0 && q.y >= 0 && q.x < vpMax.x && q.y < vpMax.y) {
                            uint2 nv = visBuf.Load(int3(q, 0));
                            if (lineIncidentVis(nv, lineInst, primIn.triId, lineMesh, aLocal, bLocal, false,
                                                vertices, meshlets, meshletVerts, meshletTris)) {
                                visible = true;
                            }
                        }
                    }
                }
            }
            if (!visible) discard;
        }
    }
    return unpackRgba8(primIn.colorRgba8);
}

// =============================================================================
// 3D World-Space Depth-Tested Line List (Dangling SplinePatch Spans & Cages)
// =============================================================================

struct WorldLineVertex {
    float3 posGpuOrigin;
    uint   colorRgba8;
};

struct WorldLineVsOut {
    float4 pos   : SV_Position;
    float4 color : COLOR0;
};

[shader("vertex")]
WorldLineVsOut vsWorldLines(uint vid : SV_VertexID) {
    StructuredBuffer<WorldLineVertex> verts = ResourceDescriptorHeap[gLinePush.p0];
    WorldLineVertex v = verts[vid];
    float3 posRel = v.posGpuOrigin - gFrame.cameraOffsetGpuOrigin.xyz;
    WorldLineVsOut o;
    o.pos   = mul(gFrame.viewProjCameraRel, float4(posRel, 1.0f));
    o.color = unpackRgba8(v.colorRgba8);
    return o;
}

[shader("pixel")]
float4 psWorldLines(WorldLineVsOut pin) : SV_Target0 {
    return pin.color;
}

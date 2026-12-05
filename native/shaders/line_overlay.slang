#include "common.slang"

// Native 1px Hardware Line-List Pipelines:
// 1) msMeshEdgeLines + psMeshEdgeLines:
//    - Direct Mesh Shader ([outputtopology("line")], 64 verts, 192 line prims) consuming DrawMeshlets[]!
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
    float4 pos : SV_Position;
};

struct LinePrimOut {
    nointerpolation uint  colorRgba8 : LINECOL;
    nointerpolation uint  instAndBit : INSTBIT; // low 31 bits = instIdx + 1, bit 31 = isClassified
    nointerpolation uint  triId      : TRIID;   // (localMeshlet << 8) | localTri for exact self-occlusion
    bool                  cull       : SV_CullPrimitive;
};

struct LinePrimPsIn {
    nointerpolation uint colorRgba8 : LINECOL;
    nointerpolation uint instAndBit : INSTBIT;
    nointerpolation uint triId      : TRIID;
};

inline uint packRgba8Unorm(float4 c) {
    uint r = uint(saturate(c.r) * 255.0f + 0.5f);
    uint g = uint(saturate(c.g) * 255.0f + 0.5f);
    uint b = uint(saturate(c.b) * 255.0f + 0.5f);
    uint a = uint(saturate(c.a) * 255.0f + 0.5f);
    return (r & 0xFFu) | ((g & 0xFFu) << 8u) | ((b & 0xFFu) << 16u) | ((a & 0xFFu) << 24u);
}

inline uint resolvePartLineColor(GpuInstanceData inst, bool solidOverlay) {
    if ((inst.flagsAndMaterial & kEntitySelected) != 0u) {
        return packRgba8Unorm(float4(0.30f, 0.80f, 0.96f, solidOverlay ? 0.78f : 0.95f));
    }
    if ((inst.flagsAndMaterial & kEntityHovered) != 0u) {
        return packRgba8Unorm(float4(1.0f, 0.80f, 0.34f, solidOverlay ? 0.88f : 0.95f));
    }
    if (solidOverlay) {
        // Classified CAD cage seam overlay over Solid surface
        return packRgba8Unorm(float4(0.10f, 0.12f, 0.16f, 0.78f));
    }
    // Pure Wire / Pure Isoparms part tint (slightly brighter than major grid, material hue or stable occurrence hue)
    float3 baseLin = float3(0.45f, 0.48f, 0.52f);
    if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u && gFrame.bindless3.x != kInvalidVisId) {
        uint mid = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
        if (mid < gFrame.bindless3.z) {
            StructuredBuffer<GpuMaterial> mats = ResourceDescriptorHeap[gFrame.bindless3.x];
            baseLin = mats[mid].baseColorAndEmissive.rgb;
        }
    } else {
        baseLin = unpackRgba8(inst.colorRgba8).rgb;
    }
    float3 baseSrgb = pow(saturate(baseLin), float3(1.0f / 2.2f, 1.0f / 2.2f, 1.0f / 2.2f));
    float chroma = max(baseSrgb.r, max(baseSrgb.g, baseSrgb.b)) - min(baseSrgb.r, min(baseSrgb.g, baseSrgb.b));
    float3 tint = (chroma > 0.08f)
        ? lerp(float3(0.52f, 0.56f, 0.62f), baseSrgb, 0.68f)
        : lerp(float3(0.52f, 0.56f, 0.62f), hashColor(inst.entityRaw + 19u), 0.45f);
    return packRgba8Unorm(float4(tint, 0.72f));
}

groupshared float4 sLineClip[64];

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
    uint totalDraw  = min(counters.Load(drawCntOff), gFrame.counts.y);
    uint itemIdx    = gid.y * kMeshDispatchDimX + gid.x;
    bool validItem  = (itemIdx < totalDraw);

    StructuredBuffer<DrawMeshlet>     drawList     = ResourceDescriptorHeap[gLinePush.p0];
    StructuredBuffer<GpuInstanceData> instances    = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes       = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices     = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets     = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    DrawMeshlet     dm   = validItem ? drawList[itemIdx] : drawList[0];
    GpuInstanceData inst = instances[dm.instanceIdx];
    GpuMeshDesc     mesh = meshes[inst.meshIndex];
    GpuMeshlet      ml   = meshlets[mesh.meshletBase + dm.localMeshlet];

    uint vCount = validItem ? ml.vertexCount   : 0u;
    uint tCount = validItem ? ml.triangleCount : 0u;
    SetMeshOutputCounts(vCount, tCount * 3u);

    if (gtid < vCount) {
        uint vLocal   = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + gtid];
        GpuVertex gv  = vertices[mesh.vertexBase + vLocal];
        float3 posGpu = transformPointGpuOrigin(inst, gv.pos);
        float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;
        float4 clip   = mul(gFrame.viewProjCameraRel, float4(posRel, 1.0f));
        LineVertOut vo;
        vo.pos = clip;
        outVerts[gtid]  = vo;
        sLineClip[gtid] = clip;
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

        bool drawAb = true;
        bool drawBc = true;
        bool drawCa = true;

        if (classifiedOnly) {
            // Only classified cage/seam edges on top of Solid (plain polygon lines stay in visbuf_shade!)
            drawAb = hasMask && ((packed & kTriEdgeAbBit) != 0u);
            drawBc = hasMask && ((packed & kTriEdgeBcBit) != 0u);
            drawCa = hasMask && ((packed & kTriEdgeCaBit) != 0u);
        } else if (isoMode && hasMask) {
            drawAb = (packed & kTriEdgeAbBit) != 0u;
            drawBc = (packed & kTriEdgeBcBit) != 0u;
            drawCa = (packed & kTriEdgeCaBit) != 0u;
        }

        uint col8 = resolvePartLineColor(inst, classifiedOnly);
        uint instWord = (dm.instanceIdx + 1u) | (hasMask ? 0x80000000u : 0u);
        uint triWord  = (dm.localMeshlet << 8u) | (gtid & 0xFFu);

        uint baseP = gtid * 3u;
        outLines[baseP + 0u] = uint2(i0, i1);
        outLines[baseP + 1u] = uint2(i1, i2);
        outLines[baseP + 2u] = uint2(i2, i0);

        LinePrimOut p0; p0.colorRgba8 = col8; p0.instAndBit = instWord; p0.triId = triWord; p0.cull = !drawAb || (sLineClip[i0].w <= 0.0f && sLineClip[i1].w <= 0.0f);
        LinePrimOut p1; p1.colorRgba8 = col8; p1.instAndBit = instWord; p1.triId = triWord; p1.cull = !drawBc || (sLineClip[i1].w <= 0.0f && sLineClip[i2].w <= 0.0f);
        LinePrimOut p2; p2.colorRgba8 = col8; p2.instAndBit = instWord; p2.triId = triWord; p2.cull = !drawCa || (sLineClip[i2].w <= 0.0f && sLineClip[i0].w <= 0.0f);

        outPrims[baseP + 0u] = p0;
        outPrims[baseP + 1u] = p1;
        outPrims[baseP + 2u] = p2;
    }
}

[shader("pixel")]
float4 psMeshEdgeLines(LineVertOut pin, LinePrimPsIn primIn) : SV_Target0 {
    // In Solid+Isoparms / Solid+Wire classified overlay mode, certify visibility using EXACT incident-triangle VisBuf
    // OR strict Reverse-Z geometric depth (so back-side splines behind front faces of the SAME object are cleanly occluded!).
    if ((gLinePush.p3 & 2u) != 0u) {
        int2 px = int2(pin.pos.xy);
        Texture2D<uint2> visBuf   = ResourceDescriptorHeap[gFrame.bindless1.w];
        Texture2D<float> depthBuf = ResourceDescriptorHeap[gFrame.bindless2.x];
        uint2 vis = visBuf.Load(int3(px, 0));
        uint lineInst = primIn.instAndBit & 0x7FFFFFFFu;
        uint pixInst  = vis.x & 0x7FFFFFFFu;
        bool sameTri  = (pixInst == lineInst) && (vis.y == primIn.triId);
        if (!sameTri) {
            float pixZ = depthBuf.Load(int3(px, 0));
            // Bound only geometric Float32 roundoff (Reverse-Z: closer fragments have LARGER z!).
            float tol = max(pixZ * 2.5e-3f, 2e-5f);
            if (pin.pos.z + tol < pixZ) {
                // Allow 1px silhouette pixel ONLY when a 4-neighbor belongs to THIS exact triangle and is not deeply occluded
                bool nearSameTri = false;
                int2 offsets[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
                [unroll]
                for (int k = 0; k < 4; ++k) {
                    uint2 nv = visBuf.Load(int3(px + offsets[k], 0));
                    if ((nv.x & 0x7FFFFFFFu) == lineInst && nv.y == primIn.triId) nearSameTri = true;
                }
                if (!nearSameTri || pin.pos.z + tol * 3.0f < pixZ) discard;
            }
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

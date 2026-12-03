#include "common.slang"

// Amplification Shader (per-meshlet Frustum + Normal-Cone + Hi-Z cull)
// -> Mesh Shader (64-vert / 64-tri emission)
// -> Ultra-thin Visibility Buffer Pixel Shader (writes 64-bit R32G32_UINT VisID only!).

struct VisMeshPush {
    uint ampItemsSrv;
    uint countersSrv;
    uint passIndex;
    uint pad;
};
ConstantBuffer<VisMeshPush> gPush : register(b0);

struct MeshPayload {
    uint instanceIdx;
    uint meshletBase;
    uint survivingLocalIds[32];
};

struct VisVertexOut {
    float4 pos : SV_Position;
};

struct VisPrimOut {
    nointerpolation uint2 visId : VISID;
};

groupshared MeshPayload sPayload;

[shader("amplification")]
[numthreads(32, 1, 1)]
void asMeshletCull(uint gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    ByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersSrv];
    uint ampCntOff  = (gPush.passIndex == 0u) ? 0u : 16u;
    uint totalItems = min(counters.Load(ampCntOff), gFrame.counts.y);
    uint itemIdx    = gid.y * kAmpDispatchDimX + gid.x;

    uint visibleCount = 0u;

    if (itemIdx < totalItems) {
        StructuredBuffer<AmpWorkItem>     items     = ResourceDescriptorHeap[gPush.ampItemsSrv];
        StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
        StructuredBuffer<GpuMeshDesc>     meshes    = ResourceDescriptorHeap[gFrame.bindless0.y];
        StructuredBuffer<GpuMeshlet>      meshlets  = ResourceDescriptorHeap[gFrame.bindless0.w];

        AmpWorkItem     item = items[itemIdx];
        GpuInstanceData inst = instances[item.instanceIdx];
        GpuMeshDesc     mesh = meshes[inst.meshIndex];

        bool visible = false;
        uint localMeshlet = item.meshletLocalOffset + gtid;

        if (gtid < item.meshletCount) {
            GpuMeshlet ml = meshlets[mesh.meshletBase + localMeshlet];

            float3 centerGpu = transformPointGpuOrigin(inst, ml.boundCenter);
            float3 centerRel = centerGpu - gFrame.cameraOffsetGpuOrigin.xyz;

            // Conservative linear scale upper bound across the 3 basis columns
            float3 c0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
            float3 c1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
            float3 c2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
            float sx = length(c0);
            float sy = length(c1);
            float sz = length(c2);
            float maxScale = max(max(sx, sy), sz);
            float worldRadius = ml.boundRadius * maxScale;

            visible = frustumTestSphere(centerRel, worldRadius);

            // Normal-cone backface culling (only for uniform positive-determinant transforms so arbitrary CAD shear/mirror stays 100% exact)
            if (visible && ml.coneCutoff < 0.99f) {
                float det = dot(c0, cross(c1, c2));
                bool uniformPos = (det > 0.0f) && (abs(sx - sy) < maxScale * 1e-3f) && (abs(sy - sz) < maxScale * 1e-3f);
                if (uniformPos) {
                    float3 coneAxisWorld = normalize(transformVectorWorld(inst, ml.coneAxis));
                    float dist = length(centerRel);
                    if (dot(centerRel, coneAxisWorld) >= ml.coneCutoff * dist + worldRadius) {
                        visible = false;
                    }
                }
            }

            // Per-meshlet Hi-Z cull in Pass 2 (or Pass 1 against prev Hi-Z for multi-meshlet hero assets)
            if (visible && mesh.meshletCount > 4u) {
                if (gPush.passIndex == 0u) {
                    float3 prevCenterRel = centerGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
                    if (isOccludedByHiZ(prevCenterRel, worldRadius, gFrame.prevViewCameraRel, gFrame.projParams.z, gFrame.projParams.w)) {
                        visible = false;
                    }
                } else {
                    if (isOccludedByHiZ(centerRel, worldRadius, gFrame.viewCameraRel, gFrame.projParams.x, gFrame.projParams.y)) {
                        visible = false;
                    }
                }
            }
        }

        if (gtid == 0u) {
            sPayload.instanceIdx = item.instanceIdx;
            sPayload.meshletBase = mesh.meshletBase;
        }

        uint outIdx = WavePrefixCountBits(visible);
        if (visible) {
            sPayload.survivingLocalIds[outIdx] = localMeshlet;
        }
        visibleCount = WaveActiveCountBits(visible);
    }

    // DXIL requires DispatchMesh to dominate every control-flow exit path (0 dispatches nothing!)
    DispatchMesh(visibleCount, 1, 1, sPayload);
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void msMeshletEmit(uint gtid : SV_GroupThreadID,
                   uint3 gid : SV_GroupID,
                   in payload MeshPayload p,
                   OutputVertices<VisVertexOut, 64> outVerts,
                   OutputIndices<uint3, 64> outTris,
                   OutputPrimitives<VisPrimOut, 64> outPrims) {
    StructuredBuffer<GpuInstanceData> instances   = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes      = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuVertex>       vertices    = ResourceDescriptorHeap[gFrame.bindless0.z];
    StructuredBuffer<GpuMeshlet>      meshlets    = ResourceDescriptorHeap[gFrame.bindless0.w];
    StructuredBuffer<uint>            meshletVerts = ResourceDescriptorHeap[gFrame.bindless1.x];
    StructuredBuffer<uint>            meshletTris  = ResourceDescriptorHeap[gFrame.bindless1.y];

    uint instIdx      = p.instanceIdx;
    uint localMeshlet = p.survivingLocalIds[gid.x];
    GpuInstanceData inst = instances[instIdx];
    GpuMeshDesc     mesh = meshes[inst.meshIndex];
    GpuMeshlet      ml   = meshlets[mesh.meshletBase + localMeshlet];

    SetMeshOutputCounts(ml.vertexCount, ml.triangleCount);

    if (gtid < ml.vertexCount) {
        uint vLocal  = meshletVerts[mesh.meshletVertexBase + ml.vertexOffset + gtid];
        GpuVertex gv = vertices[mesh.vertexBase + vLocal];
        float3 posGpu = transformPointGpuOrigin(inst, gv.pos);
        float3 posRel = posGpu - gFrame.cameraOffsetGpuOrigin.xyz;

        VisVertexOut vo;
        vo.pos = mul(gFrame.viewProjCameraRel, float4(posRel, 1.0f));
        outVerts[gtid] = vo;
    }

    if (gtid < ml.triangleCount) {
        uint packed = meshletTris[mesh.meshletTriangleBase + ml.triangleOffset + gtid];
        uint i0 = packed & 0xFFu;
        uint i1 = (packed >> 8u) & 0xFFu;
        uint i2 = (packed >> 16u) & 0xFFu;
        outTris[gtid] = uint3(i0, i1, i2);

        // Per-primitive 64-bit Visibility ID (zero per-vertex attribute bandwidth!)
        VisPrimOut po;
        po.visId = uint2(instIdx + 1u, (localMeshlet << 8u) | (gtid & 0xFFu));
        outPrims[gtid] = po;
    }
}

[shader("pixel")]
uint2 psVisBuf(VisVertexOut pin, VisPrimOut primIn) : SV_Target0 {
    return primIn.visId;
}

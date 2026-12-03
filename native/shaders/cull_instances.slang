#include "common.slang"

// 2-Pass GPU Instance Frustum + Hi-Z Culling -> AmpWorkItem queue + ExecuteIndirect args.
// counters layout (32 bytes, zeroed at frame start):
//   [ 0] pass1AmpItems     [ 4] pass1VisInstances   [ 8] occludedCount    [12] pass1VisMeshlets
//   [16] pass2AmpItems     [20] pass2VisInstances   [24] pass2VisMeshlets [28] reserved
// indirectArgs layout (48 bytes):
//   [ 0..11] Pass 1 DispatchMesh(dimX, dimY, 1)
//   [16..27] Pass 2 Dispatch(ceil(occludedCount/64), 1, 1)
//   [32..43] Pass 2 DispatchMesh(dimX, dimY, 1)

struct CullPush {
    uint ampItemsUav;
    uint countersUav;
    uint occludedListUav;
    uint occludedListSrv;
    uint indirectArgsUav;
    uint passIndex;         // 0 = Pass 1, 1 = Pass 2
    uint maxOccluded;
    uint pad;
};
ConstantBuffer<CullPush> gPush : register(b0);

[shader("compute")]
[numthreads(64, 1, 1)]
void csCullInstances(uint3 dtid : SV_DispatchThreadID) {
    RWByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersUav];

    uint instIdx = dtid.x;
    if (gPush.passIndex == 0u) {
        if (instIdx >= gFrame.counts.x) return;
    } else {
        uint occCount = min(counters.Load(8), gPush.maxOccluded);
        if (instIdx >= occCount) return;
        StructuredBuffer<uint> occList = ResourceDescriptorHeap[gPush.occludedListSrv];
        instIdx = occList[instIdx];
    }

    StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes    = ResourceDescriptorHeap[gFrame.bindless0.y];

    GpuInstanceData inst = instances[instIdx];
    if ((inst.flagsAndMaterial & kEntityVisible) == 0u) return;
    if (inst.meshIndex == kInvalidVisId) return;

    float3 centerCamRel = inst.sphereGpuOrigin.xyz - gFrame.cameraOffsetGpuOrigin.xyz;
    float  radius       = inst.sphereGpuOrigin.w;

    // 1. Frustum cull against current camera
    if (!frustumTestSphere(centerCamRel, radius)) return;

    // 2. Hi-Z occlusion cull
    if (gPush.passIndex == 0u) {
        float3 prevCenterCamRel = inst.sphereGpuOrigin.xyz - gFrame.prevCameraOffsetGpuOrigin.xyz;
        if (isOccludedByHiZ(prevCenterCamRel, radius, gFrame.prevViewCameraRel, gFrame.projParams.z, gFrame.projParams.w)) {
            uint slot;
            counters.InterlockedAdd(8, 1u, slot);
            if (slot < gPush.maxOccluded) {
                RWStructuredBuffer<uint> occOut = ResourceDescriptorHeap[gPush.occludedListUav];
                occOut[slot] = instIdx;
            }
            return;
        }
    } else {
        if (isOccludedByHiZ(centerCamRel, radius, gFrame.viewCameraRel, gFrame.projParams.x, gFrame.projParams.y)) {
            return;
        }
    }

    GpuMeshDesc mesh = meshes[inst.meshIndex];
    if (mesh.meshletCount == 0u) return;

    uint numItems = (mesh.meshletCount + 31u) / 32u;

    uint ampCntOff  = (gPush.passIndex == 0u) ? 0u  : 16u;
    uint visInstOff = (gPush.passIndex == 0u) ? 4u  : 20u;
    uint visMlOff   = (gPush.passIndex == 0u) ? 12u : 24u;

    uint waveOffset   = WavePrefixSum(numItems);
    uint waveTotal    = WaveActiveSum(numItems);
    uint waveInsts    = WaveActiveCountBits(true);
    uint waveMeshlets = WaveActiveSum(mesh.meshletCount);
    uint waveBase     = 0u;
    if (WaveIsFirstLane() && waveTotal > 0u) {
        counters.InterlockedAdd(ampCntOff, waveTotal, waveBase);
        counters.InterlockedAdd(visInstOff, waveInsts);
        counters.InterlockedAdd(visMlOff, waveMeshlets);
    }
    uint itemBase = WaveReadLaneFirst(waveBase) + waveOffset;

    RWStructuredBuffer<AmpWorkItem> ampOut = ResourceDescriptorHeap[gPush.ampItemsUav];
    uint maxItems = gFrame.counts.y;
    for (uint k = 0u; k < numItems; ++k) {
        uint dst = itemBase + k;
        if (dst >= maxItems) break;
        uint localOff = k * 32u;
        uint cnt      = min(32u, mesh.meshletCount - localOff);
        AmpWorkItem item;
        item.instanceIdx        = instIdx;
        item.meshletLocalOffset = localOff;
        item.meshletCount       = cnt;
        item.pad                = 0u;
        ampOut[dst] = item;
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void csFinalizeIndirect() {
    RWByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersUav];
    RWByteAddressBuffer indirect = ResourceDescriptorHeap[gPush.indirectArgsUav];

    uint ampCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
    uint total = min(counters.Load(ampCntOff), gFrame.counts.y);

    uint dimX = 0u, dimY = 0u, dimZ = 0u;
    if (total > 0u) {
        if (total <= kAmpDispatchDimX) {
            dimX = total;
            dimY = 1u;
        } else {
            dimX = kAmpDispatchDimX;
            dimY = (total + kAmpDispatchDimX - 1u) / kAmpDispatchDimX;
        }
        dimZ = 1u;
    }

    if (gPush.passIndex == 0u) {
        indirect.Store3(0, uint3(dimX, dimY, dimZ));
        uint occCount = min(counters.Load(8), gPush.maxOccluded);
        uint occGroups = (occCount + 63u) / 64u;
        indirect.Store3(16, uint3(occGroups, occGroups > 0u ? 1u : 0u, occGroups > 0u ? 1u : 0u));
    } else {
        indirect.Store3(32, uint3(dimX, dimY, dimZ));
    }
}

#include "common.slang"

// Zero-AS 2-Pass GPU-Driven Instance + Packed Compute Meshlet Culling!
//
// counters layout (96 bytes = 48B active page [0..44] + 48B frame totals [48..92]):
//   [ 0] pass1DrawMeshlets      [ 4] pass1VisInstances   [ 8] occludedCount       [12] pass1LargeItems
//   [16] pass2DrawMeshlets      [20] pass2VisInstances   [24] pass2LargeItems     [28] pass1CandMeshlets
//   [32] pass2CandMeshlets      [36] drawMeshletOverflow [40] largeItemOverflow   [44] occludedOverflow
//   [48..92] multi-page accumulated totals of [0..44] (updated by csFinalizeIndirect stageIndex == 2)
//
// indirectArgs layout (80 bytes = 5 x 16B slots):
//   [ 0..11] Pass 1 Dispatch(dimX, dimY, 1)               -> csCullLargeMeshlets(pass=0)
//   [16..27] Pass 1 DispatchMesh(dimX, dimY, 1)           -> Direct MS+PS (pass=0)
//   [32..43] Pass 2 Dispatch(dimX, dimY, 1)               -> csCullInstances(pass=1)
//   [48..59] Pass 2 Dispatch(dimX, dimY, 1)               -> csCullLargeMeshlets(pass=1)
//   [64..75] Pass 2 DispatchMesh(dimX, dimY, 1)           -> Direct MS+PS (pass=1)

struct CullPush {
    uint drawMeshletsUav;   // RWStructuredBuffer<DrawMeshlet>
    uint largeItemsUav;     // RWStructuredBuffer<LargeMeshItem>
    uint largeItemsSrv;     // StructuredBuffer<LargeMeshItem>
    uint countersUav;       // RWByteAddressBuffer
    uint occludedListUav;   // RWStructuredBuffer<uint>
    uint occludedListSrv;   // StructuredBuffer<uint>
    uint indirectArgsUav;   // RWByteAddressBuffer
    uint passIndex;         // 0 = Pass 1, 1 = Pass 2
    uint stageIndex;        // csCullInstances: live preview mesh or invalid. csFinalizeIndirect: 0 = after InstanceCull, 1 = after LargeMeshletCull, 2 = accumulate page counters
    uint maxOccluded;
    uint maxLargeItems;
    uint lodFlags;          // bit0=autoLod, bit1=skipHiZ, bit2=onlyMoving, bit3=onlyStationary, bit4=onlyTrans, bit5=noBackfaceCull, bit6=useCurrentFrameHiZ
    uint instStart;         // Pass 0 start instance index (page base)
    uint instEnd;           // Pass 0 exclusive end instance index (page limit)
    uint mlSliceStart;      // Optional LOD0 meshlet offset for giant single-instance slicing
    uint mlSliceLimit;      // Optional LOD0 meshlet count cap (0xFFFFFFFF = unsliced)
};
ConstantBuffer<CullPush> gPush : register(b0);

inline bool isMeshletVisible(GpuInstanceData inst,
                             GpuMeshlet ml,
                             float3 c0, float3 c1, float3 c2,
                             float sx, float sy, float sz,
                             float maxScale,
                             bool uniformPos,
                             bool closedSolid,
                             uint passIndex,
                             bool testHiZ) {
    if (ml.boundRadius < 0.0f) return true; // Incident meshlet in an active spline preview.
    float3 centerGpu  = transformPointGpuOrigin(inst, ml.boundCenter);
    float3 centerRel  = centerGpu - gFrame.cameraOffsetGpuOrigin.xyz;
    float  worldRad   = ml.boundRadius * maxScale;

    if (!frustumTestSphere(centerRel, worldRad)) return false;

    // Exact normal-cone backface culling (conservative sphere bound in perspective, exact parallel ray in ortho)
    if ((gPush.lodFlags & 32u) == 0u && closedSolid && uniformPos && ml.coneCutoff < 0.99f) {
        float3 coneAxisWorld = normalize(transformVectorWorld(inst, ml.coneAxis));
        if (isOrthoCamera()) {
            float3 camFwd = normalize(-gFrame.viewCameraRel[2].xyz);
            if (dot(camFwd, coneAxisWorld) >= ml.coneCutoff) {
                return false;
            }
        } else {
            float dist = length(centerRel);
            if (dot(centerRel, coneAxisWorld) >= ml.coneCutoff * dist + worldRad * (1.0f + max(ml.coneCutoff, 0.0f))) {
                return false;
            }
        }
    }

    if (testHiZ) {
        if (passIndex == 0u) {
            float3 prevCenterRel = centerGpu - gFrame.prevCameraOffsetGpuOrigin.xyz;
            float  prevNear      = max(gFrame.prevViewProjCameraRel[2][3], 1e-5f);
            if (isOccludedByHiZ(prevCenterRel, worldRad, gFrame.prevViewCameraRel, gFrame.prevViewProjCameraRel, gFrame.projParams.z, gFrame.projParams.w, prevNear)) {
                return false;
            }
        } else {
            if (isOccludedByHiZ(centerRel, worldRad, gFrame.viewCameraRel, gFrame.viewProjCameraRel, gFrame.projParams.x, gFrame.projParams.y, gFrame.cameraOffsetGpuOrigin.w)) {
                return false;
            }
        }
    }
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csCullInstances(uint3 dtid : SV_DispatchThreadID) {
    RWByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersUav];

    uint tid = dtid.x + dtid.y * (65535u * 64u);
    uint instIdx = 0u;
    if (gPush.passIndex == 0u) {
        instIdx = gPush.instStart + tid;
        if (instIdx >= gPush.instEnd || instIdx >= gFrame.counts.x) return;
    } else {
        uint occCount = min(counters.Load(8), gPush.maxOccluded);
        if (tid >= occCount) return;
        StructuredBuffer<uint> occList = ResourceDescriptorHeap[gPush.occludedListSrv];
        instIdx = occList[tid];
    }

    StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes    = ResourceDescriptorHeap[gFrame.bindless0.y];

    GpuInstanceData inst = instances[instIdx];
    if ((inst.flagsAndMaterial & kEntityVisible) == 0u) return;
    if (inst.meshIndex == kInvalidVisId) return;

    // Stationary transform background cache filter (bit 2 = only moving, bit 3 = only stationary)
    if ((gPush.lodFlags & 4u) != 0u && (inst.flagsAndMaterial & kEntityMoving) == 0u) return;
    if ((gPush.lodFlags & 8u) != 0u && (inst.flagsAndMaterial & kEntityMoving) != 0u) return;

    // Transparent-only WBOIT cull filter (bit 4 = skip 100% of pure-opaque instances!)
    if ((gPush.lodFlags & 16u) != 0u) {
        GpuMeshDesc mCheck = meshes[inst.meshIndex];
        bool maybeTrans = ((inst.flagsAndMaterial & kGpuInstanceOverrideMeshMats) == 0u) && (mCheck.matTableCount > 0u);
        if (!maybeTrans) {
            if ((inst.flagsAndMaterial & kEntityUseMaterialId) != 0u) {
                uint mid = (inst.flagsAndMaterial >> 8u) & 0xFFFFFFu;
                if (gFrame.bindless3.x != kInvalidVisId && mid < gFrame.bindless3.z) {
                    StructuredBuffer<GpuMaterial> mats = ResourceDescriptorHeap[gFrame.bindless3.x];
                    maybeTrans = (mats[mid].flags.x & 2u) != 0u;
                }
            } else {
                maybeTrans = (((inst.flagsAndMaterial >> 24u) & 0xFFu) == 1u);
            }
        }
        if (!maybeTrans) return;
    }

    float3 centerCamRel = inst.sphereGpuOrigin.xyz - gFrame.cameraOffsetGpuOrigin.xyz;
    float  radius       = inst.sphereGpuOrigin.w;

    // 1. Frustum cull against current camera
    bool preview = inst.meshIndex == gPush.stageIndex;
    if (!preview && !frustumTestSphere(centerCamRel, radius)) return;

    // 2. Hi-Z occlusion cull (skipped when lodFlags bit 1 = skipHiZ, e.g. transparent composite pass)
    bool skipHiZ = preview || (gPush.lodFlags & 2u) != 0u;
    bool useCurrHiZ = (gPush.lodFlags & 64u) != 0u;
    if (!skipHiZ) {
        if (gPush.passIndex == 0u && !useCurrHiZ) {
            float3 prevCenterCamRel = inst.sphereGpuOrigin.xyz - gFrame.prevCameraOffsetGpuOrigin.xyz;
            float  prevNear         = max(gFrame.prevViewProjCameraRel[2][3], 1e-5f);
            if (isOccludedByHiZ(prevCenterCamRel, radius, gFrame.prevViewCameraRel, gFrame.prevViewProjCameraRel, gFrame.projParams.z, gFrame.projParams.w, prevNear)) {
                uint slot;
                counters.InterlockedAdd(8, 1u, slot);
                if (slot < gPush.maxOccluded) {
                    RWStructuredBuffer<uint> occOut = ResourceDescriptorHeap[gPush.occludedListUav];
                    occOut[slot] = instIdx;
                    return;
                }
                // Record occluded-queue saturation while drawing conservatively on this pass.
                counters.InterlockedAdd(44, 1u);
            }
        } else {
            if (isOccludedByHiZ(centerCamRel, radius, gFrame.viewCameraRel, gFrame.viewProjCameraRel, gFrame.projParams.x, gFrame.projParams.y, gFrame.cameraOffsetGpuOrigin.w)) {
                return;
            }
        }
    }

    GpuMeshDesc mesh = meshes[inst.meshIndex];
    if (mesh.meshletCount == 0u) return;

    // 3. Select LOD0 (exact), giant-instance LOD0 slice, or source-owned compact silhouette LOD1
    uint mlStart = 0u;
    uint mlCount = mesh.meshletCount;
    if (gPush.mlSliceLimit != 0xFFFFFFFFu) {
        mlStart = gPush.mlSliceStart;
        mlCount = (gPush.mlSliceStart < mesh.meshletCount)
            ? min(mesh.meshletCount - gPush.mlSliceStart, gPush.mlSliceLimit)
            : 0u;
        if (mlCount == 0u) return;
    } else {
        uint lod1Count = mesh.lod1CountAndFlags & 0xFFFFu;
        if (!preview && !isOrthoCamera() && (gPush.lodFlags & 1u) != 0u && gFrame.counts.z == 0u && lod1Count > 0u) {
            float3 viewPos = mul((float3x3)gFrame.viewCameraRel, centerCamRel);
            float  zDist   = max(-viewPos.z, gFrame.cameraOffsetGpuOrigin.w);
            float  pxDiam  = (radius * gFrame.projParams.y * gFrame.viewportSize.y) / zDist;
            if (pxDiam < 10.0f) {
                mlStart = mesh.lod1MeshletOffset;
                mlCount = lod1Count;
            }
        }
    }

    // Track surviving instance & candidate meshlet telemetry (computed OUTSIDE WaveIsFirstLane!)
    uint visInstOff = (gPush.passIndex == 0u) ? 4u  : 20u;
    uint candMlOff  = (gPush.passIndex == 0u) ? 28u : 32u;
    uint waveInsts  = WaveActiveCountBits(true);
    uint waveCandMl = WaveActiveSum(mlCount);
    if (WaveIsFirstLane()) {
        counters.InterlockedAdd(visInstOff, waveInsts);
        counters.InterlockedAdd(candMlOff, waveCandMl);
    }

    // 4. Two-tier meshlet dispatch:
    //    - Small/medium CAD parts (<= 8 meshlets): inline normal-cone + frustum cull & emit straight to DrawMeshlets[]!
    //    - Large hero meshes (> 8 meshlets): emit 64-meshlet LargeMeshItem chunks for full-wave csCullLargeMeshlets!
    bool isSmall = (mlCount <= 8u);

    if (isSmall) {
        StructuredBuffer<GpuMeshlet> meshlets = ResourceDescriptorHeap[gFrame.bindless0.w];

        float3 c0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
        float3 c1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
        float3 c2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
        float  sx = length(c0), sy = length(c1), sz = length(c2);
        float  maxScale = max(max(sx, sy), sz);
        float  det = dot(c0, cross(c1, c2));
        bool   uniformPos  = (det > 0.0f) && (abs(sx - sy) < maxScale * 1e-3f) && (abs(sy - sz) < maxScale * 1e-3f);
        bool   closedSolid = (mesh.lod1CountAndFlags & kMeshClosedSolidFlag) != 0u;

        uint survivingIds[8];
        uint survCount = 0u;
        for (uint k = 0u; k < mlCount; ++k) {
            uint localMl = mlStart + k;
            GpuMeshlet ml = meshlets[mesh.meshletBase + localMl];
            if (isMeshletVisible(inst, ml, c0, c1, c2, sx, sy, sz, maxScale, uniformPos, closedSolid, gPush.passIndex, false)) {
                survivingIds[survCount++] = localMl;
            }
        }

        uint drawCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
        uint passBase   = (gPush.passIndex == 0u) ? 0u : min(counters.Load(0), gFrame.counts.y);
        uint waveOff    = WavePrefixSum(survCount);
        uint waveTot    = WaveActiveSum(survCount);
        uint waveBase   = 0u;
        if (WaveIsFirstLane() && waveTot > 0u) {
            counters.InterlockedAdd(drawCntOff, waveTot, waveBase);
        }
        uint dstBase = passBase + WaveReadLaneFirst(waveBase) + waveOff;
        uint maxDraw = gFrame.counts.y;

        RWStructuredBuffer<DrawMeshlet> drawOut = ResourceDescriptorHeap[gPush.drawMeshletsUav];
        uint droppedDraw = 0u;
        for (uint k = 0u; k < survCount; ++k) {
            uint dst = dstBase + k;
            if (dst >= maxDraw) {
                droppedDraw += (survCount - k);
                break;
            }
            DrawMeshlet dm;
            dm.instanceIdx  = instIdx;
            dm.localMeshlet = survivingIds[k];
            drawOut[dst] = dm;
        }
        if (droppedDraw > 0u) counters.InterlockedAdd(36, droppedDraw);
    } else {
        uint numChunks   = (mlCount + 63u) / 64u;
        uint largeCntOff = (gPush.passIndex == 0u) ? 12u : 24u;
        uint waveOff     = WavePrefixSum(numChunks);
        uint waveTot     = WaveActiveSum(numChunks);
        uint waveBase    = 0u;
        if (WaveIsFirstLane() && waveTot > 0u) {
            counters.InterlockedAdd(largeCntOff, waveTot, waveBase);
        }
        uint dstBase = WaveReadLaneFirst(waveBase) + waveOff;

        RWStructuredBuffer<LargeMeshItem> largeOut = ResourceDescriptorHeap[gPush.largeItemsUav];
        uint droppedLarge = 0u;
        for (uint k = 0u; k < numChunks; ++k) {
            uint dst = dstBase + k;
            if (dst >= gPush.maxLargeItems) {
                droppedLarge += (numChunks - k);
                break;
            }
            uint off = k * 64u;
            LargeMeshItem item;
            item.instanceIdx = instIdx;
            item.mlStart     = mlStart + off;
            item.mlCount     = min(64u, mlCount - off);
            item.pad         = 0u;
            largeOut[dst] = item;
        }
        if (droppedLarge > 0u) counters.InterlockedAdd(40, droppedLarge);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csCullLargeMeshlets(uint gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
    RWByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersUav];
    uint largeCntOff = (gPush.passIndex == 0u) ? 12u : 24u;
    uint totalLarge  = min(counters.Load(largeCntOff), gPush.maxLargeItems);
    uint itemIndex = gid.x + gid.y * 65535u;
    if (itemIndex >= totalLarge) return;

    StructuredBuffer<LargeMeshItem>   items     = ResourceDescriptorHeap[gPush.largeItemsSrv];
    StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
    StructuredBuffer<GpuMeshDesc>     meshes    = ResourceDescriptorHeap[gFrame.bindless0.y];
    StructuredBuffer<GpuMeshlet>      meshlets  = ResourceDescriptorHeap[gFrame.bindless0.w];

    LargeMeshItem   item = items[itemIndex];
    GpuInstanceData inst = instances[item.instanceIdx];
    GpuMeshDesc     mesh = meshes[inst.meshIndex];

    bool visible = false;
    uint localMl = item.mlStart + gtid;
    if (gtid < item.mlCount) {
        float3 c0 = float3(inst.r0.x, inst.r1.x, inst.r2.x);
        float3 c1 = float3(inst.r0.y, inst.r1.y, inst.r2.y);
        float3 c2 = float3(inst.r0.z, inst.r1.z, inst.r2.z);
        float  sx = length(c0), sy = length(c1), sz = length(c2);
        float  maxScale = max(max(sx, sy), sz);
        float  det = dot(c0, cross(c1, c2));
        bool   uniformPos  = (det > 0.0f) && (abs(sx - sy) < maxScale * 1e-3f) && (abs(sy - sz) < maxScale * 1e-3f);
        bool   closedSolid = (mesh.lod1CountAndFlags & kMeshClosedSolidFlag) != 0u;

        GpuMeshlet ml = meshlets[mesh.meshletBase + localMl];
        bool skipHiZ = (gPush.lodFlags & 2u) != 0u;
        bool useCurrHiZ = (gPush.lodFlags & 64u) != 0u;
        // Never drop large-mesh meshlets in Pass 1 via prev-Hi-Z without a Pass 2 retest list (prevents 1-frame popping on hero meshes!).
        bool testMlHiZ = ((gPush.passIndex != 0u) || useCurrHiZ) && !skipHiZ;
        uint hiZPass   = useCurrHiZ ? 1u : gPush.passIndex;
        visible = isMeshletVisible(inst, ml, c0, c1, c2, sx, sy, sz, maxScale, uniformPos, closedSolid, hiZPass, testMlHiZ);
    }

    uint drawCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
    uint passBase   = (gPush.passIndex == 0u) ? 0u : min(counters.Load(0), gFrame.counts.y);
    uint waveOff    = WavePrefixCountBits(visible);
    uint waveTot    = WaveActiveCountBits(visible);
    uint waveBase   = 0u;
    if (WaveIsFirstLane() && waveTot > 0u) {
        counters.InterlockedAdd(drawCntOff, waveTot, waveBase);
    }
    // CRITICAL: WaveReadLaneFirst MUST execute with the exact same active lane mask as WaveIsFirstLane!
    // Executing it inside `if (visible)` reads a non-zero lane (=0) whenever lane 0 is culled, overwriting drawOut[0..k]!
    uint dstBase = passBase + WaveReadLaneFirst(waveBase);
    if (visible) {
        uint dst = dstBase + waveOff;
        if (dst < gFrame.counts.y) {
            RWStructuredBuffer<DrawMeshlet> drawOut = ResourceDescriptorHeap[gPush.drawMeshletsUav];
            DrawMeshlet dm;
            dm.instanceIdx  = item.instanceIdx;
            dm.localMeshlet = localMl;
            drawOut[dst] = dm;
        } else {
            counters.InterlockedAdd(36, 1u);
        }
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void csFinalizeIndirect() {
    RWByteAddressBuffer counters = ResourceDescriptorHeap[gPush.countersUav];
    RWByteAddressBuffer indirect = ResourceDescriptorHeap[gPush.indirectArgsUav];

    if (gPush.stageIndex == 2u) {
        // Stage 2: accumulate completed page counters [0..44] into frame totals [48..92]
        [unroll]
        for (uint w = 0u; w < 12u; ++w) {
            uint off = w * 4u;
            counters.Store(48u + off, counters.Load(48u + off) + counters.Load(off));
        }
        return;
    }

    if (gPush.stageIndex == 0u) {
        // Stage 0: prepare Dispatch args for csCullLargeMeshlets (and Pass 2 csCullInstances when passIndex==0)
        uint largeCntOff = (gPush.passIndex == 0u) ? 12u : 24u;
        uint largeCnt    = min(counters.Load(largeCntOff), gPush.maxLargeItems);
        uint argOff      = (gPush.passIndex == 0u) ? 0u : 48u;
        indirect.Store3(argOff, uint3(min(largeCnt, 65535u), (largeCnt + 65534u) / 65535u, largeCnt > 0u ? 1u : 0u));

        if (gPush.passIndex == 0u) {
            uint occCount  = min(counters.Load(8), gPush.maxOccluded);
            uint occGroups = (occCount + 63u) / 64u;
            indirect.Store3(32, uint3(min(occGroups, 65535u), (occGroups + 65534u) / 65535u, occGroups > 0u ? 1u : 0u));
        }
    } else {
        // Stage 1: prepare Direct DispatchMesh args (dimX <= 1024, dimY <= 65535 -> up to 67M meshlets!)
        uint drawCntOff = (gPush.passIndex == 0u) ? 0u : 16u;
        uint passBase   = (gPush.passIndex == 0u) ? 0u : min(counters.Load(0), gFrame.counts.y);
        uint maxAvail   = (passBase < gFrame.counts.y) ? (gFrame.counts.y - passBase) : 0u;
        uint total      = min(counters.Load(drawCntOff), maxAvail);
        uint dimX = 0u, dimY = 0u, dimZ = 0u;
        if (total > 0u) {
            if (total <= kMeshDispatchDimX) {
                dimX = total;
                dimY = 1u;
            } else {
                dimX = kMeshDispatchDimX;
                dimY = (total + kMeshDispatchDimX - 1u) / kMeshDispatchDimX;
            }
            dimZ = 1u;
        }
        uint meshArgOff = (gPush.passIndex == 0u) ? 16u : 64u;
        indirect.Store3(meshArgOff, uint3(dimX, dimY, dimZ));
    }
}

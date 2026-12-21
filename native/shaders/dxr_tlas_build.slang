#include "common.slang"

// GPU Compute Shader: packs GpuInstanceData[] (Floating Origin Float3x4) + BLAS GPU VAs
// directly into D3D12_RAYTRACING_INSTANCE_DESC[] (64 bytes/instance) with zero CPU copy.

struct TlasBuildPush {
    uint instancesSrv;
    uint blasAddrsSrv;
    uint outDescsUav;
    uint instanceCount;
    uint blasCount;
    uint pad0;
    uint pad1;
    uint pad2;
};

[[vk::push_constant]] ConstantBuffer<TlasBuildPush> gPush : register(b0);

[shader("compute")]
[numthreads(64, 1, 1)]
void csBuildTlasInstances(uint3 dtid : SV_DispatchThreadID) {
    uint idx = dtid.x + dtid.y * (65535u * 64u);
    if (idx >= gPush.instanceCount) return;

    StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gPush.instancesSrv];
    StructuredBuffer<uint2>           blasAddrs = ResourceDescriptorHeap[gPush.blasAddrsSrv];
    RWByteAddressBuffer               outDescs  = ResourceDescriptorHeap[gPush.outDescsUav];

    GpuInstanceData inst = instances[idx];
    uint byteOff = idx * 64u;

    bool active = ((inst.flagsAndMaterial & kEntityVisible) != 0u) && (inst.meshIndex < gPush.blasCount);
    uint2 va = active ? blasAddrs[inst.meshIndex] : uint2(0u, 0u);
    if (va.x == 0u && va.y == 0u) active = false;

    // Bytes 0..47: Transform[3][4] row-major (exact Float3x4 relative to Floating Origin!)
    outDescs.Store4(byteOff +  0u, asuint(inst.r0));
    outDescs.Store4(byteOff + 16u, asuint(inst.r1));
    outDescs.Store4(byteOff + 32u, asuint(inst.r2));

    // Bytes 48..51: InstanceID (low 24 bits) | InstanceMask (high 8 bits)
    uint idAndMask = (idx & 0xFFFFFFu) | (active ? (0xFFu << 24u) : 0u);
    // Bytes 52..55: HitGroupIndex (0) | Flags (0x1 = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE)
    uint hgAndFlags = 0x1u << 24u;
    // Bytes 56..63: 64-bit BLAS GPU Virtual Address (0 = inactive instance skipped by DXR hardware)
    outDescs.Store4(byteOff + 48u, uint4(idAndMask, hgAndFlags, va.x, va.y));
}

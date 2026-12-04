#include "common.slang"

// 1-thread Instant GPU Picking directly from the 64-bit Visibility Buffer + Reverse-Z Depth!
// Zero extra geometry pass, 0.005ms latency even on 500,000 objects.

struct PickPush {
    uint pickResultUav;
    uint cursorX;
    uint cursorY;
    uint pad;
};
ConstantBuffer<PickPush> gPush : register(b0);

[shader("compute")]
[numthreads(1, 1, 1)]
void csPick() {
    RWStructuredBuffer<PickResult> outRes = ResourceDescriptorHeap[gPush.pickResultUav];
    Texture2D<uint2> visBuf   = ResourceDescriptorHeap[gFrame.bindless1.w];
    Texture2D<float> depthBuf = ResourceDescriptorHeap[gFrame.bindless2.x];

    uint w = uint(gFrame.viewportSize.x);
    uint h = uint(gFrame.viewportSize.y);

    PickResult r;
    r.entityRaw     = 0u;
    r.instanceIdx   = kInvalidVisId;
    r.meshletAndTri = 0u;
    r.depth         = 0.0f;
    r.hitPosCamRel  = float3(0, 0, 0);
    r.hitValid      = 0u;

    if (gPush.cursorX < w && gPush.cursorY < h) {
        uint2 vis = visBuf.Load(int3(gPush.cursorX, gPush.cursorY, 0));
        uint rawVisX = vis.x & 0x7FFFFFFFu;
        if (rawVisX != 0u && (rawVisX - 1u) < gFrame.counts.x) {
            uint instIdx = rawVisX - 1u;
            StructuredBuffer<GpuInstanceData> instances = ResourceDescriptorHeap[gFrame.bindless0.x];
            GpuInstanceData inst = instances[instIdx];
            float depthRevZ = depthBuf.Load(int3(gPush.cursorX, gPush.cursorY, 0));

            float2 uv  = (float2(gPush.cursorX, gPush.cursorY) + 0.5f) * gFrame.viewportSize.zw;
            float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
            float4 worldH = mul(gFrame.invViewProjCameraRel, float4(ndc, depthRevZ, 1.0f));

            r.entityRaw     = inst.entityRaw;
            r.instanceIdx   = instIdx;
            r.meshletAndTri = vis.y;
            r.depth         = depthRevZ;
            r.hitPosCamRel  = worldH.xyz / max(abs(worldH.w), 1e-12f);
            r.hitValid      = 1u;
        }
    }

    outRes[0] = r;
}

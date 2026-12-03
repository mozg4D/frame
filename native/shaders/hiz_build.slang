#include "common.slang"

// Reverse-Z Conservative Min-Depth Hi-Z Pyramid Generator.

struct HizPush {
    uint srcSrv;
    uint dstUav;
    uint srcWidth;
    uint srcHeight;
    uint dstWidth;
    uint dstHeight;
    uint pad0;
    uint pad1;
};
ConstantBuffer<HizPush> gPush : register(b0);

[shader("compute")]
[numthreads(8, 8, 1)]
void csHizMip0(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= gPush.dstWidth || dtid.y >= gPush.dstHeight) return;

    Texture2D<float>   srcDepth = ResourceDescriptorHeap[gPush.srcSrv];
    RWTexture2D<float> dstHiz   = ResourceDescriptorHeap[gPush.dstUav];

    // Map dst texel to 2x2 (or 1x1) region of full-res depth buffer and take conservative MIN (Reverse-Z farthest)
    float2 scale = float2(float(gPush.srcWidth) / float(gPush.dstWidth),
                          float(gPush.srcHeight) / float(gPush.dstHeight));
    uint2 p0 = uint2(floor(float2(dtid.xy) * scale));
    uint2 p1 = min(p0 + uint2(1, 0), uint2(gPush.srcWidth - 1, gPush.srcHeight - 1));
    uint2 p2 = min(p0 + uint2(0, 1), uint2(gPush.srcWidth - 1, gPush.srcHeight - 1));
    uint2 p3 = min(p0 + uint2(1, 1), uint2(gPush.srcWidth - 1, gPush.srcHeight - 1));

    float d0 = srcDepth.Load(int3(p0, 0));
    float d1 = srcDepth.Load(int3(p1, 0));
    float d2 = srcDepth.Load(int3(p2, 0));
    float d3 = srcDepth.Load(int3(p3, 0));

    dstHiz[dtid.xy] = min(min(d0, d1), min(d2, d3));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csHizDownsample(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= gPush.dstWidth || dtid.y >= gPush.dstHeight) return;

    Texture2D<float>   srcHiz = ResourceDescriptorHeap[gPush.srcSrv];
    RWTexture2D<float> dstHiz = ResourceDescriptorHeap[gPush.dstUav];

    uint2 base = dtid.xy * 2u;
    uint2 maxC = uint2(gPush.srcWidth - 1u, gPush.srcHeight - 1u);

    float d0 = srcHiz.Load(int3(min(base + uint2(0, 0), maxC), 0));
    float d1 = srcHiz.Load(int3(min(base + uint2(1, 0), maxC), 0));
    float d2 = srcHiz.Load(int3(min(base + uint2(0, 1), maxC), 0));
    float d3 = srcHiz.Load(int3(min(base + uint2(1, 1), maxC), 0));
    float m  = min(min(d0, d1), min(d2, d3));

    // Handle odd source dimensions conservatively
    if ((gPush.srcWidth & 1u) != 0u) {
        m = min(m, srcHiz.Load(int3(min(base + uint2(2, 0), maxC), 0)));
        m = min(m, srcHiz.Load(int3(min(base + uint2(2, 1), maxC), 0)));
    }
    if ((gPush.srcHeight & 1u) != 0u) {
        m = min(m, srcHiz.Load(int3(min(base + uint2(0, 2), maxC), 0)));
        m = min(m, srcHiz.Load(int3(min(base + uint2(1, 2), maxC), 0)));
    }
    if ((gPush.srcWidth & 1u) != 0u && (gPush.srcHeight & 1u) != 0u) {
        m = min(m, srcHiz.Load(int3(min(base + uint2(2, 2), maxC), 0)));
    }

    dstHiz[dtid.xy] = m;
}

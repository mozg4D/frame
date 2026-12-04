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

    // Exact conservative MIN over ALL source depth pixels overlapping this Hi-Z mip0 texel
    // (at most 3x3 since dst = prevPow2(src) >= src/2 -> zero dropped background gaps!)
    uint x0 = (dtid.x * gPush.srcWidth) / gPush.dstWidth;
    uint x1 = min(((dtid.x + 1u) * gPush.srcWidth + gPush.dstWidth - 1u) / gPush.dstWidth - 1u, gPush.srcWidth - 1u);
    uint y0 = (dtid.y * gPush.srcHeight) / gPush.dstHeight;
    uint y1 = min(((dtid.y + 1u) * gPush.srcHeight + gPush.dstHeight - 1u) / gPush.dstHeight - 1u, gPush.srcHeight - 1u);
    x1 = max(x1, x0);
    y1 = max(y1, y0);

    float minD = 1.0f;
    for (uint y = y0; y <= y1; ++y) {
        for (uint x = x0; x <= x1; ++x) {
            minD = min(minD, srcDepth.Load(int3(x, y, 0)));
        }
    }

    dstHiz[dtid.xy] = minD;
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

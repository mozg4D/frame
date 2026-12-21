// Single-source Unite coarse-to-fine detail restoration shader.
// Compiled to DXIL (cs_6_6) via native/CMakeLists.txt and synced to #frame-unite-restore-wgsl via tools/sync-slang-wgsl.mjs.

struct UniteRestoreParams {
    uint4  tileOrigin;
    uint4  tileSize;
    uint4  coarseDims;
    float4 invStep;
};

[[vk::binding(0, 0)]] StructuredBuffer<uint>              gRawTile      : register(t0);
[[vk::binding(1, 0)]] StructuredBuffer<int>               gBasePacked   : register(t1);
[[vk::binding(2, 0)]] StructuredBuffer<int>               gSmoothPacked : register(t2);
[[vk::binding(3, 0)]] RWStructuredBuffer<uint>            gOutTile      : register(u0);
[[vk::binding(4, 0)]] ConstantBuffer<UniteRestoreParams>  gRp           : register(b0);

float restoreUnpackTileI16(uint i) {
    uint w = gRawTile[i >> 1u] >> ((i & 1u) * 16u);
    return float(asint(w << 16u) >> 16);
}

float restoreReadPackedAt(bool isSmooth, int x, int y, int z) {
    if (x < 0 || y < 0 || z < 0 ||
        uint(x) >= gRp.coarseDims.x || uint(y) >= gRp.coarseDims.y || uint(z) >= gRp.coarseDims.z) {
        return -4095.0f;
    }
    uint tx = uint(isSmooth ? gSmoothPacked[0] : gBasePacked[0]);
    uint ty = uint(isSmooth ? gSmoothPacked[1] : gBasePacked[1]);
    uint nTiles = uint(isSmooth ? gSmoothPacked[3] : gBasePacked[3]);
    uint bx = uint(x) >> 3u;
    uint by = uint(y) >> 3u;
    uint bz = uint(z) >> 3u;
    uint k = 4u + bx + tx * (by + ty * bz);
    int m = isSmooth ? gSmoothPacked[k] : gBasePacked[k];
    if (m == -1) return -4095.0f;
    if (m == -2) return 4095.0f;
    uint off = (uint(x) & 7u) | ((uint(y) & 7u) << 3u) | ((uint(z) & 7u) << 6u);
    uint idx = 4u + nTiles + (uint(m) << 8u) + (off >> 1u);
    uint rawWord = uint(isSmooth ? gSmoothPacked[idx] : gBasePacked[idx]);
    uint s = rawWord >> ((off & 1u) * 16u);
    return float(asint(s << 16u) >> 16);
}

float restoreSampleCoarse(bool isSmooth, float px, float py, float pz) {
    float fx0 = floor(px);
    float fy0 = floor(py);
    float fz0 = floor(pz);
    int a = int(fx0);
    int b = int(fy0);
    int c = int(fz0);
    float fx = px - fx0;
    float fy = py - fy0;
    float fz = pz - fz0;
    float v = 0.0f;
    for (int k = 0; k < 2; k += 1) {
        float wz = (k != 0) ? fz : (1.0f - fz);
        for (int j = 0; j < 2; j += 1) {
            float wy = (j != 0) ? fy : (1.0f - fy);
            v += wz * wy * ((1.0f - fx) * restoreReadPackedAt(isSmooth, a, b + j, c + k) +
                            fx * restoreReadPackedAt(isSmooth, a + 1, b + j, c + k));
        }
    }
    return v;
}

uint restoreEval(uint idx) {
    if (idx >= gRp.tileSize.w) return 0u;
    uint plane = gRp.tileSize.x * gRp.tileSize.y;
    uint lx = idx % gRp.tileSize.x;
    uint ly = (idx / gRp.tileSize.x) % gRp.tileSize.y;
    uint lz = idx / plane;
    uint gx = gRp.tileOrigin.x + lx;
    uint gy = gRp.tileOrigin.y + ly;
    uint gz = gRp.tileOrigin.z + lz;
    float px = float(gx) * gRp.invStep.x;
    float py = float(gy) * gRp.invStep.x;
    float pz = float(gz) * gRp.invStep.x;
    float v = restoreSampleCoarse(true, px, py, pz);
    float low = restoreSampleCoarse(false, px, py, pz);
    float fine = restoreUnpackTileI16(idx);
    float retain = clamp((abs(low) / 4095.0f - 0.55f) / 0.4f, 0.0f, 1.0f);
    if (low * fine < 0.0f || abs(fine) < 4095.0f) {
        v += retain * (fine - low);
    }
    return uint(int(clamp(round(v), -4095.0f, 4095.0f))) & 65535u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void restore(uint3 g : SV_DispatchThreadID) {
    uint i = g.x + g.y * 4194240u;
    uint idx = 2u * i;
    if (idx >= gRp.tileSize.w) return;
    gOutTile[i] = restoreEval(idx) | (restoreEval(idx + 1u) << 16u);
}

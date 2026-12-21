// Single-source Unite metric SDF reinitialization & slit-protected smoothing filter.
// Compiled to DXIL (cs_6_6) via native/CMakeLists.txt and synced to #frame-unite-filter via tools/sync-slang-wgsl.mjs.

struct UniteFilterSettings {
    uint4  dims;
    uint4  output;
    float4 weights[5];
    float4 support;
};

[[vk::binding(0, 0)]] StructuredBuffer<uint>              gSource : register(t0);
[[vk::binding(1, 0)]] RWStructuredBuffer<float>           gA      : register(u0);
[[vk::binding(2, 0)]] RWStructuredBuffer<float>           gB      : register(u1);
[[vk::binding(3, 0)]] RWStructuredBuffer<float>           gC      : register(u2);
[[vk::binding(4, 0)]] RWStructuredBuffer<uint>            gResult : register(u3);
[[vk::binding(5, 0)]] ConstantBuffer<UniteFilterSettings> gP      : register(b0);

int filterRaw(uint i) {
    uint q = gSource[i / 2u] >> ((i & 1u) * 16u);
    return asint(q << 16u) >> 16;
}

uint filterLinear(uint3 g) {
    return g.x + 4194240u * g.y;
}

uint filterStride(uint d) {
    return (d == 2u) ? (gP.dims.x * gP.dims.y) : ((d == 1u) ? gP.dims.x : 1u);
}

uint3 filterCoords(uint q) {
    return uint3(q % gP.dims.x, (q / gP.dims.x) % gP.dims.y, q / (gP.dims.x * gP.dims.y));
}

float filterSignValue(float v, bool inside) {
    return inside ? v : -v;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void seed(uint3 g : SV_DispatchThreadID) {
    uint q = filterLinear(g);
    if (q >= gP.dims.w) return;
    int s = filterRaw(q);
    uint3 xyz = filterCoords(q);
    float value = gP.support.y;
    if (xyz.x > 0u && xyz.y > 0u && xyz.z > 0u &&
        xyz.x + 1u < gP.dims.x && xyz.y + 1u < gP.dims.y && xyz.z + 1u < gP.dims.z) {
        float reciprocal = 0.0f;
        bool cut = false;
        for (uint d = 0u; d < 3u; d += 1u) {
            uint step = filterStride(d);
            int u = filterRaw(q - step);
            int v = filterRaw(q + step);
            if ((u > 0) != (s > 0) || (v > 0) != (s > 0)) {
                cut = true;
                int far = max(((u > 0) != (s > 0)) ? abs(u) : 0,
                              ((v > 0) != (s > 0)) ? abs(v) : 0);
                float inv = 1.0f + float(far) / float(max(abs(s), 1));
                reciprocal += inv * inv;
            }
        }
        if (cut) {
            value = (gP.support.z > 1.0f) ? rsqrt(max(reciprocal, 1.0f)) : (float(abs(s)) / 4095.0f);
        }
    }
    gA[q] = filterSignValue(value, s > 0);
}

float filterEikonal(float3 values) {
    float l = min(values.x, min(values.y, values.z));
    float h = max(values.x, max(values.y, values.z));
    float m = values.x + values.y + values.z - l - h;
    float lm = m - l;
    if (lm >= 1.0f) return l + 1.0f;
    float v = 0.5f * (l + m + sqrt(max(0.0f, 2.0f - lm * lm)));
    if (v <= h) return v;
    float mh = m - h;
    float hl = h - l;
    return (l + m + h + sqrt(max(0.0f, 3.0f - lm * lm - mh * mh - hl * hl))) / 3.0f;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void extend(uint3 g : SV_DispatchThreadID) {
    uint q = filterLinear(g);
    if (q >= gP.dims.w) return;
    float original = gA[q];
    float d = abs(original);
    uint3 xyz = filterCoords(q);
    if (d <= 1.0f || xyz.x == 0u || xyz.y == 0u || xyz.z == 0u ||
        xyz.x + 1u >= gP.dims.x || xyz.y + 1u >= gP.dims.y || xyz.z + 1u >= gP.dims.z) {
        gB[q] = original;
        return;
    }
    uint y = gP.dims.x;
    uint z = y * gP.dims.y;
    float3 n = min(abs(float3(gA[q - 1u], gA[q - y], gA[q - z])),
                   abs(float3(gA[q + 1u], gA[q + y], gA[q + z])));
    if (min(n.x, min(n.y, n.z)) + 0.55f >= d) {
        gB[q] = original;
        return;
    }
    gB[q] = filterSignValue(min(d, filterEikonal(n)), original > 0.0f);
}

float filterWeight(uint i) {
    float4 w4 = gP.weights[i / 4u];
    uint lane = i & 3u;
    return (lane == 0u) ? w4.x : ((lane == 1u) ? w4.y : ((lane == 2u) ? w4.z : w4.w));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void blurX(uint3 g : SV_DispatchThreadID) {
    uint q = filterLinear(g);
    if (q >= gP.dims.w) return;
    uint r = uint(gP.support.w);
    uint x = q % gP.dims.x;
    if (x < r || x + r >= gP.dims.x) return;
    float v = filterWeight(0u) * gA[q];
    for (uint k = 1u; k <= r; k += 1u) {
        v += filterWeight(k) * (gA[q - k] + gA[q + k]);
    }
    gB[q] = v;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void blurY(uint3 g : SV_DispatchThreadID) {
    uint q = filterLinear(g);
    if (q >= gP.dims.w) return;
    uint r = uint(gP.support.w);
    uint y = (q / gP.dims.x) % gP.dims.y;
    if (y < r || y + r >= gP.dims.y) return;
    float v = filterWeight(0u) * gB[q];
    for (uint k = 1u; k <= r; k += 1u) {
        uint d = k * gP.dims.x;
        v += filterWeight(k) * (gB[q - d] + gB[q + d]);
    }
    gC[q] = v;
}

float3 filterGrad(uint q) {
    uint y = gP.dims.x;
    uint z = y * gP.dims.y;
    return float3(gA[q + 1u] - gA[q - 1u], gA[q + y] - gA[q - y], gA[q + z] - gA[q - z]);
}

uint filterSampleOut(uint i) {
    uint3 xyz = uint3(i % gP.output.x, (i / gP.output.x) % gP.output.y, i / (gP.output.x * gP.output.y)) + gP.output.w;
    uint q = xyz.x + gP.dims.x * (xyz.y + gP.dims.y * xyz.z);
    uint z = gP.dims.x * gP.dims.y;
    uint r = uint(gP.support.w);
    float v = filterWeight(0u) * gC[q];
    for (uint k = 1u; k <= r; k += 1u) {
        v += filterWeight(k) * (gC[q - k * z] + gC[q + k * z]);
    }
    float o = gA[q];
    if (abs(v - o) > 0.001f && abs(o) < float(r) + 1.0f) {
        // Limit the filter on both sides of a nearby thin sheet or slit.
        float protect = 0.0f;
        int reach = int(ceil(2.0f * gP.support.x)) + 2;
        for (uint d = 0u; d < 3u; d += 1u) {
            int t = int(filterStride(d));
            float previous = -1e6f;
            float3 firstNormal = float3(0.0f, 0.0f, 0.0f);
            int f = filterRaw(uint(int(q) - reach * t));
            for (int j = 1 - reach; j <= reach; j += 1) {
                uint k = uint(int(q) + j * t);
                int gVal = filterRaw(k);
                if ((f > 0) != (gVal > 0)) {
                    float u = float(abs(f)) / float(max(1, abs(gVal) + abs(f)));
                    float cut = float(j - 1) + u;
                    float thickness = cut - previous;
                    if (thickness < 2.0f * gP.support.x + 1.0f && previous <= 1.75f && cut >= -1.75f) {
                        float3 lastNormal = filterGrad(uint(int(k) + t));
                        float cosine = dot(firstNormal, lastNormal) *
                            rsqrt(max(1e-12f, dot(firstNormal, firstNormal) * dot(lastNormal, lastNormal)));
                        float near = max(0.0f, max(previous, -cut));
                        float strength = (1.0f - smoothstep(0.65f, 1.75f, near)) *
                            (1.0f - smoothstep(gP.support.x, 2.0f * gP.support.x + 1.0f, thickness));
                        protect = max(protect, strength * smoothstep(0.88f, 0.97f, -cosine));
                    }
                    firstNormal = filterGrad(uint(int(k) - 2 * t));
                    previous = cut;
                }
                f = gVal;
            }
        }
        v = lerp(v, o, protect);
    }
    return uint(int(round(clamp(v, -1.0f, 1.0f) * 4095.0f))) & 65535u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void blurZ(uint3 g : SV_DispatchThreadID) {
    uint i = 2u * filterLinear(g);
    if (i >= gP.output.x * gP.output.y * gP.output.z) return;
    gResult[i / 2u] = filterSampleOut(i) | (filterSampleOut(i + 1u) << 16u);
}

// Single-source perceptual color -> height -> tangent-space normal map compute kernels.
// Shared by Frame.exe DX12 Compute (cs_6_6) and PWA WebGPU (#frame-normal-map-kernel via tools/sync-slang-wgsl.mjs).

struct Settings {
    uint2  size;
    uint   mode;
    uint   wrap;
    float2 range;
    float  gamma;
    float  denoise;
    float3 bands;
    float  strength;
    float4 feature; // threshold, background, bevel radius (pixels), microdetail
    float  ySign;
    int    step;
    int    morphology;
    float  padding;
};

[[vk::binding(0, 0)]] Texture2D<float4>                      src           : register(t0);
[[vk::binding(1, 0)]] [format("rgba16f")] WTexture2D<float4> dst           : register(u0);
[[vk::binding(2, 0)]] ConstantBuffer<Settings>               s             : register(b0);
[[vk::binding(3, 0)]] SamplerState                           linearSampler : register(s0);
[[vk::binding(4, 0)]] [format("rgba8")]   WTexture2D<float4> normals       : register(u1);

int2 nmCoord(int2 p, int2 size) {
    if (s.wrap != 0u) {
        return p - size * int2(floor(float2(p) / float2(size)));
    }
    return clamp(p, int2(0, 0), size - int2(1, 1));
}

float4 nmLoad(int2 p) {
    uint w, h;
    src.GetDimensions(w, h);
    return src.Load(int3(nmCoord(p, int2(int(w), int(h))), 0));
}

float nmLuma(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

float nmValue(float3 c) {
    float h = nmLuma(c);
    if (s.mode == 1u) {
        h = max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b);
    }
    float t = clamp((h - s.range.x) / max(s.range.y - s.range.x, 0.02f), 0.0f, 1.0f);
    if (s.gamma == 1.0f) return t;
    return pow(t, s.gamma);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void prepare(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= s.size)) return;
    int2 p = int2(id.xy);
    float center = nmValue(nmLoad(p).rgb);
    float h = 0.0f;
    float total = 0.0f;
    // Small bilateral filter reduces JPEG/WebP grain without erasing thin grooves.
    for (int y = -1; y <= 1; y += 1) {
        for (int x = -1; x <= 1; x += 1) {
            float v = nmValue(nmLoad(p + int2(x, y)).rgb);
            float spatial = float(((x == 0) ? 2 : 1) * ((y == 0) ? 2 : 1));
            float w = spatial / (1.0f + 60.0f * (v - center) * (v - center));
            h += w * v;
            total += w;
        }
    }
    h = lerp(center, h / total, s.denoise);
    float raw = nmLuma(nmLoad(p).rgb);
    if (s.mode == 2u) {
        h = (abs(raw - s.feature.y) > s.feature.x) ? 1.0f : 0.0f;
    }
    if (s.mode == 3u) {
        h = smoothstep(s.feature.x - 0.025f, s.feature.x + 0.025f, raw);
    }
    dst.Store(id.xy, float4(h, raw, 0.0f, 1.0f));
}

// Close the two lit/shadowed halves of an emboss before estimating its bevel.
[shader("compute")]
[numthreads(8, 8, 1)]
void morphology(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= s.size)) return;
    int2 p = int2(id.xy);
    float v = (s.morphology > 0) ? 0.0f : 1.0f;
    for (int k = -3; k <= 3; k += 1) {
        float h = nmLoad(p + ((s.step != 0) ? int2(0, k) : int2(k, 0))).r;
        if (s.morphology > 0) {
            v = max(v, h);
        } else {
            v = min(v, h);
        }
    }
    dst.Store(id.xy, float4(v, nmLoad(p).g, 0.0f, 1.0f));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void seed(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= s.size)) return;
    int2 p = int2(id.xy);
    float4 v = nmLoad(p);
    // Relative coordinates avoid Float16 precision loss on large images.
    float2 rel = (v.r < 0.5f) ? float2(0.0f, 0.0f) : float2(60000.0f, 60000.0f);
    dst.Store(id.xy, float4(rel, v.g, v.r));
}

// Scoped in `nm` so `-entry nm.distance` resolves cleanly without colliding with Slang's built-in `distance()` intrinsic;
// Slang still emits the exact WGSL entry point name `fn distance(...)`.
namespace nm {
[shader("compute")]
[numthreads(8, 8, 1)]
void distance(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= s.size)) return;
    int2 p = int2(id.xy);
    float4 v = nmLoad(p);
    float2 nearest = v.xy;
    float best = dot(nearest, nearest);
    for (int y = -1; y <= 1; y += 1) {
        for (int x = -1; x <= 1; x += 1) {
            int2 offset = int2(x, y) * s.step;
            float2 candidate = nmLoad(p + offset).xy + float2(offset);
            float d = dot(candidate, candidate);
            if (d < best) {
                nearest = candidate;
                best = d;
            }
        }
    }
    dst.Store(id.xy, float4(nearest, v.zw));
}
}

[shader("compute")]
[numthreads(8, 8, 1)]
void bevel(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= s.size)) return;
    int2 p = int2(id.xy);
    float4 v = nmLoad(p);
    float d = max(0.0f, length(v.xy) - 0.5f);
    float h = sin(min(d / s.feature.z, 1.0f) * 1.570796327f) * v.w;
    dst.Store(id.xy, float4(h, v.z, 0.0f, 1.0f));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void downsample(uint3 id : SV_DispatchThreadID) {
    uint dw, dh;
    dst.GetDimensions(dw, dh);
    uint2 size = uint2(dw, dh);
    if (any(id.xy >= size)) return;
    // 4 bilinear reads = separable [1 3 3 1] low pass, including odd dimensions.
    uint sw, sh;
    src.GetDimensions(sw, sh);
    float2 srcSize = float2(float(sw), float(sh));
    float2 center = (float2(id.xy) + 0.5f) * srcSize / float2(size);
    float2 inv = 1.0f / srcSize;
    float4 v = float4(0.0f, 0.0f, 0.0f, 0.0f);
    for (int y = -1; y <= 1; y += 2) {
        for (int x = -1; x <= 1; x += 2) {
            v += src.SampleLevel(linearSampler, (center + float2(float(x), float(y)) * 0.75f) * inv, 0.0f);
        }
    }
    dst.Store(id.xy, v * 0.25f);
}

float2 nmSampleHeight(float2 uv, float level) {
    return src.SampleLevel(linearSampler, uv, level).rg;
}

float2 nmGradient(float2 uv, float level) {
    float2 step = exp2(level) / float2(s.size);
    float dx = nmSampleHeight(uv + float2(step.x, 0.0f), level).r
             - nmSampleHeight(uv - float2(step.x, 0.0f), level).r;
    float dy = nmSampleHeight(uv + float2(0.0f, step.y), level).r
             - nmSampleHeight(uv - float2(0.0f, step.y), level).r;
    return float2(dx, dy) * (0.5f / exp2(level));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void normal(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= s.size)) return;
    float2 uv = (float2(id.xy) + 0.5f) / float2(s.size);
    uint sw, sh, numLevels;
    src.GetDimensions(0u, sw, sh, numLevels);
    float maxLevel = float(numLevels - 1u);
    // Difference-of-Gaussian bands suppress broad baked lighting and albedo stains.
    float2 g0 = nmGradient(uv, 0.0f);
    float2 g1 = nmGradient(uv, min(1.0f, maxLevel));
    float2 g3 = nmGradient(uv, min(3.0f, maxLevel));
    float2 g5 = nmGradient(uv, min(5.0f, maxLevel));
    float2 g = s.bands.x * (g0 - g1) + s.bands.y * (g1 - g3) + s.bands.z * (g3 - g5);
    if (s.mode >= 2u && s.feature.w > 0.0f) {
        float2 d = 1.0f / float2(s.size);
        float2 micro = float2(
            nmSampleHeight(uv + float2(d.x, 0.0f), 0.0f).g - nmSampleHeight(uv - float2(d.x, 0.0f), 0.0f).g,
            nmSampleHeight(uv + float2(0.0f, d.y), 0.0f).g - nmSampleHeight(uv - float2(0.0f, d.y), 0.0f).g
        ) * 0.5f;
        g += micro * s.feature.w;
    }
    // Image rows point down; tangent +Y points up. DirectX flips only green.
    float3 n = normalize(float3(-g.x * s.strength, g.y * s.strength * s.ySign, 1.0f));
    normals.Store(id.xy, float4(n * 0.5f + 0.5f, 1.0f));
}

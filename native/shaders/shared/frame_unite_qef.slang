// Single-source Unite 27-active-set clamped QR-QEF Jacobi SVD solver.
// Compiled to DXIL (cs_6_6) via native/CMakeLists.txt and synced to #frame-unite-qef-wgsl via tools/sync-slang-wgsl.mjs.

struct UniteQefParams {
    uint count;
    uint _p0;
    uint _p1;
    uint _p2;
};

[[vk::binding(0, 0)]] StructuredBuffer<float>         gQefData : register(t0);
[[vk::binding(1, 0)]] StructuredBuffer<uint>          gQefMeta : register(t1);
[[vk::binding(2, 0)]] RWStructuredBuffer<float>       gQefOut  : register(u0);
[[vk::binding(3, 0)]] ConstantBuffer<UniteQefParams>  gQp      : register(b0);

struct UniteFreeSol {
    float3 delta;
    float3 sigma;
    uint   rank;
};

bool qefIsFiniteF(float x) {
    return (asuint(x) & 0x7f800000u) != 0x7f800000u;
}

float qefHypot2(float a, float b) {
    float s = max(abs(a), abs(b));
    if (s == 0.0f) return 0.0f;
    float x = a / s;
    float y = b / s;
    return s * sqrt(x * x + y * y);
}

float qefHypot3(float a, float b, float c) {
    float s = max(abs(a), max(abs(b), abs(c)));
    if (s == 0.0f) return 0.0f;
    float x = a / s;
    float y = b / s;
    float z = c / s;
    return s * sqrt(x * x + y * y + z * z);
}

float qefColDot(float a[9], uint p, uint q) {
    return a[p] * a[q] + a[3u + p] * a[3u + q] + a[6u + p] * a[6u + q];
}

UniteFreeSol qefSolveFree(float aIn[9], float3 rhs, float relCutoff) {
    float A[9];
    for (uint i = 0u; i < 9u; i += 1u) A[i] = aIn[i];
    float V[9] = { 1.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f };
    for (uint sweep = 0u; sweep < 16u; sweep += 1u) {
        bool changed = false;
        for (uint p = 0u; p < 2u; p += 1u) {
            for (uint q = p + 1u; q < 3u; q += 1u) {
                float alpha = qefColDot(A, p, p);
                float beta = qefColDot(A, q, q);
                if (alpha == 0.0f || beta == 0.0f) continue;
                float gamma = qefColDot(A, p, q);
                float limit = 2e-7f * sqrt(alpha) * sqrt(beta);
                if (abs(gamma) <= limit) continue;
                float delta = (beta - alpha) * 0.5f;
                float denom = abs(delta) + qefHypot2(delta, gamma);
                float mag = abs(gamma) / denom;
                float tangent = (delta == 0.0f) ? 1.0f : (((delta > 0.0f) == (gamma > 0.0f)) ? mag : -mag);
                float c = 1.0f / sqrt(1.0f + tangent * tangent);
                float s = c * tangent;
                for (uint row = 0u; row < 3u; row += 1u) {
                    uint ap = row * 3u + p;
                    uint aq = row * 3u + q;
                    float ax = A[ap];
                    float ay = A[aq];
                    A[ap] = c * ax - s * ay;
                    A[aq] = s * ax + c * ay;
                    float vx = V[ap];
                    float vy = V[aq];
                    V[ap] = c * vx - s * vy;
                    V[aq] = s * vx + c * vy;
                }
                changed = true;
            }
        }
        if (!changed) break;
    }
    float s0 = qefHypot3(A[0], A[3], A[6]);
    float s1 = qefHypot3(A[1], A[4], A[7]);
    float s2 = qefHypot3(A[2], A[5], A[8]);
    float sigmaMax = max(s0, max(s1, s2));
    float3 d = float3(0.0f, 0.0f, 0.0f);
    uint rank = 0u;
    if (sigmaMax > 0.0f) {
        float cutoff = relCutoff * sigmaMax;
        for (uint col = 0u; col < 3u; col += 1u) {
            float sCol = (col == 0u) ? s0 : ((col == 1u) ? s1 : s2);
            if (sCol == 0.0f || sCol < cutoff) continue;
            rank += 1u;
            float proj = (A[col] / sCol) * rhs.x + (A[3u + col] / sCol) * rhs.y + (A[6u + col] / sCol) * rhs.z;
            float coef = proj / sCol;
            d += float3(V[col], V[3u + col], V[6u + col]) * coef;
        }
    }
    UniteFreeSol sol;
    sol.delta = d;
    sol.sigma = float3(s0, s1, s2);
    sol.rank = rank;
    return sol;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void solveQef(uint3 g : SV_DispatchThreadID) {
    uint id = g.x + g.y * 4194240u;
    if (id >= gQp.count) return;
    uint mb = 4u * id;
    uint count = gQefMeta[mb];
    uint ob = 8u * id;
    if (count == 0u) {
        for (uint i = 0u; i < 8u; i += 1u) gQefOut[ob + i] = 0.0f;
        return;
    }
    float halfSize = asfloat(gQefMeta[mb + 1u]);
    float relCutoff = asfloat(gQefMeta[mb + 2u]);
    uint db = 16u * id;
    float3 r0 = float3(gQefData[db], gQefData[db + 1u], gQefData[db + 2u]);
    float3 r1 = float3(0.0f, gQefData[db + 4u], gQefData[db + 5u]);
    float3 r2 = float3(0.0f, 0.0f, gQefData[db + 7u]);
    float3 baseB = float3(gQefData[db + 3u], gQefData[db + 6u], gQefData[db + 8u]);
    float r33 = gQefData[db + 9u];
    float3 mean = float3(gQefData[db + 10u], gQefData[db + 11u], gQefData[db + 12u]);
    float s0 = (abs(r0.x) + abs(r0.y) + abs(r0.z)) * halfSize;
    float s1 = (abs(r1.y) + abs(r1.z)) * halfSize;
    float s2 = abs(r2.z) * halfSize;
    float scale = max(max(abs(baseB.x), abs(baseB.y)), max(abs(baseB.z), max(s0, max(s1, s2))));
    float eightEps = 9.5367431640625e-7f;
    float evalNoise = eightEps * scale;
    float absTie = evalNoise * evalNoise;
    bool hasBest = false;
    float bestError = 0.0f;
    float bestDist = 0.0f;
    float3 bestPos = float3(0.0f, 0.0f, 0.0f);
    uint rank = 0u;
    float sigmaMax = 0.0f;
    float sigmaMin = 0.0f;
    for (uint act = 0u; act < 27u; act += 1u) {
        uint sx = act % 3u;
        uint sy = (act / 3u) % 3u;
        uint sz = act / 9u;
        float3 cand = float3(
            (sx == 0u) ? mean.x : ((sx == 1u) ? -halfSize : halfSize),
            (sy == 0u) ? mean.y : ((sy == 1u) ? -halfSize : halfSize),
            (sz == 0u) ? mean.z : ((sz == 1u) ? -halfSize : halfSize)
        );
        float A[9] = {
            (sx == 0u) ? r0.x : 0.0f, (sy == 0u) ? r0.y : 0.0f, (sz == 0u) ? r0.z : 0.0f,
            0.0f,                     (sy == 0u) ? r1.y : 0.0f, (sz == 0u) ? r1.z : 0.0f,
            0.0f,                     0.0f,                     (sz == 0u) ? r2.z : 0.0f
        };
        float3 rhs = baseB - float3(dot(r0, cand), dot(r1, cand), dot(r2, cand));
        UniteFreeSol fs = qefSolveFree(A, rhs, relCutoff);
        if (act == 0u) {
            rank = fs.rank;
            sigmaMax = max(fs.sigma.x, max(fs.sigma.y, fs.sigma.z));
            sigmaMin = min(fs.sigma.x, min(fs.sigma.y, fs.sigma.z));
        }
        if (sx == 0u) cand.x += fs.delta.x;
        if (sy == 0u) cand.y += fs.delta.y;
        if (sz == 0u) cand.z += fs.delta.z;
        if (!qefIsFiniteF(cand.x) || !qefIsFiniteF(cand.y) || !qefIsFiniteF(cand.z) ||
            abs(cand.x) > halfSize || abs(cand.y) > halfSize || abs(cand.z) > halfSize) {
            continue;
        }
        float e0 = dot(r0, cand) - baseB.x;
        float e1 = dot(r1, cand) - baseB.y;
        float e2 = dot(r2, cand) - baseB.z;
        float err = e0 * e0 + e1 * e1 + e2 * e2 + r33 * r33;
        if (!qefIsFiniteF(err)) continue;
        float3 d = cand - mean;
        float dist = dot(d, d);
        bool take = !hasBest;
        if (!take) {
            float tie = absTie + eightEps * max(err, bestError);
            take = (err < bestError - tie) || (abs(err - bestError) <= tie && dist < bestDist);
        }
        if (take) {
            hasBest = true;
            bestError = err;
            bestDist = dist;
            bestPos = cand;
        }
        if (act == 0u && hasBest) break;
    }
    gQefOut[ob] = bestPos.x;
    gQefOut[ob + 1u] = bestPos.y;
    gQefOut[ob + 2u] = bestPos.z;
    gQefOut[ob + 3u] = bestError;
    gQefOut[ob + 4u] = sqrt(bestError / float(count));
    gQefOut[ob + 5u] = sigmaMax;
    gQefOut[ob + 6u] = sigmaMin;
    gQefOut[ob + 7u] = float(rank);
}

// Single-source Unite directional solid-field rasterizer (shared by Frame.exe DX12 Compute and PWA WebGPU).
// Compiled to DXIL (cs_6_6) via native/CMakeLists.txt and synced to #frame-unite-wgsl via tools/sync-slang-wgsl.mjs.

struct UniteRasterParams {
    uint4  dims;   // X, Y, Z, triangle count
    float4 origin; // world origin and inverse cell size
    uint4  mode;   // ray axis | (layers<<2) | (depth<<17), fixed-point scale, biased slab start, nesting level
};

struct UniteEvent {
    Atomic<int>  winding;
    Atomic<uint> sample;
    Atomic<uint> normal;
};

struct UniteRayRange {
    Atomic<int>  total;
    Atomic<uint> firstFromEnd;
    Atomic<uint> lastPlusOne;
};

// Tasks buffer layout (uint32 array):
//   [0]=groupsX, [1]=groupsY, [2]=groupsZ, [3]=count, [4]=next, [5+slot]=triangleId
[[vk::binding(0, 0)]] StructuredBuffer<float>              gTriangles   : register(t0);
[[vk::binding(1, 0)]] RWStructuredBuffer<UniteEvent>       gEvents      : register(u0);
[[vk::binding(2, 0)]] RWStructuredBuffer<uint>             gState       : register(u1);
[[vk::binding(3, 0)]] RWStructuredBuffer<Atomic<uint>>     gTasks       : register(u2);
[[vk::binding(4, 0)]] RWStructuredBuffer<uint>             gPacked      : register(u3);
[[vk::binding(5, 0)]] ConstantBuffer<UniteRasterParams>    gP           : register(b0);
[[vk::binding(6, 0)]] RWStructuredBuffer<uint>             gHermiteOut  : register(u4);
[[vk::binding(7, 0)]] RWStructuredBuffer<Atomic<uint>>     gHermiteHead : register(u5);
[[vk::binding(8, 0)]] RWStructuredBuffer<UniteRayRange>    gRayRanges   : register(u6);

struct UniteProj {
    int2   a;
    int2   b;
    int2   c;
    float3 depth;
    int    area;
    int    delta;
    uint   normal;
    uint   oct24;
    int2   lower;
    int2   upper;
};

uint uniteEncodeOct24(float3 n) {
    float l1 = abs(n.x) + abs(n.y) + abs(n.z);
    if (l1 <= 1e-30f) return 0u;
    float3 v = n / l1;
    if (v.z < 0.0f) {
        float sx = (v.x >= 0.0f) ? 1.0f : -1.0f;
        float sy = (v.y >= 0.0f) ? 1.0f : -1.0f;
        v = float3((1.0f - abs(v.y)) * sx, (1.0f - abs(v.x)) * sy, v.z);
    }
    uint ux = uint(clamp(round((v.x * 0.5f + 0.5f) * 4095.0f), 0.0f, 4095.0f));
    uint uy = uint(clamp(round((v.y * 0.5f + 0.5f) * 4095.0f), 0.0f, 4095.0f));
    return ux | (uy << 12u);
}

float3 uniteLoadPoint(uint i) {
    return (float3(gTriangles[i], gTriangles[i + 1u], gTriangles[i + 2u]) - gP.origin.xyz) * gP.origin.w;
}

int uniteTurn(int2 a, int2 b, int2 q) {
    int2 d = b - a;
    int2 t = q - a;
    return d.x * t.y - d.y * t.x;
}

uint uniteDimAxis(uint axis) {
    return (axis == 0u) ? gP.dims.x : ((axis == 1u) ? gP.dims.y : gP.dims.z);
}

float uniteVecAxis(float3 v, uint axis) {
    return (axis == 0u) ? v.x : ((axis == 1u) ? v.y : v.z);
}

UniteProj uniteProject(uint i) {
    uint axis = gP.mode.x & 3u;
    uint u = (axis + 1u) % 3u;
    uint v = (axis + 2u) % 3u;
    float3 a = uniteLoadPoint(9u * i);
    float3 b = uniteLoadPoint(9u * i + 3u);
    float3 c = uniteLoadPoint(9u * i + 6u);
    float3 n = cross(b - a, c - a);
    float fp = float(gP.mode.y);
    UniteProj t;
    t.a = int2(round(float2(uniteVecAxis(a, u), uniteVecAxis(a, v)) * fp));
    t.b = int2(round(float2(uniteVecAxis(b, u), uniteVecAxis(b, v)) * fp));
    t.c = int2(round(float2(uniteVecAxis(c, u), uniteVecAxis(c, v)) * fp));
    int zShift = (int(gP.mode.z) - 6) * int(gP.mode.y);
    int2 shift = int2((u == 2u) ? zShift : 0, (v == 2u) ? zShift : 0);
    t.a -= shift;
    t.b -= shift;
    t.c -= shift;
    t.depth = float3(uniteVecAxis(a, axis), uniteVecAxis(b, axis), uniteVecAxis(c, axis));
    t.area = uniteTurn(t.a, t.b, t.c);
    t.delta = (t.area > 0) ? -1 : 1;
    if (t.area < 0) {
        int2 tmp = t.b;
        t.b = t.c;
        t.c = tmp;
        t.depth = float3(t.depth.x, t.depth.z, t.depth.y);
        t.area = -t.area;
    }
    float nLen = length(n);
    t.normal = uint(round(clamp(abs(uniteVecAxis(n, axis)) / max(nLen, 1e-30f), 0.0f, 1.0f) * 255.0f));
    float3 outN = ((gP.mode.w & 1u) != 0u) ? -n : n;
    t.oct24 = (nLen > 1e-30f) ? uniteEncodeOct24(outN / nLen) : 0u;
    int sc = int(gP.mode.y);
    int2 hi = max(t.a, max(t.b, t.c));
    int2 lo = min(t.a, min(t.b, t.c));
    t.lower = max(int2(0, 0), (lo + sc - 1) / sc);
    int2 hiDiv = int2((hi.x >= 0) ? (hi.x / sc) : ((hi.x - sc + 1) / sc),
                      (hi.y >= 0) ? (hi.y / sc) : ((hi.y - sc + 1) / sc));
    t.upper = min(int2(int(uniteDimAxis(u)) - 1, int(uniteDimAxis(v)) - 1), hiDiv);
    return t;
}

bool uniteCovers(int w, int2 a, int2 b) {
    return w > 0 || (w == 0 && (b.y > a.y || (b.y == a.y && b.x < a.x)));
}

uint uniteStride(uint axis) {
    return (axis == 0u) ? 1u : ((axis == 2u) ? (gP.dims.x * gP.dims.y) : gP.dims.x);
}

void uniteDeposit(UniteProj t, int2 uv) {
    int2 q = uv * int(gP.mode.y);
    int w0 = uniteTurn(t.b, t.c, q);
    int w1 = uniteTurn(t.c, t.a, q);
    int w2 = uniteTurn(t.a, t.b, q);
    if (!(uniteCovers(w0, t.b, t.c) && uniteCovers(w1, t.c, t.a) && uniteCovers(w2, t.a, t.b))) return;
    float hit = dot(float3(float(w0), float(w1), float(w2)) / float(t.area), t.depth);
    uint axis = gP.mode.x & 3u;
    uint u = (axis + 1u) % 3u;
    uint v = (axis + 2u) % 3u;
    int globalEnd = int(ceil(hit));
    int localEnd = globalEnd - ((axis == 2u) ? (int(gP.mode.z) - 6) : 0);
    int end = clamp(localEnd, 0, int(uniteDimAxis(axis)) - 1);
    uint id = uint(uv.x) * uniteStride(u) + uint(uv.y) * uniteStride(v) + uint(end) * uniteStride(axis);
    float frac = clamp(hit - float(globalEnd - 1), 0.0f, 1.0f);
    uint col = uint(uv.x) + uniteDimAxis(u) * uint(uv.y);
    gRayRanges[col].total.add(t.delta);
    gRayRanges[col].firstFromEnd.max(uniteDimAxis(axis) - uint(end));
    gRayRanges[col].lastPlusOne.max(uint(end) + 1u);
    gEvents[id].winding.add(t.delta);
    // Highest normal weight gives the least grazing hit. The second key makes ties deterministic.
    if (end == localEnd) {
        gEvents[id].sample.max((t.normal << 24u) | ((1u + uint(round(frac * 65534.0f))) << 8u));
        gEvents[id].normal.max((max(t.normal, 1u) << 24u) | t.oct24);
    }
}

uint uniteLinear(uint3 g) {
    return g.x + g.y * 4194240u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void small(uint3 g : SV_DispatchThreadID) {
    uint i = uniteLinear(g);
    if (i >= gP.dims.w) return;
    UniteProj t = uniteProject(i);
    if (t.area == 0 || t.upper.x < t.lower.x || t.upper.y < t.lower.y) return;
    int2 size = t.upper - t.lower + int2(1, 1);
    if (size.x * size.y > 196) {
        uint slot = gTasks[3].add(1u);
        gTasks[5u + slot].store(i);
        if (slot < 256u) {
            gTasks[0].max(slot + 1u);
        }
        return;
    }
    for (int y = t.lower.y; y <= t.upper.y; y += 1) {
        for (int x = t.lower.x; x <= t.upper.x; x += 1) {
            uniteDeposit(t, int2(x, y));
        }
    }
}

groupshared uint sNextTask;

uint uniteWgUniformLoad(__ref uint v) {
    __target_switch {
    case wgsl:
        __intrinsic_asm "workgroupUniformLoad(&$0)";
    default:
        GroupMemoryBarrierWithGroupSync();
        return v;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void large(uint lane : SV_GroupIndex) {
    for (;;) {
        if (lane == 0u) {
            uint next = gTasks[4].add(1u);
            uint cnt = gTasks[3].load();
            sNextTask = (next < cnt) ? next : 0xffffffffu;
        }
        uint j = uniteWgUniformLoad(sNextTask);
        if (j == 0xffffffffu) break;
        UniteProj t = uniteProject(gTasks[5u + j].load());
        int2 offset = int2(int(lane % 8u), int(lane / 8u));
        for (int y = t.lower.y + offset.y; y <= t.upper.y; y += 8) {
            for (int x = t.lower.x + offset.x; x <= t.upper.x; x += 8) {
                uniteDeposit(t, int2(x, y));
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
}

uint uniteVotes(int w, int total) {
    return uint(w != 0) + uint((w - total) != 0);
}

uint uniteProximity(uint sample, bool right) {
    if (sample == 0u) return 0u;
    float f = float(((sample >> 8u) & 65535u) - 1u) / 65534.0f;
    float dist = (right ? (1.0f - f) : f) * float(sample >> 24u) / 255.0f;
    return uint(round((1.0f - dist) * 4094.0f));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void scan(uint3 g : SV_DispatchThreadID) {
    uint axis = gP.mode.x & 3u;
    uint u = (axis + 1u) % 3u;
    uint v = (axis + 2u) % 3u;
    uint slabLayers = (gP.mode.x >> 2u) & 32767u;
    uint slabDepth = gP.mode.x >> 17u;
    int zBase = int(gP.mode.z) - 6;
    uint du = uniteDimAxis(u);
    uint dv = uniteDimAxis(v);
    uint col = uniteLinear(g);
    if (col >= du * dv) return;
    uint cu = (axis == 1u) ? (col / dv) : (col % du);
    uint cv = (axis == 1u) ? (col % dv) : (col / du);
    uint ray = cu + cv * du;
    uint last = gRayRanges[ray].lastPlusOne.load();
    if (last == 0u) return;
    uint base = cu * uniteStride(u) + cv * uniteStride(v);
    uint step = uniteStride(axis);
    uint n = uniteDimAxis(axis);
    int total = gRayRanges[ray].total.load();
    // Closed rays contribute only between their crossings and the left proximity sample.
    // Open rays keep both directional winding votes outside the crossing interval.
    uint first = n - gRayRanges[ray].firstFromEnd.load();
    uint start = (total == 0) ? (max(first, 1u) - 1u) : 0u;
    uint stop = (total == 0) ? last : n;
    int w = 0;
    int cur = gEvents[base + start * step].winding.load();
    for (uint j = start; j < stop; j += 1u) {
        uint id = base + j * step;
        int old = w;
        w += cur;
        uint score = uniteVotes(w, total);
        uint near = 0u;
        if (uniteVotes(old, total) != score) {
            uint samp = gEvents[id].sample.load();
            near = uniteProximity(samp, true);
            uint norm = gEvents[id].normal.load();
            if (j >= 1u && samp != 0u && norm != 0u) {
                uint zLocal = (axis == 2u) ? (j - 1u) : ((axis == 1u) ? cu : cv);
                bool owned = (zLocal >= 2u) &&
                    ((axis != 2u && zLocal < 2u + slabLayers) || (axis == 2u && zLocal < 2u + slabDepth));
                if (owned) {
                    uint gx = (axis == 0u) ? (j - 1u) : ((axis == 1u) ? cv : cu);
                    uint gy = (axis == 0u) ? cu : ((axis == 2u) ? cv : (j - 1u));
                    uint gz = uint(zBase + int(zLocal));
                    uint slot = gHermiteHead[0].add(1u);
                    if (slot < gHermiteHead[1].load()) {
                        uint o = slot * 3u;
                        gHermiteOut[o] = gx | (gy << 15u) | (axis << 30u);
                        gHermiteOut[o + 1u] = ((samp >> 8u) & 65535u) | (gz << 16u);
                        gHermiteOut[o + 2u] = norm;
                    }
                }
            }
        }
        if (j + 1u < n) {
            cur = gEvents[id + step].winding.load();
            if (uniteVotes(w + cur, total) != score) {
                near = max(near, uniteProximity(gEvents[id + step].sample.load(), false));
            }
        }
        uint prev = gState[id];
        gState[id] = ((prev & 0xffff0000u) + (score << 16u)) | max(prev & 65535u, near);
    }
}

uint uniteFieldVal(uint i, uint n) {
    if (i >= n) return 0u;
    uint val = gState[i];
    int magnitude = 4095 - int(val & 65535u);
    int s = ((val >> 16u) >= 4u) ? magnitude : -magnitude;
    return uint(s) & 65535u;
}

int uniteSigned16(uint value) {
    return asint(value << 16u) >> 16;
}

uint uniteCombine(uint old, uint value) {
    int a = uniteSigned16(old);
    int b = uniteSigned16(value);
    int c = ((gP.mode.w & 1u) != 0u) ? min(a, -b) : max(a, b);
    return uint(c) & 65535u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void pack(uint3 g : SV_DispatchThreadID) {
    uint j = 2u * uniteLinear(g);
    uint n = gP.dims.x * gP.dims.y * gP.dims.z;
    if (j < n) {
        uint a = uniteFieldVal(j, n);
        uint b = uniteFieldVal(j + 1u, n);
        if (gP.mode.w != 0u) {
            uint old = gPacked[j / 2u];
            a = uniteCombine(old, a);
            b = uniteCombine(old >> 16u, b);
        }
        gPacked[j / 2u] = a | (b << 16u);
    }
}

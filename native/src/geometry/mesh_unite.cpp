#include "geometry/mesh_unite.hpp"

#include "geometry/unite_kernel.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <vector>

namespace frame::cad {

namespace {

constexpr f64 kMetersToMm = 1000.0;
constexpr f64 kMmToMeters = 0.001;
constexpr f64 kOriginJitter[3] = {2.37109375, 2.5234375, 2.69921875};

template <typename Fn>
void runParallel(JobSystem* jobs, u32 count, u32 grain, Fn&& fn) {
    if (count == 0u) return;
    JobSystem& pool = jobs ? *jobs : JobSystem::shared();
    if (count >= grain * 2u && pool.threadCount() > 1u) {
        pool.parallelFor(count, grain, std::forward<Fn>(fn));
    } else {
        fn(0u, count);
    }
}

// Round-to-nearest-even matching WGSL round().
inline f32 roundEvenF(f32 x) {
    return std::nearbyintf(x);
}

inline f32 smoothstepF(f32 edge0, f32 edge1, f32 x) {
    const f32 t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline u32 encodeOct24(f32 nx, f32 ny, f32 nz) {
    const f32 l1 = std::fabs(nx) + std::fabs(ny) + std::fabs(nz);
    if (l1 <= 1.0e-30f) return 0u;
    f32 vx = nx / l1, vy = ny / l1, vz = nz / l1;
    if (vz < 0.0f) {
        const f32 sx = vx >= 0.0f ? 1.0f : -1.0f;
        const f32 sy = vy >= 0.0f ? 1.0f : -1.0f;
        const f32 tvx = (1.0f - std::fabs(vy)) * sx;
        const f32 tvy = (1.0f - std::fabs(vx)) * sy;
        vx = tvx;
        vy = tvy;
    }
    const u32 ux = static_cast<u32>(std::clamp(roundEvenF((vx * 0.5f + 0.5f) * 4095.0f), 0.0f, 4095.0f));
    const u32 uy = static_cast<u32>(std::clamp(roundEvenF((vy * 0.5f + 0.5f) * 4095.0f), 0.0f, 4095.0f));
    return ux | (uy << 12u);
}

// =============================================================================
// Stage 2: Exact port of frame-unite-wgsl (small/large/scan/pack) with L2 tiles
// =============================================================================

struct RasterEvent {
    i32 winding = 0;
    u32 sample  = 0u;
    u32 normal  = 0u;
};

struct RayRange {
    i32 total        = 0;
    u32 firstFromEnd = 0u;
    u32 lastPlusOne  = 0u;
};

struct ProjTri {
    i32 ax, ay, bx, by, cx, cy;
    f32 dz0, dz1, dz2;
    i64 area;
    i32 delta;
    u32 normalW;
    u32 oct24;
    i32 loX, loY, hiX, hiY;
};

inline i64 turn2D(i32 ax, i32 ay, i32 bx, i32 by, i32 qx, i32 qy) {
    return static_cast<i64>(bx - ax) * static_cast<i64>(qy - ay) -
           static_cast<i64>(by - ay) * static_cast<i64>(qx - ax);
}

inline bool covers2D(i64 w, i32 ax, i32 ay, i32 bx, i32 by) {
    return w > 0 || (w == 0 && (by > ay || (by == ay && bx < ax)));
}

inline u32 votesRay(i32 w, i32 total) {
    return static_cast<u32>(w != 0) + static_cast<u32>(w - total != 0);
}

inline u32 proximityRay(u32 sample, bool right) {
    if (sample == 0u) return 0u;
    const f32 f = static_cast<f32>(((sample >> 8u) & 65535u) - 1u) / 65534.0f;
    const f32 dist = (right ? (1.0f - f) : f) * static_cast<f32>(sample >> 24u) / 255.0f;
    return static_cast<u32>(roundEvenF((1.0f - dist) * 4094.0f));
}

using LevelRange = UniteLevelRange;

void rasterizeVolume(unite_kernel::Volume* volume,
                     const std::vector<f32>& triangles,
                     const std::vector<LevelRange>& ranges,
                     const f32 origin[3],
                     f32 inv,
                     const int dims[3],
                     int fp,
                     JobSystem* jobs) {
    const u32 nx = static_cast<u32>(dims[0]);
    const u32 ny = static_cast<u32>(dims[1]);
    const u32 nz = static_cast<u32>(dims[2]);
    const u32 plane = nx * ny;
    constexpr u32 kHalo = 2u;
    constexpr u32 kExtra = 2u * kHalo + 1u;

    // Choose bounded Z-slab depth matching PWA's multi-slab layout.
    const u64 slabBudgetCells = (108ull * 1024ull * 1024ull) / 12ull;
    const u32 budgetDepth = static_cast<u32>(std::max<i64>(
        1, static_cast<i64>(slabBudgetCells / std::max<u64>(plane, 1ull)) - static_cast<i64>(kExtra)));
    const u32 maxDepth = std::min<u32>(
        nz > 1u ? (nz - 1u) : 1u,
        budgetDepth >= 8u ? (8u * (budgetDepth / 8u)) : budgetDepth);

    const size_t maxCap = static_cast<size_t>(plane) * static_cast<size_t>(maxDepth + kExtra);
    std::vector<u32> state(maxCap);
    std::vector<int16_t> packed(maxCap);
    std::vector<ProjTri> proj;

    constexpr int kTile = 8;

    for (u32 first = 0u; first + 1u < nz; first += maxDepth) {
        const u32 depth = std::min<u32>(maxDepth, (nz - 1u) - first);
        const u32 localZ = depth + kExtra;
        const u32 layers = (first + depth == nz - 1u) ? (depth + 1u) : depth;
        const size_t nCells = static_cast<size_t>(plane) * static_cast<size_t>(localZ);
        const i32 zBase = static_cast<i32>(first) - static_cast<i32>(kHalo);
        const u32 slabDims[3] = {nx, ny, localZ};
        const u32 axisStrides[3] = {1u, nx, plane};

        for (const auto& range : ranges) {
            if (range.count == 0u) continue;
            std::fill_n(state.data(), nCells, 0u);

            for (u32 axis = 0u; axis < 3u; ++axis) {
                const u32 u = (axis + 1u) % 3u;
                const u32 v = (axis + 2u) % 3u;
                const u32 du = slabDims[u];
                const u32 dv = slabDims[v];
                const u32 da = slabDims[axis];
                const u32 sU = axisStrides[u];
                const u32 sV = axisStrides[v];
                const u32 sA = axisStrides[axis];
                const f32 fpF = static_cast<f32>(fp);
                const i32 zShift = zBase * fp;
                const i32 shiftU = (u == 2u) ? zShift : 0;
                const i32 shiftV = (v == 2u) ? zShift : 0;
                const bool oddLevel = (range.level & 1u) != 0u;

                proj.clear();
                proj.reserve(range.count);
                for (u32 ti = 0u; ti < range.count; ++ti) {
                    const size_t base = static_cast<size_t>(range.first + ti) * 9u;
                    const f32 a[3] = {
                        (triangles[base + 0u] - origin[0]) * inv,
                        (triangles[base + 1u] - origin[1]) * inv,
                        (triangles[base + 2u] - origin[2]) * inv,
                    };
                    const f32 b[3] = {
                        (triangles[base + 3u] - origin[0]) * inv,
                        (triangles[base + 4u] - origin[1]) * inv,
                        (triangles[base + 5u] - origin[2]) * inv,
                    };
                    const f32 c[3] = {
                        (triangles[base + 6u] - origin[0]) * inv,
                        (triangles[base + 7u] - origin[1]) * inv,
                        (triangles[base + 8u] - origin[2]) * inv,
                    };
                    const f32 abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
                    const f32 acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
                    const f32 n[3] = {
                        aby * acz - abz * acy,
                        abz * acx - abx * acz,
                        abx * acy - aby * acx,
                    };

                    ProjTri t{};
                    t.ax = static_cast<i32>(roundEvenF(a[u] * fpF)) - shiftU;
                    t.ay = static_cast<i32>(roundEvenF(a[v] * fpF)) - shiftV;
                    t.bx = static_cast<i32>(roundEvenF(b[u] * fpF)) - shiftU;
                    t.by = static_cast<i32>(roundEvenF(b[v] * fpF)) - shiftV;
                    t.cx = static_cast<i32>(roundEvenF(c[u] * fpF)) - shiftU;
                    t.cy = static_cast<i32>(roundEvenF(c[v] * fpF)) - shiftV;
                    t.dz0 = a[axis];
                    t.dz1 = b[axis];
                    t.dz2 = c[axis];
                    t.area = turn2D(t.ax, t.ay, t.bx, t.by, t.cx, t.cy);
                    if (t.area == 0) continue;
                    t.delta = t.area > 0 ? -1 : 1;
                    if (t.area < 0) {
                        std::swap(t.bx, t.cx);
                        std::swap(t.by, t.cy);
                        std::swap(t.dz1, t.dz2);
                        t.area = -t.area;
                    }
                    const i32 minX = std::min({t.ax, t.bx, t.cx});
                    const i32 minY = std::min({t.ay, t.by, t.cy});
                    const i32 maxX = std::max({t.ax, t.bx, t.cx});
                    const i32 maxY = std::max({t.ay, t.by, t.cy});
                    t.loX = std::max<i32>(0, (minX + fp - 1) / fp);
                    t.loY = std::max<i32>(0, (minY + fp - 1) / fp);
                    t.hiX = std::min<i32>(static_cast<i32>(du) - 1, maxX >= 0 ? (maxX / fp) : ((maxX - fp + 1) / fp));
                    t.hiY = std::min<i32>(static_cast<i32>(dv) - 1, maxY >= 0 ? (maxY / fp) : ((maxY - fp + 1) / fp));
                    if (t.hiX < t.loX || t.hiY < t.loY) continue;

                    const f32 nLen = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                    t.normalW = static_cast<u32>(roundEvenF(
                        std::clamp(std::fabs(n[axis]) / std::max(nLen, 1.0e-30f), 0.0f, 1.0f) * 255.0f));
                    if (nLen > 1.0e-30f) {
                        const f32 sgn = oddLevel ? -1.0f : 1.0f;
                        t.oct24 = encodeOct24((sgn * n[0]) / nLen, (sgn * n[1]) / nLen, (sgn * n[2]) / nLen);
                    } else {
                        t.oct24 = 0u;
                    }
                    proj.push_back(t);
                }

                if (proj.empty()) continue;

                // Bin projected triangles into 8x8 tiles in (u, v) so every thread runs
                // lock-free in L2 cache and empty tiles are skipped in O(1).
                const u32 ntu = (du + kTile - 1u) / kTile;
                const u32 ntv = (dv + kTile - 1u) / kTile;
                const u32 nTiles = ntu * ntv;
                std::vector<u32> tileOffsets(static_cast<size_t>(nTiles) + 1u, 0u);
                for (const auto& t : proj) {
                    const u32 tx0 = static_cast<u32>(t.loX) / kTile;
                    const u32 tx1 = static_cast<u32>(t.hiX) / kTile;
                    const u32 ty0 = static_cast<u32>(t.loY) / kTile;
                    const u32 ty1 = static_cast<u32>(t.hiY) / kTile;
                    for (u32 ty = ty0; ty <= ty1; ++ty) {
                        const u32 rowOff = ty * ntu;
                        for (u32 tx = tx0; tx <= tx1; ++tx) ++tileOffsets[rowOff + tx + 1u];
                    }
                }
                for (u32 i = 0u; i < nTiles; ++i) tileOffsets[i + 1u] += tileOffsets[i];
                std::vector<u32> tileTris(tileOffsets[nTiles]);
                std::vector<u32> tileCursor = tileOffsets;
                for (u32 pi = 0u; pi < static_cast<u32>(proj.size()); ++pi) {
                    const auto& t = proj[pi];
                    const u32 tx0 = static_cast<u32>(t.loX) / kTile;
                    const u32 tx1 = static_cast<u32>(t.hiX) / kTile;
                    const u32 ty0 = static_cast<u32>(t.loY) / kTile;
                    const u32 ty1 = static_cast<u32>(t.hiY) / kTile;
                    for (u32 ty = ty0; ty <= ty1; ++ty) {
                        const u32 rowOff = ty * ntu;
                        for (u32 tx = tx0; tx <= tx1; ++tx) tileTris[tileCursor[rowOff + tx]++] = pi;
                    }
                }

                std::vector<u32> activeTiles;
                activeTiles.reserve(nTiles);
                for (u32 tileId = 0u; tileId < nTiles; ++tileId) {
                    if (tileOffsets[tileId + 1u] > tileOffsets[tileId]) activeTiles.push_back(tileId);
                }

                std::vector<std::vector<u32>> tileHermite(activeTiles.size());
                runParallel(jobs, static_cast<u32>(activeTiles.size()), 4u, [&](u32 bIdx, u32 eIdx) {
                    std::vector<RasterEvent> localEvents;
                    std::vector<RayRange> localRanges;
                    for (u32 ati = bIdx; ati < eIdx; ++ati) {
                        const u32 tileId = activeTiles[ati];
                        const u32 tx = tileId % ntu;
                        const u32 ty = tileId / ntu;
                        const i32 u0 = static_cast<i32>(tx * kTile);
                        const i32 v0 = static_cast<i32>(ty * kTile);
                        const i32 u1 = std::min<i32>(static_cast<i32>(du), u0 + kTile);
                        const i32 v1 = std::min<i32>(static_cast<i32>(dv), v0 + kTile);
                        const u32 tw = static_cast<u32>(u1 - u0);
                        const u32 th = static_cast<u32>(v1 - v0);
                        const u32 nRays = tw * th;

                        localRanges.assign(nRays, RayRange{});
                        localEvents.assign(static_cast<size_t>(nRays) * da, RasterEvent{});

                        const u32 tBeg = tileOffsets[tileId];
                        const u32 tEnd = tileOffsets[tileId + 1u];
                        for (u32 ti = tBeg; ti < tEnd; ++ti) {
                            const ProjTri& t = proj[tileTris[ti]];
                            const i32 rx0 = std::max(t.loX, u0);
                            const i32 rx1 = std::min(t.hiX, u1 - 1);
                            const i32 ry0 = std::max(t.loY, v0);
                            const i32 ry1 = std::min(t.hiY, v1 - 1);
                            const f32 areaF = static_cast<f32>(t.area);
                            const u32 normPacked = (std::max(t.normalW, 1u) << 24u) | t.oct24;
                            for (i32 y = ry0; y <= ry1; ++y) {
                                const i32 qy = y * fp;
                                const u32 lv = static_cast<u32>(y - v0);
                                for (i32 x = rx0; x <= rx1; ++x) {
                                    const i32 qx = x * fp;
                                    const i64 w0 = turn2D(t.bx, t.by, t.cx, t.cy, qx, qy);
                                    if (!covers2D(w0, t.bx, t.by, t.cx, t.cy)) continue;
                                    const i64 w1 = turn2D(t.cx, t.cy, t.ax, t.ay, qx, qy);
                                    if (!covers2D(w1, t.cx, t.cy, t.ax, t.ay)) continue;
                                    const i64 w2 = turn2D(t.ax, t.ay, t.bx, t.by, qx, qy);
                                    if (!covers2D(w2, t.ax, t.ay, t.bx, t.by)) continue;

                                    const f32 hit = (static_cast<f32>(w0) / areaF) * t.dz0 +
                                                    (static_cast<f32>(w1) / areaF) * t.dz1 +
                                                    (static_cast<f32>(w2) / areaF) * t.dz2;
                                    const i32 globalEnd = static_cast<i32>(std::ceil(hit));
                                    const i32 localEnd = globalEnd - ((axis == 2u) ? zBase : 0);
                                    const i32 end = std::clamp<i32>(localEnd, 0, static_cast<i32>(da) - 1);
                                    const f32 frac = std::clamp(hit - static_cast<f32>(globalEnd - 1), 0.0f, 1.0f);

                                    const u32 lu = static_cast<u32>(x - u0);
                                    const u32 rayIdx = lu + tw * lv;
                                    RayRange& rr = localRanges[rayIdx];
                                    rr.total += t.delta;
                                    rr.firstFromEnd = std::max(rr.firstFromEnd, da - static_cast<u32>(end));
                                    rr.lastPlusOne = std::max(rr.lastPlusOne, static_cast<u32>(end) + 1u);

                                    RasterEvent& ev = localEvents[static_cast<size_t>(rayIdx) * da + static_cast<u32>(end)];
                                    ev.winding += t.delta;
                                    if (end == localEnd) {
                                        const u32 sWord = (t.normalW << 24u) |
                                            ((1u + static_cast<u32>(roundEvenF(frac * 65534.0f))) << 8u);
                                        if (sWord > ev.sample) ev.sample = sWord;
                                        if (normPacked > ev.normal) ev.normal = normPacked;
                                    }
                                }
                            }
                        }

                        // Scan rays in this tile and emit owned Hermite crossings + update disjoint state[] entries.
                        auto& hOut = tileHermite[ati];
                        for (u32 lv = 0u; lv < th; ++lv) {
                            const u32 cv = static_cast<u32>(v0) + lv;
                            for (u32 lu = 0u; lu < tw; ++lu) {
                                const u32 rayIdx = lu + tw * lv;
                                const RayRange& rr = localRanges[rayIdx];
                                if (rr.lastPlusOne == 0u) continue;
                                const u32 cu = static_cast<u32>(u0) + lu;
                                const u32 stateBase = cu * sU + cv * sV;
                                const RasterEvent* evRay = localEvents.data() + static_cast<size_t>(rayIdx) * da;

                                const i32 total = rr.total;
                                const u32 firstIdx = da - rr.firstFromEnd;
                                const u32 start = (total == 0) ? (std::max(firstIdx, 1u) - 1u) : 0u;
                                const u32 stop = (total == 0) ? rr.lastPlusOne : da;
                                i32 w = 0;
                                i32 cur = evRay[start].winding;
                                for (u32 j = start; j < stop; ++j) {
                                    const i32 old = w;
                                    w += cur;
                                    const u32 score = votesRay(w, total);
                                    u32 nearV = 0u;
                                    if (votesRay(old, total) != score) {
                                        const u32 samp = evRay[j].sample;
                                        nearV = proximityRay(samp, true);
                                        const u32 norm = evRay[j].normal;
                                        if (j >= 1u && samp != 0u && norm != 0u) {
                                            const u32 zLocal = (axis == 2u) ? (j - 1u) : ((axis == 1u) ? cu : cv);
                                            const bool owned = (zLocal >= kHalo) &&
                                                ((axis != 2u && zLocal < kHalo + layers) ||
                                                 (axis == 2u && zLocal < kHalo + depth));
                                            if (owned) {
                                                const u32 gx = (axis == 0u) ? (j - 1u) : ((axis == 1u) ? cv : cu);
                                                const u32 gy = (axis == 0u) ? cu : ((axis == 2u) ? cv : (j - 1u));
                                                const u32 gz = static_cast<u32>(zBase + static_cast<i32>(zLocal));
                                                hOut.push_back(gx | (gy << 15u) | (axis << 30u));
                                                hOut.push_back(((samp >> 8u) & 65535u) | (gz << 16u));
                                                hOut.push_back(norm);
                                            }
                                        }
                                    }
                                    if (j + 1u < da) {
                                        cur = evRay[j + 1u].winding;
                                        if (votesRay(w + cur, total) != score) {
                                            nearV = std::max(nearV, proximityRay(evRay[j + 1u].sample, false));
                                        }
                                    }
                                    const size_t sid = static_cast<size_t>(stateBase) + static_cast<size_t>(j) * sA;
                                    const u32 prev = state[sid];
                                    state[sid] = ((prev & 0xFFFF0000u) + (score << 16u)) | std::max(prev & 65535u, nearV);
                                }
                            }
                        }
                    }
                });

                for (const auto& hVec : tileHermite) {
                    if (!hVec.empty()) {
                        unite_kernel::volume_ingest_hermite(volume, hVec.data(), static_cast<u32>(hVec.size()), 0);
                    }
                }
            }

            // Pack state into int16_t signed field and combine nesting levels.
            const bool combinePrev = range.level != 0u;
            const bool isCavity = (range.level & 1u) != 0u;
            runParallel(jobs, localZ, 4u, [&](u32 zb, u32 ze) {
                for (u32 z = zb; z < ze; ++z) {
                    const size_t rowStart = static_cast<size_t>(z) * plane;
                    const size_t rowEnd = rowStart + plane;
                    for (size_t i = rowStart; i < rowEnd; ++i) {
                        const u32 st = state[i];
                        const i32 mag = 4095 - static_cast<i32>(st & 65535u);
                        const i32 val = ((st >> 16u) >= 4u) ? mag : -mag;
                        if (combinePrev) {
                            const i32 old = static_cast<i32>(packed[i]);
                            packed[i] = static_cast<int16_t>(isCavity ? std::min(old, -val) : std::max(old, val));
                        } else {
                            packed[i] = static_cast<int16_t>(val);
                        }
                    }
                }
            });
        }

        unite_kernel::volume_slab(volume, packed.data() + static_cast<size_t>(kHalo) * plane,
                                  static_cast<int>(first), static_cast<int>(layers));
    }
}

// =============================================================================
// Stage 3: Exact port of frame-unite-filter (Eikonal + slit-protected blur)
// =============================================================================

inline f32 eikonal3(f32 vx, f32 vy, f32 vz) {
    const f32 l = std::min({vx, vy, vz});
    const f32 h = std::max({vx, vy, vz});
    const f32 m = vx + vy + vz - l - h;
    const f32 lm = m - l;
    if (lm >= 1.0f) return l + 1.0f;
    const f32 v = 0.5f * (l + m + std::sqrt(std::max(0.0f, 2.0f - lm * lm)));
    if (v <= h) return v;
    const f32 mh = m - h;
    const f32 hl = h - l;
    return (l + m + h + std::sqrt(std::max(0.0f, 3.0f - lm * lm - mh * mh - hl * hl))) / 3.0f;
}

void smoothVolumeCPU(unite_kernel::Volume* volume, const int dims[3], f64 radiusCells, JobSystem* jobs) {
    const int step = unite_kernel::begin_filter(volume, radiusCells);
    if (radiusCells <= 0.0) return;

    const int working[3] = {
        (dims[0] + step - 1) / step,
        (dims[1] + step - 1) / step,
        (dims[2] + step - 1) / step,
    };
    const f64 support = std::min(8.0, radiusCells / static_cast<f64>(step));
    const int r = static_cast<int>(std::ceil(support));
    const int iterations = static_cast<int>(std::ceil(std::sqrt(3.0) * static_cast<f64>(r + 2))) + 1;
    const int pad = std::max(r + iterations + 2, static_cast<int>(std::ceil(2.0 * support)) + 4);
    constexpr int kWidth = 96;

    // Compact parabolic kernel integrated against linear sample basis (exact match to FrameUnite).
    std::vector<f64> wAcc(static_cast<size_t>(r) + 2u, 0.0);
    f64 wSum = 0.0;
    for (int j = 0; j < 48; ++j) {
        const f64 t = static_cast<f64>(2 * j + 1) / 48.0 - 1.0;
        const f64 at = std::abs(t * support);
        const int a = static_cast<int>(std::floor(at));
        const f64 d = at - static_cast<f64>(a);
        const f64 w = 1.0 - t * t;
        wSum += w;
        wAcc[static_cast<size_t>(a)] += w * (1.0 - d);
        if (d != 0.0) wAcc[static_cast<size_t>(a + 1)] += w * d;
    }
    std::vector<f32> weights(static_cast<size_t>(r) + 1u, 0.0f);
    for (int k = 0; k <= r; ++k) {
        weights[static_cast<size_t>(k)] = static_cast<f32>(wAcc[static_cast<size_t>(k)] / (wSum * (k ? 2.0 : 1.0)));
    }
    const f32 supportF = static_cast<f32>(support);
    const f32 farVal = static_cast<f32>(r + 2);
    const f32 stepF = static_cast<f32>(step);
    const i32 reach = static_cast<i32>(std::ceil(2.0 * static_cast<f64>(supportF))) + 2;

    std::vector<int16_t> tileSrc;
    std::vector<f32> bufA, bufB, bufC;
    std::vector<int16_t> tileOut;

    for (int tz = 0; tz < working[2]; tz += kWidth) {
        for (int ty = 0; ty < working[1]; ty += kWidth) {
            for (int tx = 0; tx < working[0]; tx += kWidth) {
                const int sz[3] = {
                    std::min(kWidth, 8 * ((working[0] - tx + 7) / 8)),
                    std::min(kWidth, 8 * ((working[1] - ty + 7) / 8)),
                    std::min(kWidth, 8 * ((working[2] - tz + 7) / 8)),
                };
                const int sh[3] = {sz[0] + 2 * pad, sz[1] + 2 * pad, sz[2] + 2 * pad};
                const size_t nPad = static_cast<size_t>(sh[0]) * static_cast<size_t>(sh[1]) * static_cast<size_t>(sh[2]);
                const size_t nOut = static_cast<size_t>(sz[0]) * static_cast<size_t>(sz[1]) * static_cast<size_t>(sz[2]);
                tileSrc.resize(nPad);
                if (!unite_kernel::filter_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], pad, tileSrc.data())) {
                    continue;
                }

                bufA.resize(nPad);
                bufB.resize(nPad);
                bufC.resize(nPad);
                tileOut.resize(nOut);

                const size_t sx = static_cast<size_t>(sh[0]);
                const size_t sy = static_cast<size_t>(sh[1]);
                const size_t szP = static_cast<size_t>(sh[2]);
                const size_t sPlane = sx * sy;
                const size_t strides[3] = {1u, sx, sPlane};

                // 1. Seed signed distance at boundary crossings.
                runParallel(jobs, static_cast<u32>(szP), 4u, [&](u32 zb, u32 ze) {
                    for (u32 z = zb; z < ze; ++z) {
                        for (size_t y = 0; y < sy; ++y) {
                            const size_t row = static_cast<size_t>(z) * sPlane + y * sx;
                            for (size_t x = 0; x < sx; ++x) {
                                const size_t q = row + x;
                                const i32 s = static_cast<i32>(tileSrc[q]);
                                f32 value = farVal;
                                if (x > 0 && x + 1 < sx && y > 0 && y + 1 < sy && z > 0 && z + 1 < szP) {
                                    f32 reciprocal = 0.0f;
                                    bool cut = false;
                                    for (int d = 0; d < 3; ++d) {
                                        const size_t st = strides[d];
                                        const i32 uVal = static_cast<i32>(tileSrc[q - st]);
                                        const i32 vVal = static_cast<i32>(tileSrc[q + st]);
                                        if ((uVal > 0) != (s > 0) || (vVal > 0) != (s > 0)) {
                                            cut = true;
                                            const i32 farV = std::max(
                                                (uVal > 0) != (s > 0) ? std::abs(uVal) : 0,
                                                (vVal > 0) != (s > 0) ? std::abs(vVal) : 0);
                                            const f32 invS = 1.0f + static_cast<f32>(farV) / static_cast<f32>(std::max(std::abs(s), 1));
                                            reciprocal += invS * invS;
                                        }
                                    }
                                    if (cut) {
                                        value = (stepF > 1.0f)
                                            ? (1.0f / std::sqrt(std::max(reciprocal, 1.0f)))
                                            : (static_cast<f32>(std::abs(s)) / 4095.0f);
                                    }
                                }
                                bufA[q] = (s > 0) ? value : -value;
                            }
                        }
                    }
                });

                // 2. Iterative Eikonal extension.
                f32* cur = bufA.data();
                f32* nxt = bufB.data();
                for (int it = 0; it < iterations; ++it) {
                    runParallel(jobs, static_cast<u32>(szP), 4u, [&](u32 zb, u32 ze) {
                        for (u32 z = zb; z < ze; ++z) {
                            const bool zEdge = (z == 0u || z + 1u >= szP);
                            for (size_t y = 0; y < sy; ++y) {
                                const bool yEdge = zEdge || (y == 0 || y + 1 >= sy);
                                const size_t row = static_cast<size_t>(z) * sPlane + y * sx;
                                for (size_t x = 0; x < sx; ++x) {
                                    const size_t q = row + x;
                                    const f32 orig = cur[q];
                                    const f32 d = std::fabs(orig);
                                    if (d <= 1.0f || yEdge || x == 0 || x + 1 >= sx) {
                                        nxt[q] = orig;
                                        continue;
                                    }
                                    const f32 nxMin = std::min(std::fabs(cur[q - 1]), std::fabs(cur[q + 1]));
                                    const f32 nyMin = std::min(std::fabs(cur[q - sx]), std::fabs(cur[q + sx]));
                                    const f32 nzMin = std::min(std::fabs(cur[q - sPlane]), std::fabs(cur[q + sPlane]));
                                    if (std::min({nxMin, nyMin, nzMin}) + 0.55f >= d) {
                                        nxt[q] = orig;
                                        continue;
                                    }
                                    const f32 e = std::min(d, eikonal3(nxMin, nyMin, nzMin));
                                    nxt[q] = (orig > 0.0f) ? e : -e;
                                }
                            }
                        }
                    });
                    std::swap(cur, nxt);
                }

                // 3. Separable parabolic blur X -> nxt, Y -> bufC, Z + slit protection -> tileOut.
                const f32* dist = cur;
                f32* bxBuf = nxt;
                runParallel(jobs, static_cast<u32>(szP), 4u, [&](u32 zb, u32 ze) {
                    for (u32 z = zb; z < ze; ++z) {
                        for (size_t y = 0; y < sy; ++y) {
                            const size_t row = static_cast<size_t>(z) * sPlane + y * sx;
                            for (int x = r; x + r < sh[0]; ++x) {
                                const size_t q = row + static_cast<size_t>(x);
                                f32 v = weights[0] * dist[q];
                                for (int k = 1; k <= r; ++k) v += weights[static_cast<size_t>(k)] * (dist[q - k] + dist[q + k]);
                                bxBuf[q] = v;
                            }
                        }
                    }
                });

                runParallel(jobs, static_cast<u32>(szP), 4u, [&](u32 zb, u32 ze) {
                    for (u32 z = zb; z < ze; ++z) {
                        for (int y = r; y + r < sh[1]; ++y) {
                            const size_t row = static_cast<size_t>(z) * sPlane + static_cast<size_t>(y) * sx;
                            for (size_t x = 0; x < sx; ++x) {
                                const size_t q = row + x;
                                f32 v = weights[0] * bxBuf[q];
                                for (int k = 1; k <= r; ++k) {
                                    const size_t d = static_cast<size_t>(k) * sx;
                                    v += weights[static_cast<size_t>(k)] * (bxBuf[q - d] + bxBuf[q + d]);
                                }
                                bufC[q] = v;
                            }
                        }
                    }
                });

                auto gradAt = [&](size_t q) -> std::array<f32, 3> {
                    return {dist[q + 1] - dist[q - 1], dist[q + sx] - dist[q - sx], dist[q + sPlane] - dist[q - sPlane]};
                };

                runParallel(jobs, static_cast<u32>(sz[2]), 4u, [&](u32 zb, u32 ze) {
                    const size_t oRow = static_cast<size_t>(sz[0]);
                    const size_t oPlane = oRow * static_cast<size_t>(sz[1]);
                    for (u32 oz = zb; oz < ze; ++oz) {
                        const size_t gz = static_cast<size_t>(oz) + static_cast<size_t>(pad);
                        for (int oy = 0; oy < sz[1]; ++oy) {
                            const size_t gy = static_cast<size_t>(oy + pad);
                            const size_t outRow = static_cast<size_t>(oz) * oPlane + static_cast<size_t>(oy) * oRow;
                            const size_t padRow = gz * sPlane + gy * sx + static_cast<size_t>(pad);
                            for (int ox = 0; ox < sz[0]; ++ox) {
                                const size_t q = padRow + static_cast<size_t>(ox);
                                f32 v = weights[0] * bufC[q];
                                for (int k = 1; k <= r; ++k) {
                                    const size_t d = static_cast<size_t>(k) * sPlane;
                                    v += weights[static_cast<size_t>(k)] * (bufC[q - d] + bufC[q + d]);
                                }
                                const f32 o = dist[q];
                                if (std::fabs(v - o) > 0.001f && std::fabs(o) < static_cast<f32>(r) + 1.0f) {
                                    f32 protect = 0.0f;
                                    for (int d = 0; d < 3; ++d) {
                                        const ptrdiff_t t = static_cast<ptrdiff_t>(strides[d]);
                                        f32 previous = -1.0e6f;
                                        std::array<f32, 3> firstNormal = {0.0f, 0.0f, 0.0f};
                                        i32 fVal = static_cast<i32>(tileSrc[static_cast<size_t>(static_cast<ptrdiff_t>(q) - reach * t)]);
                                        for (i32 j = 1 - reach; j <= reach; ++j) {
                                            const ptrdiff_t kp = static_cast<ptrdiff_t>(q) + j * t;
                                            const i32 gVal = static_cast<i32>(tileSrc[static_cast<size_t>(kp)]);
                                            if ((fVal > 0) != (gVal > 0)) {
                                                const f32 uFrac = static_cast<f32>(std::abs(fVal)) /
                                                    static_cast<f32>(std::max(1, std::abs(gVal) + std::abs(fVal)));
                                                const f32 cut = static_cast<f32>(j - 1) + uFrac;
                                                const f32 thickness = cut - previous;
                                                if (thickness < 2.0f * supportF + 1.0f && previous <= 1.75f && cut >= -1.75f) {
                                                    const auto lastNormal = gradAt(static_cast<size_t>(kp + t));
                                                    const f32 fn2 = firstNormal[0] * firstNormal[0] + firstNormal[1] * firstNormal[1] + firstNormal[2] * firstNormal[2];
                                                    const f32 ln2 = lastNormal[0] * lastNormal[0] + lastNormal[1] * lastNormal[1] + lastNormal[2] * lastNormal[2];
                                                    const f32 cosine = (firstNormal[0] * lastNormal[0] + firstNormal[1] * lastNormal[1] + firstNormal[2] * lastNormal[2]) /
                                                        std::sqrt(std::max(1.0e-12f, fn2 * ln2));
                                                    const f32 nearD = std::max(0.0f, std::max(previous, -cut));
                                                    const f32 strength = (1.0f - smoothstepF(0.65f, 1.75f, nearD)) *
                                                        (1.0f - smoothstepF(supportF, 2.0f * supportF + 1.0f, thickness));
                                                    protect = std::max(protect, strength * smoothstepF(0.88f, 0.97f, -cosine));
                                                }
                                                firstNormal = gradAt(static_cast<size_t>(kp - 2 * t));
                                                previous = cut;
                                            }
                                            fVal = gVal;
                                        }
                                    }
                                    v = v + (o - v) * protect;
                                }
                                tileOut[outRow + static_cast<size_t>(ox)] =
                                    static_cast<int16_t>(roundEvenF(std::clamp(v, -1.0f, 1.0f) * 4095.0f));
                            }
                        }
                    }
                });

                unite_kernel::accept_filter_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], tileOut.data());
            }
        }
    }
    if (step <= 1) {
        unite_kernel::finish_filter(volume);
        return;
    }

    // Coarse-to-fine detail restoration (exact port of frame_unite_restore.slang).
    int workingDims[3] = {};
    unite_kernel::volume_begin_restore(volume, workingDims);
    const int32_t* basePacked   = unite_kernel::volume_restore_base_packed(volume);
    const int32_t* smoothPacked = unite_kernel::volume_restore_smooth_packed(volume);
    const u32 cxMax = static_cast<u32>(workingDims[0]);
    const u32 cyMax = static_cast<u32>(workingDims[1]);
    const u32 czMax = static_cast<u32>(workingDims[2]);
    const f32 invStep = 1.0f / static_cast<f32>(step);
    constexpr int kRestoreWidth = 128;

    auto readPackedAt = [&](const int32_t* buf, i32 x, i32 y, i32 z) -> f32 {
        if (x < 0 || y < 0 || z < 0 ||
            static_cast<u32>(x) >= cxMax || static_cast<u32>(y) >= cyMax || static_cast<u32>(z) >= czMax) {
            return -4095.0f;
        }
        const u32 ux = static_cast<u32>(x), uy = static_cast<u32>(y), uz = static_cast<u32>(z);
        const u32 tx = static_cast<u32>(buf[0]), ty = static_cast<u32>(buf[1]);
        const u32 nTiles = static_cast<u32>(buf[3]);
        const u32 bx = ux >> 3u, by = uy >> 3u, bz = uz >> 3u;
        const int32_t m = buf[4u + bx + tx * (by + ty * bz)];
        if (m == -1) return -4095.0f;
        if (m == -2) return 4095.0f;
        const u32 off = (ux & 7u) | ((uy & 7u) << 3u) | ((uz & 7u) << 6u);
        const u32 word = static_cast<u32>(buf[4u + nTiles + (static_cast<u32>(m) << 8u) + (off >> 1u)]) >> ((off & 1u) * 16u);
        return static_cast<f32>(static_cast<int16_t>(word & 0xFFFFu));
    };
    auto sampleCoarse = [&](const int32_t* buf, f32 px, f32 py, f32 pz) -> f32 {
        const f32 fx0 = std::floor(px), fy0 = std::floor(py), fz0 = std::floor(pz);
        const i32 a = static_cast<i32>(fx0), b = static_cast<i32>(fy0), c = static_cast<i32>(fz0);
        const f32 fx = px - fx0, fy = py - fy0, fz = pz - fz0;
        f32 v = 0.0f;
        for (i32 k = 0; k < 2; ++k) {
            const f32 wz = (k != 0) ? fz : (1.0f - fz);
            for (i32 j = 0; j < 2; ++j) {
                const f32 wy = (j != 0) ? fy : (1.0f - fy);
                v += wz * wy * ((1.0f - fx) * readPackedAt(buf, a, b + j, c + k) +
                                fx * readPackedAt(buf, a + 1, b + j, c + k));
            }
        }
        return v;
    };

    std::vector<int16_t> rawTile, restOut;
    for (int tz = 0; tz < dims[2]; tz += kRestoreWidth) {
        for (int ty = 0; ty < dims[1]; ty += kRestoreWidth) {
            for (int tx = 0; tx < dims[0]; tx += kRestoreWidth) {
                const int sz[3] = {
                    std::min(kRestoreWidth, 8 * ((dims[0] - tx + 7) / 8)),
                    std::min(kRestoreWidth, 8 * ((dims[1] - ty + 7) / 8)),
                    std::min(kRestoreWidth, 8 * ((dims[2] - tz + 7) / 8)),
                };
                const size_t total = static_cast<size_t>(sz[0]) * static_cast<size_t>(sz[1]) * static_cast<size_t>(sz[2]);
                rawTile.resize(total);
                if (!unite_kernel::volume_restore_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], rawTile.data())) {
                    continue;
                }
                restOut.resize(total);
                const size_t rRow = static_cast<size_t>(sz[0]);
                const size_t rPlane = rRow * static_cast<size_t>(sz[1]);
                runParallel(jobs, static_cast<u32>(sz[2]), 4u, [&](u32 zb, u32 ze) {
                    for (u32 lz = zb; lz < ze; ++lz) {
                        const f32 pz = static_cast<f32>(tz + static_cast<int>(lz)) * invStep;
                        for (int ly = 0; ly < sz[1]; ++ly) {
                            const f32 py = static_cast<f32>(ty + ly) * invStep;
                            const size_t row = static_cast<size_t>(lz) * rPlane + static_cast<size_t>(ly) * rRow;
                            for (int lx = 0; lx < sz[0]; ++lx) {
                                const size_t idx = row + static_cast<size_t>(lx);
                                const f32 px = static_cast<f32>(tx + lx) * invStep;
                                f32 v = sampleCoarse(smoothPacked, px, py, pz);
                                const f32 low = sampleCoarse(basePacked, px, py, pz);
                                const f32 fine = static_cast<f32>(rawTile[idx]);
                                const f32 retain = std::clamp((std::fabs(low) / 4095.0f - 0.55f) / 0.4f, 0.0f, 1.0f);
                                if (low * fine < 0.0f || std::fabs(fine) < 4095.0f) {
                                    v += retain * (fine - low);
                                }
                                restOut[idx] = static_cast<int16_t>(std::clamp(roundEvenF(v), -4095.0f, 4095.0f));
                            }
                        }
                    }
                });
                unite_kernel::accept_filter_tile(volume, tx, ty, tz, sz[0], sz[1], sz[2], restOut.data());
            }
        }
    }
    unite_kernel::volume_finish_restore(volume);
}

// =============================================================================
// Stage 5: Exact port of frame-unite-relax-wgsl + FrameUnite.relaxMeshGPU
// =============================================================================

struct RelaxField {
    const int32_t* buf = nullptr;
    u32 nx = 0, ny = 0, nz = 0;
    f32 ox = 0.0f, oy = 0.0f, oz = 0.0f;
    f32 invPitch = 1.0f, pitch = 1.0f;

    inline f32 readSample(u32 x, u32 y, u32 z) const {
        const u32 bx = x >> 3u, by = y >> 3u, bz = z >> 3u;
        const u32 tx = static_cast<u32>(buf[0]), ty = static_cast<u32>(buf[1]);
        const int32_t m = buf[4u + bx + tx * (by + ty * bz)];
        if (m < 0) return (m == -2) ? 4095.0f : -4095.0f;
        const u32 lx = x & 7u, ly = y & 7u, lz = z & 7u;
        const u32 lid = lx + ((ly + (lz << 3u)) << 3u);
        const u32 word = static_cast<u32>(buf[4u + static_cast<u32>(buf[3]) + (static_cast<u32>(m) << 8u) + (lid >> 1u)]) >> ((lid & 1u) * 16u);
        return static_cast<f32>(static_cast<int16_t>(word & 0xFFFFu));
    }

    inline std::array<f32, 4> sample(Vec3f pos) const {
        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) {
            return {0.0f, 0.0f, 0.0f, 1.0e38f};
        }
        const f32 gx = (pos.x - ox) * invPitch;
        const f32 gy = (pos.y - oy) * invPitch;
        const f32 gz = (pos.z - oz) * invPitch;
        if (gx < 0.0f || gy < 0.0f || gz < 0.0f ||
            gx > static_cast<f32>(nx - 1u) || gy > static_cast<f32>(ny - 1u) || gz > static_cast<f32>(nz - 1u)) {
            return {0.0f, 0.0f, 0.0f, 1.0e38f};
        }
        const u32 ix = std::min(static_cast<u32>(std::floor(gx)), nx - 2u);
        const u32 iy = std::min(static_cast<u32>(std::floor(gy)), ny - 2u);
        const u32 iz = std::min(static_cast<u32>(std::floor(gz)), nz - 2u);
        const f32 tx = gx - static_cast<f32>(ix);
        const f32 ty = gy - static_cast<f32>(iy);
        const f32 tz = gz - static_cast<f32>(iz);
        const f32 c000 = readSample(ix, iy, iz),         c100 = readSample(ix + 1u, iy, iz);
        const f32 c010 = readSample(ix, iy + 1u, iz),    c110 = readSample(ix + 1u, iy + 1u, iz);
        const f32 c001 = readSample(ix, iy, iz + 1u),    c101 = readSample(ix + 1u, iy, iz + 1u);
        const f32 c011 = readSample(ix, iy + 1u, iz + 1u), c111 = readSample(ix + 1u, iy + 1u, iz + 1u);
        const f32 fx0 = 1.0f - tx, fy0 = 1.0f - ty, fz0 = 1.0f - tz;
        const f32 c00 = c000 + (c100 - c000) * tx;
        const f32 c01 = c001 + (c101 - c001) * tx;
        const f32 c10 = c010 + (c110 - c010) * tx;
        const f32 c11 = c011 + (c111 - c011) * tx;
        const f32 c0  = c00 + (c10 - c00) * ty;
        const f32 c1  = c01 + (c11 - c01) * ty;
        const f32 phi = (c0 + (c1 - c0) * tz) * (-pitch / 4095.0f);
        const f32 inv = -1.0f / 4095.0f;
        const f32 dfx = ((c100 - c000) * fy0 * fz0 + (c110 - c010) * ty * fz0 + (c101 - c001) * fy0 * tz + (c111 - c011) * ty * tz) * inv;
        const f32 dfy = ((c010 - c000) * fx0 * fz0 + (c110 - c100) * tx * fz0 + (c011 - c001) * fx0 * tz + (c111 - c101) * tx * tz) * inv;
        const f32 dfz = ((c001 - c000) * fx0 * fy0 + (c101 - c100) * tx * fy0 + (c011 - c010) * fx0 * ty + (c111 - c110) * tx * ty) * inv;
        return {dfx, dfy, dfz, phi};
    }

    inline f32 sampleDistEst(Vec3f pos) const {
        const auto fg = sample(pos);
        if (!std::isfinite(fg[3]) || std::fabs(fg[3]) >= 1.0e37f) return 1.0e38f;
        const f32 mag = std::sqrt(fg[0] * fg[0] + fg[1] * fg[1] + fg[2] * fg[2]);
        if (!(mag > 0.0f) || !std::isfinite(mag)) return 1.0e38f;
        return std::fabs(fg[3]) / mag;
    }
};

void relaxMeshCPU(std::vector<f32>& positions,
                  const std::vector<u32>& indices,
                  const uint8_t* vertexClass,
                  const uint8_t* vertexLocks,
                  const RelaxField& field,
                  u32 iterations,
                  f32 damping,
                  f32 epsilonMm,
                  u32 projIters,
                  f32 projTolMm,
                  f32 minAreaRatio,
                  f32 normalAgreement,
                  u32 maxBacktracks,
                  f32 maxStepMm,
                  JobSystem* jobs) {
    const u32 nv = static_cast<u32>(positions.size() / 3);
    const u32 nt = static_cast<u32>(indices.size() / 3);
    if (nv == 0u || nt == 0u || iterations == 0u) return;

    // Build CSR vertex adjacency matching FrameUnite.buildAdjacencyCSR.
    std::vector<u32> rawOffsets(static_cast<size_t>(nv) + 1u, 0u);
    for (u32 idx : indices) rawOffsets[static_cast<size_t>(idx) + 1u] += 2u;
    for (u32 v = 0u; v < nv; ++v) rawOffsets[v + 1u] += rawOffsets[v];
    std::vector<u32> rawNeighbors(rawOffsets[nv]);
    std::vector<u32> cursor = rawOffsets;
    for (u32 f = 0u; f < nt; ++f) {
        const u32 tri[3] = {indices[3u * f], indices[3u * f + 1u], indices[3u * f + 2u]};
        for (u32 k = 0u; k < 3u; ++k) {
            const u32 v = tri[k];
            rawNeighbors[cursor[v]++] = tri[(k + 1u) % 3u];
            rawNeighbors[cursor[v]++] = tri[(k + 2u) % 3u];
        }
    }
    std::vector<u32> adjOffsets(static_cast<size_t>(nv) + 1u, 0u);
    std::vector<u32> adjNeighbors;
    adjNeighbors.reserve(rawNeighbors.size());
    for (u32 v = 0u; v < nv; ++v) {
        adjOffsets[v] = static_cast<u32>(adjNeighbors.size());
        const u32 beg = rawOffsets[v], end = rawOffsets[v + 1u];
        std::sort(rawNeighbors.begin() + beg, rawNeighbors.begin() + end);
        u32 prev = kInvalidU32;
        for (u32 i = beg; i < end; ++i) {
            const u32 val = rawNeighbors[i];
            if (val != v && val != prev) { adjNeighbors.push_back(val); prev = val; }
        }
    }
    adjOffsets[nv] = static_cast<u32>(adjNeighbors.size());

    std::vector<std::atomic<u32>> vertexState(nv);
    for (u32 v = 0u; v < nv; ++v) {
        u32 cls = vertexClass ? static_cast<u32>(vertexClass[v]) : 2u;
        if (vertexLocks && vertexLocks[v]) cls = 0u;
        vertexState[v].store(cls & 3u, std::memory_order_relaxed);
    }

    std::vector<f32> posBuf[2] = {positions, positions};
    std::vector<f32> proposal(positions.size());
    std::vector<Vec3f> refNormals(nv);
    std::vector<Vec3f> normals(nv);
    std::vector<f32> limits(nv, 0.0f);

    auto loadV = [](const std::vector<f32>& b, u32 v) -> Vec3f {
        const size_t k = static_cast<size_t>(v) * 3u;
        return {b[k], b[k + 1u], b[k + 2u]};
    };
    auto storeV = [](std::vector<f32>& b, u32 v, Vec3f q) {
        const size_t k = static_cast<size_t>(v) * 3u;
        b[k] = q.x; b[k + 1u] = q.y; b[k + 2u] = q.z;
    };

    // relaxInit
    runParallel(jobs, nv, 256u, [&](u32 vb, u32 ve) {
        for (u32 v = vb; v < ve; ++v) {
            const auto fg = field.sample(loadV(posBuf[0], v));
            const f32 m = std::sqrt(fg[0] * fg[0] + fg[1] * fg[1] + fg[2] * fg[2]);
            refNormals[v] = (m > 0.0f && std::isfinite(m)) ? Vec3f{fg[0] / m, fg[1] / m, fg[2] / m} : Vec3f{0.0f, 0.0f, 0.0f};
        }
    });

    u32 ping = 0u;
    u32 acceptedIterations = 0u;
    u32 lastFail = 0u;
    constexpr f32 kCurvatureWeight = 0.5f;

    for (u32 it = 0u; it < iterations; ++it) {
        const auto& posA = posBuf[ping];
        // relaxPrepare
        runParallel(jobs, nv, 256u, [&](u32 vb, u32 ve) {
            for (u32 v = vb; v < ve; ++v) {
                const Vec3f pos = loadV(posA, v);
                const auto fg = field.sample(pos);
                const f32 mag = std::sqrt(fg[0] * fg[0] + fg[1] * fg[1] + fg[2] * fg[2]);
                const Vec3f curN = (mag > 0.0f && std::isfinite(mag)) ? Vec3f{fg[0] / mag, fg[1] / mag, fg[2] / mag} : Vec3f{0.0f, 0.0f, 0.0f};
                f32 minEdge = 1.0e38f;
                for (u32 e = adjOffsets[v]; e < adjOffsets[v + 1u]; ++e) {
                    const Vec3f q = loadV(posA, adjNeighbors[e]);
                    minEdge = std::min(minEdge, length(q - pos));
                }
                f32 limit = std::min(0.35f * minEdge, maxStepMm);
                if (!(limit > 0.0f) || !std::isfinite(limit)) limit = 0.0f;
                normals[v] = curN;
                limits[v] = limit;
                const u32 st = vertexState[v].load(std::memory_order_relaxed);
                const u32 cls = st & 3u;
                bool frozen = (cls == 0u || cls == 1u || !(limit > 0.0f) || !(mag > 0.0f) ||
                               !std::isfinite(mag) || dot(refNormals[v], curN) <= normalAgreement);
                vertexState[v].store((st & 0xFFu) | (frozen ? 256u : 0u), std::memory_order_relaxed);
            }
        });

        // relaxPropose
        runParallel(jobs, nv, 256u, [&](u32 vb, u32 ve) {
            for (u32 v = vb; v < ve; ++v) {
                const Vec3f pos = loadV(posA, v);
                storeV(proposal, v, pos);
                const u32 st = vertexState[v].load(std::memory_order_relaxed);
                if (((st >> 8u) & 1u) != 0u) continue;
                const u32 cls = st & 3u;
                const Vec3f n = normals[v];
                const f32 limit = limits[v];
                Vec3f d{0.0f, 0.0f, 0.0f};
                f32 totalW = 0.0f;
                for (u32 e = adjOffsets[v]; e < adjOffsets[v + 1u]; ++e) {
                    const u32 q = adjNeighbors[e];
                    const f32 cosVal = std::clamp(dot(n, normals[q]), -1.0f, 1.0f);
                    const f32 w = 1.0f + kCurvatureWeight * (1.0f - cosVal);
                    d = d + (loadV(posA, q) - pos) * w;
                    totalW += w;
                }
                if (!(totalW > 0.0f)) continue;
                d = d * (1.0f / totalW);
                if (cls == 2u) d = d - n * dot(d, n);
                d = d * damping;
                const f32 step = length(d);
                if (step > limit) d = d * (limit / step);
                storeV(proposal, v, pos + d);
            }
        });

        auto& posB = posBuf[1u - ping];
        f32 scale = 1.0f;
        bool accepted = false;
        for (u32 att = 0u; att < maxBacktracks; ++att) {
            std::atomic<u32> failFlags{0u};

            // relaxProject (retainFailedProposals = true)
            runParallel(jobs, nv, 256u, [&](u32 vb, u32 ve) {
                for (u32 v = vb; v < ve; ++v) {
                    const Vec3f oldPos = loadV(posA, v);
                    const u32 st = vertexState[v].load(std::memory_order_relaxed);
                    if (((st >> 8u) & 1u) != 0u) { storeV(posB, v, oldPos); continue; }
                    const Vec3f prop = loadV(proposal, v);
                    Vec3f cand = oldPos + (prop - oldPos) * scale;
                    const f32 maxTravel = limits[v];
                    const Vec3f refN = refNormals[v];
                    bool ok = false;
                    for (u32 pi = 0u; pi <= projIters; ++pi) {
                        const auto fg = field.sample(cand);
                        const f32 mag2 = fg[0] * fg[0] + fg[1] * fg[1] + fg[2] * fg[2];
                        if (!std::isfinite(fg[3]) || std::fabs(fg[3]) >= 1.0e37f || !std::isfinite(mag2) || mag2 <= 1.0e-20f) {
                            ok = false; break;
                        }
                        const f32 mag = std::sqrt(mag2);
                        if ((refN.x * fg[0] + refN.y * fg[1] + refN.z * fg[2]) / mag <= normalAgreement) {
                            ok = false; break;
                        }
                        if (std::fabs(fg[3]) / mag <= projTolMm) { ok = true; break; }
                        if (pi == projIters) { ok = (std::fabs(fg[3]) / mag <= epsilonMm); break; }
                        const f32 stepF = fg[3] / mag2;
                        cand = {cand.x - stepF * fg[0], cand.y - stepF * fg[1], cand.z - stepF * fg[2]};
                        if (length(cand - oldPos) > maxTravel) { ok = false; break; }
                    }
                    if (ok) {
                        const f32 dEst = field.sampleDistEst(cand);
                        if (!(length(cand - oldPos) <= maxTravel && std::isfinite(dEst) && dEst <= epsilonMm)) ok = false;
                    }
                    storeV(posB, v, ok ? cand : oldPos);
                }
            });

            // relaxValidateVerts
            runParallel(jobs, nv, 256u, [&](u32 vb, u32 ve) {
                u32 localFail = 0u;
                for (u32 v = vb; v < ve; ++v) {
                    const Vec3f cand = loadV(posB, v);
                    const Vec3f inp = loadV(posA, v);
                    if (!std::isfinite(cand.x) || !std::isfinite(cand.y) || !std::isfinite(cand.z)) {
                        localFail |= 1u; continue;
                    }
                    const f32 disp = length(cand - inp);
                    const u32 st = vertexState[v].load(std::memory_order_relaxed);
                    const u32 frozen = (st >> 8u) & 1u;
                    if (!std::isfinite(disp) || disp > limits[v] || (frozen != 0u && disp != 0.0f)) localFail |= 2u;
                    bool badV = false;
                    if (disp > 0.0f) {
                        const auto fg = field.sample(cand);
                        const f32 mag = std::sqrt(fg[0] * fg[0] + fg[1] * fg[1] + fg[2] * fg[2]);
                        const f32 agree = (mag > 0.0f && std::isfinite(mag))
                            ? ((refNormals[v].x * fg[0] + refNormals[v].y * fg[1] + refNormals[v].z * fg[2]) / mag)
                            : -1.0f;
                        if (!(agree > normalAgreement)) { localFail |= 4u; badV = true; }
                        const f32 dist = field.sampleDistEst(cand);
                        if (!(dist >= 0.0f) || !std::isfinite(dist) || dist > epsilonMm) { localFail |= 16u; badV = true; }
                    }
                    if (badV && scale <= 0.25f) vertexState[v].fetch_or(256u, std::memory_order_relaxed);
                }
                if (localFail) failFlags.fetch_or(localFail, std::memory_order_relaxed);
            });

            // relaxValidateTris
            runParallel(jobs, nt, 256u, [&](u32 tb, u32 te) {
                u32 localFail = 0u;
                auto checkTriSample = [&](Vec3f oldP, Vec3f newP) -> bool {
                    const f32 dist = field.sampleDistEst(newP);
                    if (!(dist >= 0.0f) || !std::isfinite(dist) || dist >= 1.0e37f) return false;
                    if (dist <= epsilonMm) return true;
                    const f32 oldDist = field.sampleDistEst(oldP);
                    return std::isfinite(oldDist) && oldDist < 1.0e37f &&
                           dist <= std::max(epsilonMm, oldDist * 1.02f + 0.01f * field.pitch);
                };
                for (u32 t = tb; t < te; ++t) {
                    const u32 ia = indices[3u * t], ib = indices[3u * t + 1u], ic = indices[3u * t + 2u];
                    const Vec3f oa = loadV(posA, ia), ob = loadV(posA, ib), oc = loadV(posA, ic);
                    const Vec3f ca = loadV(posB, ia), cb = loadV(posB, ib), cc = loadV(posB, ic);
                    if (ca.x == oa.x && ca.y == oa.y && ca.z == oa.z &&
                        cb.x == ob.x && cb.y == ob.y && cb.z == ob.z &&
                        cc.x == oc.x && cc.y == oc.y && cc.z == oc.z) continue;
                    const Vec3f n = cross(ob - oa, oc - oa);
                    const Vec3f m = cross(cb - ca, cc - ca);
                    const f32 oldA2 = dot(n, n), newA2 = dot(m, m);
                    const f32 minA2 = oldA2 * minAreaRatio * minAreaRatio;
                    bool badTri = false;
                    if (!(oldA2 > 0.0f) || !(newA2 > minA2) || !(dot(n, m) > 0.0f)) {
                        localFail |= 8u;
                        if (scale <= 0.25f) badTri = true;
                    }
                    bool badDist = false;
                    if (!checkTriSample((oa + ob) * 0.5f, (ca + cb) * 0.5f)) badDist = true;
                    if (!checkTriSample((ob + oc) * 0.5f, (cb + cc) * 0.5f)) badDist = true;
                    if (!checkTriSample((oc + oa) * 0.5f, (cc + ca) * 0.5f)) badDist = true;
                    if (!checkTriSample((oa + ob + oc) * (1.0f / 3.0f), (ca + cb + cc) * (1.0f / 3.0f))) badDist = true;
                    if (badDist) { localFail |= 16u; badTri = true; }
                    if (badTri) {
                        vertexState[ia].fetch_or(256u, std::memory_order_relaxed);
                        vertexState[ib].fetch_or(256u, std::memory_order_relaxed);
                        vertexState[ic].fetch_or(256u, std::memory_order_relaxed);
                    }
                }
                if (localFail) failFlags.fetch_or(localFail, std::memory_order_relaxed);
            });

            lastFail = failFlags.load(std::memory_order_relaxed);
            if (lastFail == 0u) {
                accepted = true;
                ping = 1u - ping;
                ++acceptedIterations;
                break;
            }
            scale *= 0.5f;
        }
        if (!accepted) {
            // Re-validate retained state (posBuf[ping] vs itself -> 0 failFlags).
            lastFail = 0u;
        }
    }

    if (acceptedIterations > 0u && lastFail == 0u) {
        positions = std::move(posBuf[ping]);
    }
}

} // namespace

bool computeMeshUnite(std::span<const UniteOperand> operands,
                      const UniteParams& params,
                      CanonicalMesh& outMesh,
                      JobSystem* jobs,
                      UniteGpuBackend* gpu) {
    outMesh = CanonicalMesh{};
    outMesh.name = "Unite";
    if (operands.empty() || !std::isfinite(params.smoothing)) return false;

    const u32 resolution = std::clamp<u32>(params.resolution, 8u, 2048u);
    const u32 optimize   = std::min<u32>(params.optimize, 100u);
    const f64 smoothingMm = std::max(0.0, params.smoothing * kMetersToMm);
    if (!std::isfinite(smoothingMm)) return false;

    // 1. Collect & transform operand triangles into Float64 millimeters, then rebase to local
    //    Floating Origin before narrowing to float32 so distant parts keep full sub-mm precision (C-260).
    u64 totalInputTris = 0u;
    for (const auto& op : operands) {
        if (!op.mesh || op.mesh->indices.size() < 3) continue;
        if (op.mesh->indices.size() % 3 != 0) return false;
        totalInputTris += op.mesh->indices.size() / 3;
    }
    if (totalInputTris == 0u || totalInputTris > std::numeric_limits<u32>::max()) return false;

    Vec3d bboxMinMm{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d bboxMaxMm{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (size_t oi = 0u; oi < operands.size(); ++oi) {
        const auto& op = operands[oi];
        if (!op.mesh || op.mesh->indices.size() < 3) continue;
        const auto& pos = op.mesh->positions;
        for (size_t i = 0; i < pos.size(); ++i) {
            const Vec3d p = op.relativeTransform.transformPoint({pos[i].x, pos[i].y, pos[i].z}) * kMetersToMm;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            bboxMinMm.x = std::min(bboxMinMm.x, p.x); bboxMaxMm.x = std::max(bboxMaxMm.x, p.x);
            bboxMinMm.y = std::min(bboxMinMm.y, p.y); bboxMaxMm.y = std::max(bboxMaxMm.y, p.y);
            bboxMinMm.z = std::min(bboxMinMm.z, p.z); bboxMaxMm.z = std::max(bboxMaxMm.z, p.z);
        }
    }
    const f64 extentMm = std::max({
        bboxMaxMm.x - bboxMinMm.x,
        bboxMaxMm.y - bboxMinMm.y,
        bboxMaxMm.z - bboxMinMm.z,
    });
    const f64 approxCellMm = extentMm / static_cast<f64>(resolution);
    const f64 maxAbsMm = std::max({
        std::abs(bboxMinMm.x), std::abs(bboxMaxMm.x),
        std::abs(bboxMinMm.y), std::abs(bboxMaxMm.y),
        std::abs(bboxMinMm.z), std::abs(bboxMaxMm.z),
    });
    const bool needsRebase = std::isfinite(approxCellMm) && approxCellMm > 0.0 &&
        (maxAbsMm * 1.1920928955078125e-7 > approxCellMm * 1e-3);
    const Vec3d rebaseOriginMm = needsRebase
        ? Vec3d{
            bboxMinMm.x * 0.5 + bboxMaxMm.x * 0.5,
            bboxMinMm.y * 0.5 + bboxMaxMm.y * 0.5,
            bboxMinMm.z * 0.5 + bboxMaxMm.z * 0.5,
        }
        : Vec3d{0.0, 0.0, 0.0};
    if (!std::isfinite(rebaseOriginMm.x) || !std::isfinite(rebaseOriginMm.y) || !std::isfinite(rebaseOriginMm.z)) {
        return false;
    }

    const u32 inputFaces = static_cast<u32>(totalInputTris);
    std::vector<unite_kernel::V> soup(static_cast<size_t>(inputFaces) * 3u);
    size_t outCursor = 0u;
    for (size_t oi = 0u; oi < operands.size(); ++oi) {
        const auto& op = operands[oi];
        if (!op.mesh || op.mesh->indices.size() < 3) continue;
        const auto& pos = op.mesh->positions;
        const auto& idx = op.mesh->indices;
        const bool flipped = op.relativeTransform.determinant3x3() < 0.0;
        const Vec3d tShiftedMm = op.relativeTransform.translationVec() * kMetersToMm - rebaseOriginMm;
        if (!std::isfinite(tShiftedMm.x) || !std::isfinite(tShiftedMm.y) || !std::isfinite(tShiftedMm.z)) return false;
        std::vector<unite_kernel::V> transformed(pos.size());
        for (size_t i = 0; i < pos.size(); ++i) {
            const Vec3d localMm = op.relativeTransform.transformVector({
                static_cast<f64>(pos[i].x) * kMetersToMm,
                static_cast<f64>(pos[i].y) * kMetersToMm,
                static_cast<f64>(pos[i].z) * kMetersToMm,
            }) + tShiftedMm;
            const f32 mx = static_cast<f32>(localMm.x);
            const f32 my = static_cast<f32>(localMm.y);
            const f32 mz = static_cast<f32>(localMm.z);
            if (!std::isfinite(mx) || !std::isfinite(my) || !std::isfinite(mz)) return false;
            transformed[i] = {mx, my, mz};
        }
        for (size_t i = 0; i < idx.size(); i += 3) {
            const u32 i0 = idx[i], i1 = idx[i + 1], i2 = idx[i + 2];
            if (i0 >= pos.size() || i1 >= pos.size() || i2 >= pos.size()) return false;
            soup[outCursor++] = transformed[i0];
            soup[outCursor++] = transformed[flipped ? i2 : i1];
            soup[outCursor++] = transformed[flipped ? i1 : i2];
        }
    }

    // 2. Shared C++23 unite_kernel::prepare (shell orientation, nesting levels, sub-cell debris drop).
    std::vector<u32> levels(inputFaces, 0u);
    u32 prepStats[13] = {};
    f64 cellSize = 0.0;
    const int prepStatus = unite_kernel::prepare(soup.data(), inputFaces, levels.data(), prepStats, resolution, &cellSize);
    if (prepStatus != 0) return false;
    const u32 retained = prepStats[0];
    if (retained == 0u) return true; // All sub-cell debris cleanly dropped -> empty valid output.
    if (!(cellSize > 0.0) || !std::isfinite(cellSize)) return false;

    u32 maxLevel = 0u;
    for (u32 i = 0u; i < retained; ++i) maxLevel = std::max(maxLevel, levels[i]);
    std::vector<u32> levelCounts(static_cast<size_t>(maxLevel) + 1u, 0u);
    for (u32 i = 0u; i < retained; ++i) ++levelCounts[levels[i]];

    std::vector<LevelRange> ranges(static_cast<size_t>(maxLevel) + 1u);
    u32 firstTri = 0u;
    for (u32 lv = 0u; lv <= maxLevel; ++lv) {
        ranges[lv] = {firstTri, levelCounts[lv], lv};
        firstTri += levelCounts[lv];
    }

    std::vector<f32> triangles(static_cast<size_t>(retained) * 9u);
    std::vector<size_t> writeOff(static_cast<size_t>(maxLevel) + 1u);
    for (u32 lv = 0u; lv <= maxLevel; ++lv) writeOff[lv] = static_cast<size_t>(ranges[lv].first) * 9u;
    f64 lo[3] = {std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    f64 hi[3] = {-lo[0], -lo[1], -lo[2]};
    for (u32 i = 0u; i < retained; ++i) {
        size_t& dst = writeOff[levels[i]];
        for (int k = 0; k < 3; ++k) {
            const auto& v = soup[static_cast<size_t>(i) * 3u + static_cast<size_t>(k)];
            triangles[dst++] = v.x; triangles[dst++] = v.y; triangles[dst++] = v.z;
            lo[0] = std::min(lo[0], static_cast<f64>(v.x)); hi[0] = std::max(hi[0], static_cast<f64>(v.x));
            lo[1] = std::min(lo[1], static_cast<f64>(v.y)); hi[1] = std::max(hi[1], static_cast<f64>(v.y));
            lo[2] = std::min(lo[2], static_cast<f64>(v.z)); hi[2] = std::max(hi[2], static_cast<f64>(v.z));
        }
    }
    std::vector<unite_kernel::V>().swap(soup);
    std::vector<u32>().swap(levels);

    const f32 inv = static_cast<f32>(1.0 / cellSize);
    const f64 pitch = 1.0 / static_cast<f64>(inv);
    if (!std::isfinite(inv) || !(inv > 0.0f)) return false;

    f32 origin[3];
    int dims[3];
    for (int i = 0; i < 3; ++i) {
        origin[i] = static_cast<f32>(lo[i] - cellSize * kOriginJitter[i]);
        dims[i] = static_cast<int>(std::ceil((hi[i] - static_cast<f64>(origin[i])) * static_cast<f64>(inv))) + 4;
        if (dims[i] < 4 || dims[i] > static_cast<int>(resolution) + 12) return false;
    }
    const int maxDim = std::max({dims[0], dims[1], dims[2]});
    const int fp = 1 << static_cast<int>(std::floor(std::log2(30000.0 / static_cast<f64>(maxDim))));

    // 3. Directional solid rasterization into sparse unite_kernel::Volume + HermiteStore.
    unite_kernel::Volume* volume = unite_kernel::begin_volume(dims[0], dims[1], dims[2]);
    if (!volume) return false;
    bool hermiteOverflow = false;
    bool rasterDoneOnGpu = false;
    if (gpu) {
        rasterDoneOnGpu = gpu->rasterizeVolume(volume, triangles, ranges, origin, inv, dims, fp, hermiteOverflow);
    }
    if (!rasterDoneOnGpu) {
        constexpr u64 kMaxCpuUniteCells = 160ull * 1024ull * 1024ull; // Allows default 512^3 (137M) & C46-04 (62M) on CPU; blocks multi-GB 1024^3..2048^3 CPU DoS
        const u64 totalCells = static_cast<u64>(dims[0]) * static_cast<u64>(dims[1]) * static_cast<u64>(dims[2]);
        if (totalCells > kMaxCpuUniteCells) {
            unite_kernel::end_volume(volume);
            return false;
        }
        // Reinitialize clean volume if GPU hook failed partially before returning false.
        if (gpu) {
            unite_kernel::end_volume(volume);
            volume = unite_kernel::begin_volume(dims[0], dims[1], dims[2]);
            if (!volume) return false;
            hermiteOverflow = false;
        }
        rasterizeVolume(volume, triangles, ranges, origin, inv, dims, fp, jobs);
    }
    std::vector<f32>().swap(triangles);

    // 4. Surface extraction: Hermite MDC + QR-QEF (smoothing == 0) or filtered adaptive contouring.
    unite_kernel::Surface* surface = unite_kernel::begin_surface();
    if (!surface) { unite_kernel::end_volume(volume); return false; }

    bool extracted = false;
    if (smoothingMm == 0.0 && !hermiteOverflow) {
        const u32 qefCount = unite_kernel::prepare_hermite(volume, origin[0], origin[1], origin[2], pitch);
        if (qefCount > 0u) {
            const f32* qefData = unite_kernel::hermite_qef_data(volume);
            const u32* qefMeta = unite_kernel::hermite_qef_meta(volume);
            std::vector<f32> solved(static_cast<size_t>(qefCount) * 8u);
            const bool qefGpuOk = gpu && gpu->solveQefBatch(qefData, qefMeta, qefCount, solved.data());
            if (!qefGpuOk) {
                runParallel(jobs, qefCount, 256u, [&](u32 vb, u32 ve) {
                    unite_kernel::solve_qef_batch(qefData + static_cast<size_t>(vb) * 16u,
                                                  qefMeta + static_cast<size_t>(vb) * 4u,
                                                  ve - vb,
                                                  solved.data() + static_cast<size_t>(vb) * 8u);
                });
            }
            u32 metrics[18] = {};
            if (unite_kernel::finish_hermite(volume, surface, solved.data(),
                                             origin[0], origin[1], origin[2], pitch,
                                             optimize, params.fast ? 1 : 0, metrics) == 0) {
                extracted = true;
            }
        }
    }

    if (!extracted) {
        unite_kernel::end_surface(surface);
        surface = unite_kernel::begin_surface();
        if (!surface) { unite_kernel::end_volume(volume); return false; }

        if (smoothingMm > 0.0) {
            const bool smoothGpuOk = gpu && gpu->smoothVolume(volume, dims, smoothingMm / cellSize);
            if (!smoothGpuOk) {
                smoothVolumeCPU(volume, dims, smoothingMm / cellSize, jobs);
            }
        }
        if (unite_kernel::contour_volume(surface, volume, origin[0], origin[1], origin[2], pitch, optimize) != 0) {
            unite_kernel::end_surface(surface);
            unite_kernel::end_volume(volume);
            return false;
        }
        if (!params.fast) {
            u32 regionCounts[2] = {};
            unite_kernel::refine_contour(surface, volume, origin[0], origin[1], origin[2], pitch, optimize, regionCounts);
        }
        u32 finishStats[6] = {};
        unite_kernel::finish_surface(surface, pitch, finishStats);
    }

    u32 surfCounts[4] = {};
    unite_kernel::surface_counts(surface, surfCounts);
    const u32 nv = surfCounts[0];
    const u32 ni = surfCounts[1];
    std::vector<f32> vertsMm(static_cast<size_t>(nv) * 3u);
    std::vector<u32> idxs(ni);
    if (nv > 0u) std::memcpy(vertsMm.data(), unite_kernel::surface_vertices(surface), vertsMm.size() * sizeof(f32));
    if (ni > 0u) std::memcpy(idxs.data(), unite_kernel::surface_indices(surface), idxs.size() * sizeof(u32));
    unite_kernel::end_surface(surface);
    surface = nullptr;

    // 5. Quality SDF relaxation (!fast) matching FrameUnite.relaxMeshGPU.
    if (!params.fast && nv >= 4u && nv <= 400000u && ni >= 12u) {
        const u32 freeVerts = unite_kernel::prepare_relax(
            volume, vertsMm.data(), nv, idxs.data(), ni, nullptr, smoothingMm, cellSize);
        if (freeVerts > 0u) {
            const int32_t* packedField = unite_kernel::relax_packed_field(volume);
            const u32 packedFieldLen = unite_kernel::relax_packed_field_len(volume);
            const uint8_t* vClass = unite_kernel::relax_vertex_class(volume);
            const uint8_t* vLocks = unite_kernel::relax_vertex_locks(volume);
            UniteRelaxOptions ro{};
            ro.iterations = smoothingMm > 0.0 ? 3u : 2u;
            ro.damping = 0.33f;
            ro.epsilonMm = static_cast<f32>(std::max(1.0e-3, cellSize * (0.14 + 0.2 * (static_cast<f64>(optimize) / 100.0))));
            ro.projIters = 4u;
            ro.projTolMm = static_cast<f32>(std::max(1.0e-5, cellSize * 0.01));
            ro.minAreaRatio = 0.05f;
            ro.normalAgreement = 0.5f;
            ro.maxBacktracks = 6u;
            ro.maxStepMm = static_cast<f32>(std::max(cellSize * 0.5, smoothingMm > 0.0 ? smoothingMm * 0.2 : cellSize * 0.5));
            const bool relaxGpuOk = gpu && gpu->relaxMesh(
                vertsMm, idxs, vClass, vLocks, packedField, packedFieldLen, dims, origin, static_cast<f32>(cellSize), ro);
            if (!relaxGpuOk) {
                RelaxField rf{};
                rf.buf = packedField;
                rf.nx = static_cast<u32>(dims[0]);
                rf.ny = static_cast<u32>(dims[1]);
                rf.nz = static_cast<u32>(dims[2]);
                rf.ox = origin[0];
                rf.oy = origin[1];
                rf.oz = origin[2];
                rf.invPitch = static_cast<f32>(1.0 / cellSize);
                rf.pitch = static_cast<f32>(cellSize);
                relaxMeshCPU(vertsMm, idxs, vClass, vLocks, rf, ro.iterations, ro.damping,
                             ro.epsilonMm, ro.projIters, ro.projTolMm, ro.minAreaRatio,
                             ro.normalAgreement, ro.maxBacktracks, ro.maxStepMm, jobs);
            }
        }
    }
    unite_kernel::end_volume(volume);
    volume = nullptr;

    if (nv == 0u || ni == 0u) return true;

    // 6. Keep centered Float32 vertices + Float64 localOrigin whenever restoring rebaseOriginMm
    //    into Float32 would quantize beyond 1e-3 * cellSize (C-260 / C90-03).
    f64 outLo[3] = {std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    f64 outHi[3] = {-outLo[0], -outLo[1], -outLo[2]};
    for (u32 i = 0u; i < nv; ++i) {
        for (int k = 0; k < 3; ++k) {
            const f64 v = static_cast<f64>(vertsMm[3u * i + static_cast<u32>(k)]);
            outLo[k] = std::min(outLo[k], v);
            outHi[k] = std::max(outHi[k], v);
        }
    }
    const f64 hx = std::max(std::abs(outLo[0]), std::abs(outHi[0]));
    const f64 hy = std::max(std::abs(outLo[1]), std::abs(outHi[1]));
    const f64 hz = std::max(std::abs(outLo[2]), std::abs(outHi[2]));
    const f64 maxRebasedCoordMm = std::max({
        std::abs(rebaseOriginMm.x) + hx,
        std::abs(rebaseOriginMm.y) + hy,
        std::abs(rebaseOriginMm.z) + hz,
    });
    const bool hasOrigin = (rebaseOriginMm.x != 0.0 || rebaseOriginMm.y != 0.0 || rebaseOriginMm.z != 0.0);
    const bool useFloat64Origin = hasOrigin && (maxRebasedCoordMm * 1.1920928955078125e-7 > cellSize * 1e-3);

    outMesh.positions.resize(nv);
    if (useFloat64Origin) {
        for (u32 i = 0u; i < nv; ++i) {
            outMesh.positions[i] = {
                static_cast<f32>(static_cast<f64>(vertsMm[3u * i])      * kMmToMeters),
                static_cast<f32>(static_cast<f64>(vertsMm[3u * i + 1u]) * kMmToMeters),
                static_cast<f32>(static_cast<f64>(vertsMm[3u * i + 2u]) * kMmToMeters),
            };
        }
        outMesh.localOrigin = rebaseOriginMm * kMmToMeters;
    } else {
        for (u32 i = 0u; i < nv; ++i) {
            outMesh.positions[i] = {
                static_cast<f32>((static_cast<f64>(vertsMm[3u * i])      + rebaseOriginMm.x) * kMmToMeters),
                static_cast<f32>((static_cast<f64>(vertsMm[3u * i + 1u]) + rebaseOriginMm.y) * kMmToMeters),
                static_cast<f32>((static_cast<f64>(vertsMm[3u * i + 2u]) + rebaseOriginMm.z) * kMmToMeters),
            };
        }
        outMesh.localOrigin = {0.0, 0.0, 0.0};
    }
    outMesh.indices = std::move(idxs);
    outMesh.creaseAngleDeg = 44.0f;
    outMesh.computeCreaseNormals();
    outMesh.recomputeBounds();
    return true;
}

} // namespace frame::cad

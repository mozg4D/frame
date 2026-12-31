#pragma once

// Shared C++23 Hermite Dual Contouring, bounded active-set QR-QEF solver,
// octree MDC clustering, manifold repair, and SDF relaxation preparation.
// Compiled into both Frame.exe and the embedded WASM core (100% portable C++23).
// Included strictly inside namespace frame::unite_kernel in unite_kernel.cpp.

namespace unite_mdc {

static constexpr U kQefStride = 16u;
static constexpr U kQefRowStart[4] = {0u, 4u, 7u, 9u};
static constexpr float kQefOrthoTol = 2.0e-7f;
static constexpr float kQefEightEps = 9.5367431640625e-7f; // 8 * 2^-23

static inline float qhypot2(float a, float b) {
    const float s = std::max(std::fabs(a), std::fabs(b));
    if (s == 0.0f) return 0.0f;
    const float x = a / s;
    const float y = b / s;
    return s * std::sqrt(x * x + y * y);
}

static inline float qhypot3(float a, float b, float c) {
    const float s = std::max({std::fabs(a), std::fabs(b), std::fabs(c)});
    if (s == 0.0f) return 0.0f;
    const float x = a / s;
    const float y = b / s;
    const float z = c / s;
    return s * std::sqrt((x * x + y * y) + z * z);
}

static inline void qefReset(float* data, U* counts, U id, float cx = 0.0f, float cy = 0.0f, float cz = 0.0f) {
    float* b = data + static_cast<size_t>(id) * kQefStride;
    std::fill_n(b, kQefStride, 0.0f);
    b[13] = cx;
    b[14] = cy;
    b[15] = cz;
    counts[id] = 0u;
}

static inline void qefAppendRow(float* data, size_t base, float work[4]) {
    for (U k = 0u; k < 4u; ++k) {
        const float below = work[k];
        if (below == 0.0f) continue;
        const size_t idx = base + kQefRowStart[k];
        const float diag = data[idx];
        const float rad = qhypot2(diag, below);
        const float c = diag / rad;
        const float s = below / rad;
        data[idx] = rad;
        work[k] = 0.0f;
        for (U j = k + 1u; j < 4u; ++j) {
            const size_t e = idx + (j - k);
            const float top = data[e];
            const float bot = work[j];
            data[e] = c * top + s * bot;
            work[j] = c * bot - s * top;
        }
    }
}

static inline bool qefAddPlane(float* data, U* counts, U id,
                               float px, float py, float pz,
                               float nx, float ny, float nz,
                               float work[4]) {
    if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz) ||
        !std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz) ||
        (nx == 0.0f && ny == 0.0f && nz == 0.0f)) {
        return false;
    }
    const size_t b = static_cast<size_t>(id) * kQefStride;
    const float x = px - data[b + 13];
    const float y = py - data[b + 14];
    const float z = pz - data[b + 15];
    const U cnt = counts[id] + 1u;
    if (cnt == 1u) {
        data[b + 10] = x;
        data[b + 11] = y;
        data[b + 12] = z;
    } else {
        const float fcnt = static_cast<float>(cnt);
        data[b + 10] = data[b + 10] + (x - data[b + 10]) / fcnt;
        data[b + 11] = data[b + 11] + (y - data[b + 11]) / fcnt;
        data[b + 12] = data[b + 12] + (z - data[b + 12]) / fcnt;
    }
    counts[id] = cnt;
    work[0] = nx;
    work[1] = ny;
    work[2] = nz;
    work[3] = (nx * x + ny * y) + nz * z;
    qefAppendRow(data, b, work);
    return true;
}

static inline void qefMerge(float* dstData, U* dstCounts, U dstId,
                            const float* srcData, const U* srcCounts, U srcId,
                            float work[4]) {
    const U sCnt = srcCounts[srcId];
    if (sCnt == 0u) return;
    const U dCnt = dstCounts[dstId];
    const U64 total64 = static_cast<U64>(dCnt) + static_cast<U64>(sCnt);
    if (total64 > 0xFFFFFFFFull) return;
    const U total = static_cast<U>(total64);
    const size_t dst = static_cast<size_t>(dstId) * kQefStride;
    const size_t src = static_cast<size_t>(srcId) * kQefStride;
    const float dx = srcData[src + 13] - dstData[dst + 13];
    const float dy = srcData[src + 14] - dstData[dst + 14];
    const float dz = srcData[src + 15] - dstData[dst + 15];
    const float mx = srcData[src + 10] + dx;
    const float my = srcData[src + 11] + dy;
    const float mz = srcData[src + 12] + dz;
    if (dCnt == 0u) {
        dstData[dst + 10] = mx;
        dstData[dst + 11] = my;
        dstData[dst + 12] = mz;
    } else {
        const float w = static_cast<float>(sCnt) / static_cast<float>(total);
        dstData[dst + 10] = dstData[dst + 10] + w * (mx - dstData[dst + 10]);
        dstData[dst + 11] = dstData[dst + 11] + w * (my - dstData[dst + 11]);
        dstData[dst + 12] = dstData[dst + 12] + w * (mz - dstData[dst + 12]);
    }
    dstCounts[dstId] = total;
    for (U r = 0u; r < 4u; ++r) {
        work[0] = work[1] = work[2] = work[3] = 0.0f;
        const size_t rb = src + kQefRowStart[r];
        for (U c = r; c < 4u; ++c) work[c] = srcData[rb + (c - r)];
        if (r < 3u) {
            work[3] = work[3] + ((work[0] * dx + work[1] * dy) + work[2] * dz);
        }
        qefAppendRow(dstData, dst, work);
    }
}

static inline float qefEvaluate(const float* data, U id, float x, float y, float z) {
    const size_t b = static_cast<size_t>(id) * kQefStride;
    const float e0 = ((data[b] * x + data[b + 1] * y) + data[b + 2] * z) - data[b + 3];
    const float e1 = (data[b + 4] * y + data[b + 5] * z) - data[b + 6];
    const float e2 = data[b + 7] * z - data[b + 8];
    const float r33 = data[b + 9];
    return (e0 * e0 + e1 * e1) + (e2 * e2 + r33 * r33);
}

// Strict IEEE-754 float32 active-set bounded QR-QEF solver matching frame-unite-qef-wgsl.
static inline int qefSolveBounded(const float* data, U count, U id,
                                  float halfSize, float out[8], float relCutoff = 1.0e-5f) {
    if (count == 0u) {
        std::fill_n(out, 8, 0.0f);
        return 0;
    }
    const size_t base = static_cast<size_t>(id) * kQefStride;
    const float baseR[9] = {
        data[base],     data[base + 1], data[base + 2],
        0.0f,           data[base + 4], data[base + 5],
        0.0f,           0.0f,           data[base + 7]
    };
    const float baseB[3] = {data[base + 3], data[base + 6], data[base + 8]};
    const float mean[3]  = {data[base + 10], data[base + 11], data[base + 12]};

    float scale = 0.0f;
    for (U r = 0u; r < 3u; ++r) {
        const U k = r * 3u;
        const float rs = (std::fabs(baseR[k]) + std::fabs(baseR[k + 1])) + std::fabs(baseR[k + 2]);
        scale = std::max(scale, std::max(std::fabs(baseB[r]), rs * halfSize));
    }
    const float noise = kQefEightEps * scale;
    const float absTie = noise * noise;

    bool hasBest = false;
    float bestErr = std::numeric_limits<float>::infinity();
    float bestDist = std::numeric_limits<float>::infinity();
    float bestPos[3] = {0.0f, 0.0f, 0.0f};
    int rank = 0;
    float sigmaMax = 0.0f, sigmaMin = 0.0f;

    float A[9], V[9], rhs[3], sigma[3], cand[3], delta[3];
    auto cdot = [&A](U p, U q) -> float {
        return (A[p] * A[q] + A[3u + p] * A[3u + q]) + A[6u + p] * A[6u + q];
    };

    for (U active = 0u; active < 27u; ++active) {
        const U sx = active % 3u;
        const U sy = (active / 3u) % 3u;
        const U sz = active / 9u;
        cand[0] = (sx == 0u) ? mean[0] : (sx == 1u ? -halfSize : halfSize);
        cand[1] = (sy == 0u) ? mean[1] : (sy == 1u ? -halfSize : halfSize);
        cand[2] = (sz == 0u) ? mean[2] : (sz == 1u ? -halfSize : halfSize);
        for (U r = 0u; r < 3u; ++r) {
            const U k = r * 3u;
            A[k]     = (sx == 0u) ? baseR[k]     : 0.0f;
            A[k + 1] = (sy == 0u) ? baseR[k + 1] : 0.0f;
            A[k + 2] = (sz == 0u) ? baseR[k + 2] : 0.0f;
            rhs[r] = baseB[r] - ((baseR[k] * cand[0] + baseR[k + 1] * cand[1]) + baseR[k + 2] * cand[2]);
        }
        std::fill_n(V, 9, 0.0f);
        V[0] = V[4] = V[8] = 1.0f;
        for (U sweep = 0u; sweep < 16u; ++sweep) {
            bool changed = false;
            for (U p = 0u; p < 2u; ++p) {
                for (U q = p + 1u; q < 3u; ++q) {
                    const float al = cdot(p, p);
                    const float be = cdot(q, q);
                    if (al == 0.0f || be == 0.0f) continue;
                    const float ga = cdot(p, q);
                    const float lim = kQefOrthoTol * (std::sqrt(al) * std::sqrt(be));
                    if (std::fabs(ga) <= lim) continue;
                    const float de = (be - al) * 0.5f;
                    const float den = std::fabs(de) + qhypot2(de, ga);
                    const float mag = std::fabs(ga) / den;
                    const float tanV = (de == 0.0f) ? 1.0f : (((de > 0.0f) == (ga > 0.0f)) ? mag : -mag);
                    const float c = 1.0f / std::sqrt(1.0f + tanV * tanV);
                    const float s = c * tanV;
                    for (U r = 0u; r < 3u; ++r) {
                        const U ap = r * 3u + p, aq = r * 3u + q;
                        const float ax = A[ap], ay = A[aq];
                        A[ap] = c * ax - s * ay;
                        A[aq] = s * ax + c * ay;
                        const float vx = V[ap], vy = V[aq];
                        V[ap] = c * vx - s * vy;
                        V[aq] = s * vx + c * vy;
                    }
                    changed = true;
                }
            }
            if (!changed) break;
        }
        float sMax = 0.0f;
        for (U col = 0u; col < 3u; ++col) {
            const float s = qhypot3(A[col], A[3u + col], A[6u + col]);
            sigma[col] = s;
            sMax = std::max(sMax, s);
        }
        delta[0] = delta[1] = delta[2] = 0.0f;
        int fRank = 0;
        if (sMax > 0.0f) {
            const float cut = relCutoff * sMax;
            for (U col = 0u; col < 3u; ++col) {
                const float s = sigma[col];
                if (s == 0.0f || s < cut) continue;
                ++fRank;
                const float proj = ((A[col] / s) * rhs[0] + (A[3u + col] / s) * rhs[1]) + (A[6u + col] / s) * rhs[2];
                const float coef = proj / s;
                for (U r = 0u; r < 3u; ++r) {
                    delta[r] = delta[r] + V[r * 3u + col] * coef;
                }
            }
        }
        if (active == 0u) {
            rank = fRank;
            sigmaMax = std::max({sigma[0], sigma[1], sigma[2]});
            sigmaMin = std::min({sigma[0], sigma[1], sigma[2]});
        }
        if (sx == 0u) cand[0] = cand[0] + delta[0];
        if (sy == 0u) cand[1] = cand[1] + delta[1];
        if (sz == 0u) cand[2] = cand[2] + delta[2];
        const float x = cand[0], y = cand[1], z = cand[2];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
            std::fabs(x) > halfSize || std::fabs(y) > halfSize || std::fabs(z) > halfSize) {
            continue;
        }
        const float err = qefEvaluate(data, id, x, y, z);
        if (!std::isfinite(err)) continue;
        const float dx = x - mean[0], dy = y - mean[1], dz = z - mean[2];
        const float dist = (dx * dx + dy * dy) + dz * dz;
        bool take = !hasBest;
        if (!take) {
            const float tie = absTie + kQefEightEps * std::max(err, bestErr);
            take = (err < bestErr - tie) || (std::fabs(err - bestErr) <= tie && dist < bestDist);
        }
        if (take) {
            hasBest = true;
            bestErr = err;
            bestDist = dist;
            bestPos[0] = x;
            bestPos[1] = y;
            bestPos[2] = z;
        }
        if (active == 0u && hasBest) break;
    }
    if (!hasBest || !std::isfinite(bestErr)) {
        std::fill_n(out, 8, 0.0f);
        return -1;
    }
    out[0] = bestPos[0];
    out[1] = bestPos[1];
    out[2] = bestPos[2];
    out[3] = bestErr;
    out[4] = std::sqrt(bestErr / static_cast<float>(count));
    out[5] = sigmaMax;
    out[6] = sigmaMin;
    out[7] = static_cast<float>(rank);
    return rank;
}

static inline U64 packEdgeKey(U u, U v) {
    return u < v ? ((static_cast<U64>(u) << 32) | static_cast<U64>(v))
                 : ((static_cast<U64>(v) << 32) | static_cast<U64>(u));
}

static inline U hashU64(U64 k) {
    U lo = static_cast<U>(k);
    U hi = static_cast<U>(k >> 32);
    U h = (lo + 1u) * 0x9e3779b1u ^ (hi + 1u) * 0x85ebca6bu;
    h = (h ^ (h >> 16)) * 0x7feb352du;
    return h ^ (h >> 15);
}

static inline U64 encodeCell(int x, int y, int z) {
    return static_cast<U64>(static_cast<U>(x) & 0xFFFFFu) |
           (static_cast<U64>(static_cast<U>(y) & 0xFFFFFu) << 20) |
           (static_cast<U64>(static_cast<U>(z) & 0xFFFFFu) << 40);
}

static inline U64 encodeAxisCoord(U axis, int x, int y, int z) {
    return (static_cast<U64>(axis & 3u) << 60) | encodeCell(x, y, z);
}

struct HermiteStore {
    static constexpr U64 kEmpty = ~U64(0);
    size_t cap = 65536;
    size_t mask = 65535;
    size_t size = 0;
    std::vector<U64> keys;
    std::vector<float> tVals;
    std::vector<U> nWords;

    HermiteStore() : keys(cap, kEmpty), tVals(cap, 0.0f), nWords(cap, 0u) {}

    void clear() {
        size = 0;
        std::fill(keys.begin(), keys.end(), kEmpty);
    }

    static constexpr U64 entryBytes = sizeof(U64) + sizeof(float) + sizeof(U);
    bool rehash(U64 fieldBytes) {
        const size_t oCap = cap;
        // getSlot returns int. Retain both tables until all crossings are copied.
        if (U64(cap) * 2 > U64(INT32_MAX) + 1 ||
            fieldBytes + U64(cap) * 3 * entryBytes > ExpansionBudget::available()) return false;
        auto oKeys = std::move(keys);
        auto oT = std::move(tVals);
        auto oN = std::move(nWords);
        cap = oCap * 2;
        mask = cap - 1;
        keys.assign(cap, kEmpty);
        tVals.assign(cap, 0.0f);
        nWords.assign(cap, 0u);
        for (size_t i = 0; i < oCap; ++i) {
            if (oKeys[i] != kEmpty) {
                const U64 k = oKeys[i];
                size_t slot = hashU64(k) & mask;
                while (keys[slot] != kEmpty) slot = (slot + 1) & mask;
                keys[slot] = k;
                tVals[slot] = oT[i];
                nWords[slot] = oN[i];
            }
        }
        return true;
    }

    bool put(U axis, int x, int y, int z, float frac, U normWord, U64 fieldBytes) {
        if ((U64(size) + 1) * 10 >= U64(cap) * 6 && !rehash(fieldBytes)) return false;
        const U64 k = encodeAxisCoord(axis, x, y, z);
        size_t slot = hashU64(k) & mask;
        while (keys[slot] != kEmpty && keys[slot] != k) slot = (slot + 1) & mask;
        if (keys[slot] == kEmpty) {
            keys[slot] = k;
            tVals[slot] = frac;
            nWords[slot] = normWord;
            ++size;
        } else if ((normWord >> 24) >= (nWords[slot] >> 24)) {
            tVals[slot] = frac;
            nWords[slot] = normWord;
        }
        return true;
    }

    bool ingestSlab(const U* u32, U wordCount, U64 fieldBytes) {
        if (wordCount % 3) return false;
        for (U i = 0u; i < wordCount; i += 3u) {
            const U w0 = u32[i], w1 = u32[i + 1u], w2 = u32[i + 2u];
            const int gx = static_cast<int>(w0 & 0x7FFFu);
            const int gy = static_cast<int>((w0 >> 15) & 0x7FFFu);
            const U axis = w0 >> 30;
            const int rawFrac = static_cast<int>(w1 & 0xFFFFu) - 1;
            const float frac = std::clamp(static_cast<float>(static_cast<double>(rawFrac) / 65534.0), 0.0f, 1.0f);
            const int gz = static_cast<int>(w1 >> 16);
            if (!put(axis, gx, gy, gz, frac, w2, fieldBytes)) return false;
        }
        return true;
    }

    int getSlot(U axis, int x, int y, int z) const {
        const U64 k = encodeAxisCoord(axis, x, y, z);
        size_t slot = hashU64(k) & mask;
        while (keys[slot] != kEmpty) {
            if (keys[slot] == k) return static_cast<int>(slot);
            slot = (slot + 1) & mask;
        }
        return -1;
    }
};

struct CellIndexMap {
    static constexpr U64 kEmpty = ~U64(0);
    size_t mask = 1023;
    std::vector<U64> keys;
    std::vector<int> vals;
    size_t count = 0;

    explicit CellIndexMap(size_t expected) {
        size_t c = 1024;
        while (c < expected * 2) c *= 2;
        mask = c - 1;
        keys.assign(c, kEmpty);
        vals.assign(c, -1);
    }

    void grow() {
        auto oK = std::move(keys);
        auto oV = std::move(vals);
        const size_t nCap = oK.size() * 2;
        mask = nCap - 1;
        keys.assign(nCap, kEmpty);
        vals.assign(nCap, -1);
        for (size_t i = 0; i < oK.size(); ++i) {
            if (oK[i] != kEmpty) {
                size_t s = hashU64(oK[i]) & mask;
                while (keys[s] != kEmpty) s = (s + 1) & mask;
                keys[s] = oK[i];
                vals[s] = oV[i];
            }
        }
    }

    int insert(int x, int y, int z, int val) {
        if ((count + 1) * 10 >= keys.size() * 7) grow();
        const U64 k = encodeCell(x, y, z);
        size_t slot = hashU64(k) & mask;
        while (keys[slot] != kEmpty && keys[slot] != k) slot = (slot + 1) & mask;
        if (keys[slot] == k) return vals[slot];
        ++count;
        keys[slot] = k;
        vals[slot] = val;
        return val;
    }

    int get(int x, int y, int z) const {
        if (x < 0 || y < 0 || z < 0) return -1;
        const U64 k = encodeCell(x, y, z);
        size_t slot = hashU64(k) & mask;
        while (keys[slot] != kEmpty) {
            if (keys[slot] == k) return vals[slot];
            slot = (slot + 1) & mask;
        }
        return -1;
    }
};

struct EdgeHit {
    double t = 0.5;
    float n[3] = {0.0f, 0.0f, 0.0f};
    bool direct = false;
};

static inline void decodeOct24(U code, float outN[3]) {
    const U ux = code & 4095u;
    const U uy = (code >> 12) & 4095u;
    double x = (static_cast<double>(ux) / 4095.0) * 2.0 - 1.0;
    double y = (static_cast<double>(uy) / 4095.0) * 2.0 - 1.0;
    const double z = 1.0 - std::abs(x) - std::abs(y);
    if (z < 0.0) {
        const double nx = (1.0 - std::abs(y)) * (x >= 0.0 ? 1.0 : -1.0);
        const double ny = (1.0 - std::abs(x)) * (y >= 0.0 ? 1.0 : -1.0);
        x = nx;
        y = ny;
    }
    const double inv = 1.0 / std::sqrt(x * x + y * y + z * z);
    outN[0] = static_cast<float>(x * inv);
    outN[1] = static_cast<float>(y * inv);
    outN[2] = static_cast<float>(z * inv);
}

static inline EdgeHit lookupHermiteEdge(const HermiteStore* store, const unite_field::Grid& field,
                                        U axis, int x, int y, int z, int sA, int sB) {
    EdgeHit hit{};
    const int slot = store ? store->getSlot(axis, x, y, z) : -1;
    if (slot >= 0) {
        const float t = store->tVals[static_cast<size_t>(slot)];
        float n[3];
        decodeOct24(store->nWords[static_cast<size_t>(slot)] & 0xFFFFFFu, n);
        const float dir = sA > 0 ? 1.0f : -1.0f;
        if (std::isfinite(t) && t >= 0.0f && t <= 1.0f &&
            std::isfinite(n[0] + n[1] + n[2]) && n[axis] * dir >= -0.25f) {
            hit.t = static_cast<double>(t);
            hit.n[0] = n[0]; hit.n[1] = n[1]; hit.n[2] = n[2];
            hit.direct = true;
            return hit;
        }
    }
    const double aAbs = std::abs(static_cast<double>(sA));
    const double bAbs = std::abs(static_cast<double>(sB));
    const double t = aAbs / (aAbs + bAbs);
    const double gx = static_cast<double>(x) + (axis == 0u ? t : 0.0);
    const double gy = static_cast<double>(y) + (axis == 1u ? t : 0.0);
    const double gz = static_cast<double>(z) + (axis == 2u ? t : 0.0);
    const double dx = field.sample(gx - 0.5, gy, gz) - field.sample(gx + 0.5, gy, gz);
    const double dy = field.sample(gx, gy - 0.5, gz) - field.sample(gx, gy + 0.5, gz);
    const double dz = field.sample(gx, gy, gz - 0.5) - field.sample(gx, gy, gz + 0.5);
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    hit.t = t;
    hit.direct = false;
    if (len > 1.0e-12) {
        hit.n[0] = static_cast<float>(dx / len);
        hit.n[1] = static_cast<float>(dy / len);
        hit.n[2] = static_cast<float>(dz / len);
    } else {
        hit.n[0] = hit.n[1] = hit.n[2] = 0.0f;
        hit.n[axis] = sA > 0 ? 1.0f : -1.0f;
    }
    return hit;
}

static constexpr uint8_t kEdgeCorners[24] = {0,1,2,3,4,5,6,7, 0,2,1,3,4,6,5,7, 0,4,1,5,2,6,3,7};
static constexpr uint8_t kFaceEdges[24]   = {0,5,1,4, 2,7,3,6, 0,9,2,8, 1,11,3,10, 4,10,6,8, 5,11,7,9};
static constexpr uint8_t kFaceCorners[24] = {0,1,3,2, 4,5,7,6, 0,1,5,4, 2,3,7,6, 0,2,6,4, 1,3,7,5};
static constexpr uint8_t kEdgeAxis[12]    = {0,0,0,0, 1,1,1,1, 2,2,2,2};
static constexpr uint8_t kEdgeStart[12]   = {0,2,4,6, 0,1,4,5, 0,1,2,3};

struct PendingHermite {
    std::vector<int> cxList, cyList, czList;
    std::unique_ptr<CellIndexMap> activeMap;
    U activeCells = 0u;
    std::vector<int> edgeVertices;
    std::vector<float> qefData;
    std::vector<U> qefCounts;
    std::vector<U> qefMeta;
    std::vector<uint8_t> compClass;
    std::vector<U> compCell;
    std::vector<float> compNorms;
    U vertexCount = 0u;
    U ambiguousFaces = 0u;
    U hermiteEdges = 0u;
    U directHits = 0u;
    U fallbackHits = 0u;
    double origin[3] = {0.0, 0.0, 0.0};
    double pitch = 1.0;
};

struct HermiteState {
    HermiteStore store;
    bool overflow = false;
    std::unique_ptr<PendingHermite> pending;
    // Scratch buffers returned to WASM/host for restore & relax prep:
    std::vector<int32_t> restoreBasePacked;
    std::vector<int32_t> restoreSmoothPacked;
    int restoreWorkingDims[3] = {0, 0, 0};
    std::vector<uint8_t> relaxClass;
    std::vector<uint8_t> relaxLocks;
    std::vector<int32_t> relaxPackedField;
    U relaxFreeVertices = 0u;
};

struct ManifoldReport {
    bool valid = false;
    U degenerateTriangles = 0u;
    U boundaryEdges = 0u;
    U nonManifoldEdges = 0u;
    U inconsistentWindingEdges = 0u;
    U badVertexLinks = 0u;
    double signedVolume = 0.0;
};

static inline ManifoldReport validateManifoldFast(const std::vector<float>& positions,
                                                  const std::vector<U>& indices,
                                                  bool allowDegenerate = false) {
    ManifoldReport rep{};
    const size_t nv = positions.size() / 3;
    const size_t nt = indices.size() / 3;
    if (nt == 0 || nv < 4) return rep;
    for (float v : positions) if (!std::isfinite(v)) return rep;

    size_t cap = 1024;
    while (cap < nt * 6) cap *= 2;
    const size_t mask = cap - 1;
    std::vector<U64> keys(cap, ~U64(0));
    std::vector<uint8_t> counts(cap, 0u);
    std::vector<int8_t> orients(cap, 0);
    std::vector<U> firstC(cap, 0u);
    std::vector<U> mate(nt * 3, 0u);
    auto nextC = [](U c) -> U { return (c % 3u == 2u) ? (c - 2u) : (c + 1u); };

    const double rx = positions[0], ry = positions[1], rz = positions[2];
    double sixVol = 0.0;
    U degenerateTriangles = 0u;
    for (size_t f = 0; f < nt; ++f) {
        const U a = indices[3 * f], b = indices[3 * f + 1], c = indices[3 * f + 2];
        if (a >= nv || b >= nv || c >= nv || a == b || b == c || c == a) return rep;
        const size_t p = static_cast<size_t>(a) * 3;
        const size_t q = static_cast<size_t>(b) * 3;
        const size_t r = static_cast<size_t>(c) * 3;
        const double ux = static_cast<double>(positions[q])     - static_cast<double>(positions[p]);
        const double uy = static_cast<double>(positions[q + 1]) - static_cast<double>(positions[p + 1]);
        const double uz = static_cast<double>(positions[q + 2]) - static_cast<double>(positions[p + 2]);
        const double vx = static_cast<double>(positions[r])     - static_cast<double>(positions[p]);
        const double vy = static_cast<double>(positions[r + 1]) - static_cast<double>(positions[p + 1]);
        const double vz = static_cast<double>(positions[r + 2]) - static_cast<double>(positions[p + 2]);
        const double nx = uy * vz - uz * vy;
        const double ny = uz * vx - ux * vz;
        const double nz = ux * vy - uy * vx;
        if (!(nx * nx + ny * ny + nz * nz > 0.0)) ++degenerateTriangles;
        sixVol += (static_cast<double>(positions[p]) - rx) * nx +
                  (static_cast<double>(positions[p + 1]) - ry) * ny +
                  (static_cast<double>(positions[p + 2]) - rz) * nz;
        const U vs[3] = {a, b, c};
        for (U j = 0u; j < 3u; ++j) {
            const U corner = static_cast<U>(3 * f + j);
            const U u = vs[j], v = vs[(j + 1u) % 3u];
            const U64 k = packEdgeKey(u, v);
            size_t h = hashU64(k) & mask;
            while (keys[h] != ~U64(0) && keys[h] != k) h = (h + 1) & mask;
            if (keys[h] == ~U64(0)) {
                keys[h] = k;
                firstC[h] = corner;
            } else if (counts[h] == 1u) {
                const U p0 = firstC[h];
                mate[p0] = corner + 1u;
                mate[corner] = p0 + 1u;
            }
            if (counts[h] < 255u) ++counts[h];
            orients[h] = static_cast<int8_t>(orients[h] + (u < v ? 1 : -1));
        }
    }
    U boundaryEdges = 0u, nonManifoldEdges = 0u, inconsistentWindingEdges = 0u, badVertexLinks = 0u;
    for (size_t i = 0; i < cap; ++i) {
        if (keys[i] != ~U64(0)) {
            if (counts[i] == 1u) ++boundaryEdges;
            else if (counts[i] != 2u) ++nonManifoldEdges;
            else if (orients[i] != 0) ++inconsistentWindingEdges;
        }
    }
    if (!boundaryEdges && !nonManifoldEdges && !inconsistentWindingEdges) {
        std::vector<uint8_t> seen(nt * 3, 0u);
        std::vector<uint8_t> fan(nv, 0u);
        for (size_t i = 0; i < nt * 3; ++i) {
            if (!seen[i]) {
                const U v = indices[i];
                if (fan[v]) { ++badVertexLinks; break; }
                fan[v] = 1u;
                U c = static_cast<U>(i);
                do {
                    seen[c] = 1u;
                    c = nextC(mate[c] - 1u);
                } while (!seen[c]);
            }
        }
    }
    rep.degenerateTriangles = degenerateTriangles;
    rep.boundaryEdges = boundaryEdges;
    rep.nonManifoldEdges = nonManifoldEdges;
    rep.inconsistentWindingEdges = inconsistentWindingEdges;
    rep.badVertexLinks = badVertexLinks;
    rep.signedVolume = sixVol / 6.0;
    rep.valid = (!((!allowDegenerate && degenerateTriangles) || boundaryEdges || nonManifoldEdges ||
                   inconsistentWindingEdges || badVertexLinks || !(sixVol > 0.0)));
    return rep;
}

struct MdcMesh {
    std::vector<float> positions;
    std::vector<U> indices;
    std::vector<uint8_t> vertexClass;
    U merges = 0u;
    U maxLevelUsed = 0u;
    U collapsed = 0u;
};

static inline bool repairTinyEdgesFast(MdcMesh& mesh, double tol, double degenTol) {
    const auto& p = mesh.positions;
    const size_t nt = mesh.indices.size() / 3;
    const size_t nv = p.size() / 3;
    struct ShortEdge { U a, b; double d; };
    std::vector<ShortEdge> shorts;
    std::unordered_set<U64> seenShort;
    auto pushEdge = [&](U u, U v, double d) {
        const U lo = std::min(u, v), hi = std::max(u, v);
        const U64 k = packEdgeKey(lo, hi);
        if (seenShort.insert(k).second) shorts.push_back({lo, hi, d});
    };
    for (size_t f = 0; f < nt; ++f) {
        const U ia = mesh.indices[3 * f], ib = mesh.indices[3 * f + 1], ic = mesh.indices[3 * f + 2];
        bool triDegen = false;
        if (degenTol > tol) {
            const double ax = p[3 * ia], ay = p[3 * ia + 1], az = p[3 * ia + 2];
            const double ux = p[3 * ib] - ax, uy = p[3 * ib + 1] - ay, uz = p[3 * ib + 2] - az;
            const double vx = p[3 * ic] - ax, vy = p[3 * ic + 1] - ay, vz = p[3 * ic + 2] - az;
            const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            triDegen = !(nx * nx + ny * ny + nz * nz > 0.0);
        }
        const double lim = triDegen ? degenTol : tol;
        const U vs[3] = {ia, ib, ic};
        for (int j = 0; j < 3; ++j) {
            const U u = vs[j], v = vs[(j + 1) % 3];
            const double dx = static_cast<double>(p[3 * u]) - static_cast<double>(p[3 * v]);
            const double dy = static_cast<double>(p[3 * u + 1]) - static_cast<double>(p[3 * v + 1]);
            const double dz = static_cast<double>(p[3 * u + 2]) - static_cast<double>(p[3 * v + 2]);
            const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d <= lim) pushEdge(u, v, d);
        }
    }
    if (shorts.empty()) {
        return false;
    }
    std::stable_sort(shorts.begin(), shorts.end(), [](const ShortEdge& x, const ShortEdge& y) { return x.d < y.d; });
    std::vector<U> indices = mesh.indices;
    std::vector<uint8_t> classes = mesh.vertexClass.size() == nv ? mesh.vertexClass : std::vector<uint8_t>(nv, 2u);
    std::vector<uint8_t> alive(nt, 1u);
    std::vector<U> rep(nv);
    std::iota(rep.begin(), rep.end(), 0u);
    std::vector<std::vector<U>> vFaces(nv);
    for (size_t f = 0; f < nt; ++f) {
        vFaces[indices[3 * f]].push_back(static_cast<U>(f));
        vFaces[indices[3 * f + 1]].push_back(static_cast<U>(f));
        vFaces[indices[3 * f + 2]].push_back(static_cast<U>(f));
    }
    auto findRep = [&](U x) {
        while (rep[x] != x) { rep[x] = rep[rep[x]]; x = rep[x]; }
        return x;
    };
    auto triNormal = [&](U idxA, U idxB, U idxC) -> D {
        const double ax = p[3 * idxA], ay = p[3 * idxA + 1], az = p[3 * idxA + 2];
        const double ux = p[3 * idxB] - ax, uy = p[3 * idxB + 1] - ay, uz = p[3 * idxB + 2] - az;
        const double vx = p[3 * idxC] - ax, vy = p[3 * idxC + 1] - ay, vz = p[3 * idxC + 2] - az;
        return {uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx};
    };

    U collapsed = 0u;
    std::unordered_set<U> nbrA, nbrB;
    std::unordered_set<U64> linksA;
    for (size_t oi = 0; oi < shorts.size(); ++oi) {
        U a = findRep(shorts[oi].a);
        U b = findRep(shorts[oi].b);
        if (a == b) continue;
        if (classes[b] < classes[a]) std::swap(a, b);
        const double dx = static_cast<double>(p[3 * a]) - static_cast<double>(p[3 * b]);
        const double dy = static_cast<double>(p[3 * a + 1]) - static_cast<double>(p[3 * b + 1]);
        const double dz = static_cast<double>(p[3 * a + 2]) - static_cast<double>(p[3 * b + 2]);
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > tol && !(degenTol > tol && d <= degenTol)) continue;

        const auto& fA = vFaces[a];
        const auto& fB = vFaces[b];
        U opp[2] = {0u, 0u};
        U shared = 0u;
        bool badFace = false, sharedDegen = false;
        nbrA.clear(); nbrB.clear(); linksA.clear();
        for (U f : fA) {
            if (!alive[f]) continue;
            const U x = indices[3 * f], y = indices[3 * f + 1], z = indices[3 * f + 2];
            U o[2]; int oc = 0;
            if (x != a && oc < 2) o[oc++] = x;
            if (y != a && oc < 2) o[oc++] = y;
            if (z != a && oc < 2) o[oc++] = z;
            if (oc != 2 || (x != a && y != a && z != a)) { badFace = true; break; }
            nbrA.insert(o[0]); nbrA.insert(o[1]);
            linksA.insert(packEdgeKey(o[0], o[1]));
            if (o[0] == b || o[1] == b) {
                if (shared < 2u) opp[shared] = (o[0] == b) ? o[1] : o[0];
                ++shared;
                const D nf = triNormal(x, y, z);
                if (!(dot(nf, nf) > 0.0)) sharedDegen = true;
            }
        }
        if (badFace || shared != 2u || opp[0] == opp[1]) continue;
        if (!(d <= tol || (sharedDegen && d <= degenTol))) continue;

        bool badLink = false;
        for (U f : fB) {
            if (!alive[f]) continue;
            const U x = indices[3 * f], y = indices[3 * f + 1], z = indices[3 * f + 2];
            U o[2]; int oc = 0;
            if (x != b && oc < 2) o[oc++] = x;
            if (y != b && oc < 2) o[oc++] = y;
            if (z != b && oc < 2) o[oc++] = z;
            if (oc != 2 || (x != b && y != b && z != b)) { badLink = true; break; }
            nbrB.insert(o[0]); nbrB.insert(o[1]);
            if (linksA.find(packEdgeKey(o[0], o[1])) != linksA.end()) { badLink = true; break; }
        }
        if (badLink) continue;

        U commonCnt = 0u;
        for (U v : nbrA) if (v != b && nbrB.find(v) != nbrB.end()) ++commonCnt;
        if (commonCnt != 2u || nbrB.find(opp[0]) == nbrB.end() || nbrB.find(opp[1]) == nbrB.end()) continue;

        auto canCollapse = [&](U dst, U src) -> bool {
            if (!sharedDegen && classes[src] == 0u && d > 1.0e-5) return false;
            for (U f : vFaces[src]) {
                if (!alive[f]) continue;
                const U oa = indices[3 * f], ob = indices[3 * f + 1], oc = indices[3 * f + 2];
                const U x = (oa == src) ? dst : oa;
                const U y = (ob == src) ? dst : ob;
                const U z = (oc == src) ? dst : oc;
                if (x == y || y == z || z == x) continue;
                const D n0 = triNormal(oa, ob, oc);
                const D n1 = triNormal(x, y, z);
                const double l0 = dot(n0, n0), l1 = dot(n1, n1);
                if (l0 == 0.0 && l1 == 0.0) continue;
                if (l0 == 0.0) return false;
                if (dot(n0, n1) <= 0.0) return false;
            }
            return true;
        };

        U dst = a, src = b;
        if (!canCollapse(dst, src)) {
            if (sharedDegen && canCollapse(b, a)) { dst = b; src = a; }
            else continue;
        }
        auto& fDst = vFaces[dst];
        auto& fSrc = vFaces[src];
        for (U f : fSrc) {
            if (!alive[f]) continue;
            for (int k = 0; k < 3; ++k) if (indices[3 * f + k] == src) indices[3 * f + k] = dst;
            const U x = indices[3 * f], y = indices[3 * f + 1], z = indices[3 * f + 2];
            if (x == y || y == z || z == x) alive[f] = 0u;
            else fDst.push_back(f);
        }
        fSrc.clear();
        rep[src] = dst;
        classes[dst] = std::min(classes[dst], classes[src]);
        ++collapsed;
    }

    if (collapsed == 0u) {
        return false;
    }

    std::vector<U> cand;
    cand.reserve(nt * 3);
    for (size_t f = 0; f < nt; ++f) {
        if (alive[f]) {
            cand.push_back(indices[3 * f]);
            cand.push_back(indices[3 * f + 1]);
            cand.push_back(indices[3 * f + 2]);
        }
    }
    if (!validateManifoldFast(p, cand, true).valid) {
        return false;
    }

    std::vector<int> map(nv, -1);
    U c = 0u;
    for (U idx : cand) if (map[idx] < 0) map[idx] = static_cast<int>(c++);
    MdcMesh out{};
    out.positions.resize(static_cast<size_t>(c) * 3);
    out.vertexClass.resize(c);
    out.indices.resize(cand.size());
    for (size_t o = 0; o < nv; ++o) {
        if (map[o] >= 0) {
            const U v = static_cast<U>(map[o]);
            out.positions[3 * v]     = p[3 * o];
            out.positions[3 * v + 1] = p[3 * o + 1];
            out.positions[3 * v + 2] = p[3 * o + 2];
            out.vertexClass[v] = classes[o];
        }
    }
    for (size_t i = 0; i < cand.size(); ++i) out.indices[i] = static_cast<U>(map[cand[i]]);
    out.merges = mesh.merges;
    out.maxLevelUsed = mesh.maxLevelUsed;
    out.collapsed = collapsed;
    mesh = std::move(out);
    return true;
}

static inline U repairDegenerateTrisFast(const std::vector<float>& positions, std::vector<U>& indices) {
    const size_t nt = indices.size() / 3;
    U fixed = 0u;
    auto nextC = [](U c) -> U { return (c % 3u == 2u) ? (c - 2u) : (c + 1u); };
    auto prevC = [](U c) -> U { return (c % 3u == 0u) ? (c + 2u) : (c - 1u); };
    auto triN = [&](U a, U b, U c) -> D {
        const double ax = positions[3 * a], ay = positions[3 * a + 1], az = positions[3 * a + 2];
        const double ux = positions[3 * b] - ax, uy = positions[3 * b + 1] - ay, uz = positions[3 * b + 2] - az;
        const double vx = positions[3 * c] - ax, vy = positions[3 * c + 1] - ay, vz = positions[3 * c + 2] - az;
        return {uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx};
    };

    // An accepted flip replaces a degenerate face and its neighbor with
    // two non-degenerate faces. The number of degenerate faces decreases.
    for (;;) {
        bool anyDegen = false;
        for (size_t f = 0; f < nt; ++f) {
            const D n = triN(indices[3 * f], indices[3 * f + 1], indices[3 * f + 2]);
            if (!(dot(n, n) > 0.0)) { anyDegen = true; break; }
        }
        if (!anyDegen) break;

        size_t cap = 1024;
        while (cap < nt * 6) cap *= 2;
        const size_t mask = cap - 1;
        std::vector<U64> keys(cap, ~U64(0));
        std::vector<int> cA(cap, -1), cB(cap, -1);
        auto hasEdge = [&](U64 k) -> int {
            size_t s = hashU64(k) & mask;
            while (keys[s] != ~U64(0)) {
                if (keys[s] == k) return static_cast<int>(s);
                s = (s + 1) & mask;
            }
            return -1;
        };
        for (size_t f = 0; f < nt; ++f) {
            for (U j = 0u; j < 3u; ++j) {
                const U u = indices[3 * f + j], v = indices[3 * f + ((j + 1u) % 3u)];
                const U64 k = packEdgeKey(u, v);
                size_t s = hashU64(k) & mask;
                while (keys[s] != ~U64(0) && keys[s] != k) s = (s + 1) & mask;
                if (keys[s] == ~U64(0)) { keys[s] = k; cA[s] = static_cast<int>(3 * f + j); }
                else if (cB[s] < 0) cB[s] = static_cast<int>(3 * f + j);
            }
        }
        std::vector<uint8_t> lockedF(nt, 0u);
        U flippedPass = 0u;
        for (size_t f = 0; f < nt; ++f) {
            if (lockedF[f]) continue;
            const U a = indices[3 * f], b = indices[3 * f + 1], c = indices[3 * f + 2];
            const D nF = triN(a, b, c);
            if (dot(nF, nF) > 0.0) continue;
            int bestJ = -1;
            double bestL2 = -1.0;
            for (int j = 0; j < 3; ++j) {
                const U u = indices[3 * f + j], v = indices[3 * f + ((j + 1) % 3)];
                const double dx = static_cast<double>(positions[3 * u]) - static_cast<double>(positions[3 * v]);
                const double dy = static_cast<double>(positions[3 * u + 1]) - static_cast<double>(positions[3 * v + 1]);
                const double dz = static_cast<double>(positions[3 * u + 2]) - static_cast<double>(positions[3 * v + 2]);
                const double l2 = dx * dx + dy * dy + dz * dz;
                if (l2 > bestL2) { bestL2 = l2; bestJ = j; }
            }
            if (bestJ < 0) continue;
            const U corner = static_cast<U>(3 * f + static_cast<size_t>(bestJ));
            const U u = indices[corner], v = indices[nextC(corner)], w = indices[prevC(corner)];
            const int slot = hasEdge(packEdgeKey(u, v));
            if (slot < 0 || cB[static_cast<size_t>(slot)] < 0) continue;
            const U mate = static_cast<U>(cA[static_cast<size_t>(slot)] == static_cast<int>(corner)
                                              ? cB[static_cast<size_t>(slot)]
                                              : cA[static_cast<size_t>(slot)]);
            const size_t g = mate / 3u;
            if (g == f || lockedF[g]) continue;
            const U mu = indices[mate], mv = indices[nextC(mate)], d = indices[prevC(mate)];
            if (mu != v || mv != u || d == w || hasEdge(packEdgeKey(w, d)) >= 0) continue;
            const D nG = triN(indices[3 * g], indices[3 * g + 1], indices[3 * g + 2]);
            const double lg2 = dot(nG, nG);
            const D n0 = triN(u, d, w), n1 = triN(d, v, w);
            const double l0 = dot(n0, n0), l1 = dot(n1, n1);
            if (!(l0 > 0.0 && l1 > 0.0)) continue;
            if (lg2 > 0.0 ? (dot(n0, nG) <= 0.0 || dot(n1, nG) <= 0.0) : (dot(n0, n1) <= 0.0)) continue;
            indices[3 * f] = u; indices[3 * f + 1] = d; indices[3 * f + 2] = w;
            indices[3 * g] = d; indices[3 * g + 1] = v; indices[3 * g + 2] = w;
            lockedF[f] = 1u; lockedF[g] = 1u;
            ++flippedPass;
            ++fixed;
        }
        if (flippedPass == 0u) break;
    }
    return fixed;
}

static inline bool collectLeafEdges(const PendingHermite& pending, const unite_field::Grid& raw,
                                    const HermiteStore* store,
                                    std::vector<int>& outQuads, std::vector<float>& outNormals, U& outQCount) {
    const U activeCells = pending.activeCells;
    // Four incident cells share each crossing. Append only complete rings.
    outQuads.reserve(pending.hermiteEdges);
    outNormals.reserve(pending.hermiteEdges / 4u * 3u);
    auto getV = [&](int x, int y, int z, int e) -> int {
        const int ai = pending.activeMap->get(x, y, z);
        return ai < 0 ? -1 : pending.edgeVertices[static_cast<size_t>(ai) * 12u + static_cast<size_t>(e)];
    };
    for (U ai = 0u; ai < activeCells; ++ai) {
        const int x = pending.cxList[ai], y = pending.cyList[ai], z = pending.czList[ai];
        for (U axis = 0u; axis < 3u; ++axis) {
            const int dx = axis == 0u ? 1 : 0;
            const int dy = axis == 1u ? 1 : 0;
            const int dz = axis == 2u ? 1 : 0;
            const bool sA = raw.value(x, y, z) > 0;
            const bool sB = raw.value(x + dx, y + dy, z + dz) > 0;
            if (sA == sB) continue;
            int i0, i1, i2, i3;
            if (axis == 0u) {
                i0 = getV(x, y - 1, z - 1, 3); i1 = getV(x, y, z - 1, 2);
                i2 = getV(x, y, z, 0);         i3 = getV(x, y - 1, z, 1);
            } else if (axis == 1u) {
                i0 = getV(x - 1, y, z - 1, 7); i1 = getV(x - 1, y, z, 5);
                i2 = getV(x, y, z, 4);         i3 = getV(x, y, z - 1, 6);
            } else {
                i0 = getV(x - 1, y - 1, z, 11); i1 = getV(x, y - 1, z, 10);
                i2 = getV(x, y, z, 8);          i3 = getV(x - 1, y, z, 9);
            }
            if (i0 < 0 || i1 < 0 || i2 < 0 || i3 < 0) return false;
            if (!sA) std::swap(i1, i3);
            outQuads.push_back(i0); outQuads.push_back(i1);
            outQuads.push_back(i2); outQuads.push_back(i3);
            const EdgeHit hit = lookupHermiteEdge(store, raw, axis, x, y, z, sA ? 1 : -1, sB ? 1 : -1);
            for (float component : hit.n) outNormals.push_back(component);
        }
    }
    const U qCount = static_cast<U>(outQuads.size() / 4u);
    outQCount = qCount;
    return true;
}

// A contractible group has one closed boundary. Each boundary vertex
// has two neighbors, so walking the cycle also checks connectivity.
struct MergeBoundary {
    struct Links { int a = -1, b = -1; };
    std::vector<Links> links;
    std::vector<int> touched;

    explicit MergeBoundary(U count) : links(count) {}
    void clear() {
        for (int v : touched) links[static_cast<size_t>(v)] = {};
        touched.clear();
    }
    bool connect(int v, int w) {
        auto& edge = links[static_cast<size_t>(v)];
        if (edge.a < 0) { touched.push_back(v); edge.a = w; }
        else if (edge.b < 0) edge.b = w;
        else return false;
        return true;
    }
    bool cycle() const {
        if (touched.size() < 3) return false;
        size_t visited = 0;
        int prev = -1, v = touched[0];
        do {
            const auto& e = links[static_cast<size_t>(v)];
            if (e.b < 0) return false;
            const int next = e.a == prev ? e.b : e.a;
            prev = v; v = next;
            ++visited;
        } while (v != touched[0]);
        return visited == touched.size();
    }
};

static inline bool clusterOctreeMDC(const PendingHermite& pending, const unite_field::Grid& raw,
                                    const HermiteStore* store, const float* solved,
                                    unsigned optimize, bool allowOctree, MdcMesh& out) {
    const U vertexCount = pending.vertexCount;
    const double pitch = pending.pitch;
    const double* origin = pending.origin;

    std::vector<int> quads;
    std::vector<float> edgeNormals;
    U qCount = 0u;
    if (!collectLeafEdges(pending, raw, store, quads, edgeNormals, qCount)) return false;

    std::vector<float> curPos(static_cast<size_t>(vertexCount) * 3u);
    for (U v = 0u; v < vertexCount; ++v) {
        const size_t qb = static_cast<size_t>(v) * kQefStride;
        const float px = pending.qefData[qb + 13];
        const float py = pending.qefData[qb + 14];
        const float pz = pending.qefData[qb + 15];
        curPos[3u * v]      = px + solved[8u * v];
        curPos[3u * v + 1u] = py + solved[8u * v + 1u];
        curPos[3u * v + 2u] = pz + solved[8u * v + 2u];
    }

    std::vector<int> rep(vertexCount);
    for (U i = 0u; i < vertexCount; ++i) rep[i] = static_cast<int>(i);
    auto findRep = [&](int x) -> int {
        while (rep[static_cast<size_t>(x)] != x) {
            rep[static_cast<size_t>(x)] = rep[static_cast<size_t>(rep[static_cast<size_t>(x)])];
            x = rep[static_cast<size_t>(x)];
        }
        return x;
    };

    const auto& classes = pending.compClass;
    U merges = 0u, maxLevelUsed = 0u;

    if (allowOctree) {
        // Each representative owns a stable chain of leaf ids. Splicing
        // two chains preserves their traversal order without copying faces.
        constexpr U end = ~U{0};
        std::vector<U> nextLeaf(vertexCount, end), tail(vertexCount);
        std::iota(tail.begin(), tail.end(), 0u);
        struct Combined {
            float data[kQefStride];
            U count;
            float normal[3];
        };
        std::vector<Combined> combined;
        std::vector<U> slot(vertexCount, end);
        auto normal = [&](U v) -> const float* {
            return slot[v] == end ? pending.compNorms.data() + 3u * v : combined[slot[v]].normal;
        };
        constexpr double kPi = 3.14159265358979323846;
        const double cosLim = optimize > 0u
            ? std::cos((4.0 + 10.0 * (static_cast<double>(optimize) / 100.0)) * kPi / 180.0)
            : std::cos(1.5 * kPi / 180.0);
        const double rmsTol = optimize > 0u
            ? pitch * std::max(0.008, 0.001 + 0.02 * (static_cast<double>(optimize) / 100.0))
            : pitch * 0.008;

        std::vector<U> vQuadsOffsets(static_cast<size_t>(vertexCount) + 1u, 0u);
        for (U q = 0u; q < qCount; ++q) {
            for (U k = 0u; k < 4u; ++k) ++vQuadsOffsets[static_cast<size_t>(quads[4u * q + k]) + 1u];
        }
        for (U v = 0u; v < vertexCount; ++v) vQuadsOffsets[v + 1u] += vQuadsOffsets[v];
        std::vector<U> vQuads(vQuadsOffsets[vertexCount]);
        std::vector<U> qCursor = vQuadsOffsets;
        for (U q = 0u; q < qCount; ++q) {
            for (U k = 0u; k < 4u; ++k) vQuads[qCursor[static_cast<size_t>(quads[4u * q + k])]++] = q;
        }

        float work[4];
        float sol[8];
        float scratchQef[kQefStride];
        U scratchCount[1];
        MergeBoundary boundary(vertexCount);
        std::vector<uint8_t> available(vertexCount);
        std::vector<U> nextBlock = std::move(qCursor);
        std::vector<U> gStamp(vertexCount), seenQuad(qCount), group, incQ;
        struct Block { U first, last; };
        std::vector<Block> blocks;
        U representatives = vertexCount;
        const U levels = std::bit_width(static_cast<U>(std::max({raw.size[0], raw.size[1], raw.size[2]}) - 1));
        for (U level = 1u; level <= levels; ++level) {
            blocks.clear();
            CellIndexMap blockMap(representatives / 4u);
            const float halfParent = static_cast<float>(pitch * 0.5 * static_cast<double>(1u << level));
            for (U v = 0u; v < vertexCount; ++v) {
                if (rep[v] != static_cast<int>(v) || classes[v] != 2u) continue;
                const U ai = pending.compCell[v];
                const auto id = static_cast<size_t>(blockMap.insert(
                    pending.cxList[ai] >> level, pending.cyList[ai] >> level, pending.czList[ai] >> level,
                    static_cast<int>(blocks.size())));
                if (id == blocks.size()) blocks.push_back({v, v});
                else { nextBlock[blocks[id].last] = v; blocks[id].last = v; }
                nextBlock[v] = end;
            }

            U levelMerges = 0u;
            std::fill(gStamp.begin(), gStamp.end(), end);
            std::fill(seenQuad.begin(), seenQuad.end(), end);
            for (const auto& block : blocks) {
                if (block.first == block.last) continue;
                for (U v = block.first; v != end; v = nextBlock[v]) available[v] = 1;
                for (U seed = block.first; seed != end; seed = nextBlock[seed]) {
                    if (!available[seed]) continue;
                    const U curGStamp = seed;
                    group.clear();
                    incQ.clear();
                    group.push_back(seed);
                    available[seed] = 0;
                    for (size_t h = 0; h < group.size(); ++h) {
                        const U v = group[h];
                        gStamp[v] = curGStamp;
                        for (U m = v; m != end; m = nextLeaf[m]) {
                            for (U i = vQuadsOffsets[m]; i < vQuadsOffsets[m + 1u]; ++i) {
                                const U q = vQuads[i];
                                if (seenQuad[q] == curGStamp) continue;
                                seenQuad[q] = curGStamp;
                                incQ.push_back(q);
                                for (U k = 0u; k < 4u; ++k) {
                                    const U w = static_cast<U>(findRep(quads[4u * q + k]));
                                    if (available[w]) { available[w] = 0; group.push_back(w); }
                                }
                            }
                        }
                    }
                    if (group.size() < 2) continue;
                    double anX = 0.0, anY = 0.0, anZ = 0.0;
                    for (U v : group) {
                        const float* n = normal(v);
                        anX += n[0]; anY += n[1]; anZ += n[2];
                    }
                    const double anLen = std::sqrt(anX * anX + anY * anY + anZ * anZ);
                    if (anLen < 1.0e-8) continue;
                    anX /= anLen; anY /= anLen; anZ /= anLen;
                    bool normBad = false;
                    for (U v : group) {
                        const float* n = normal(v);
                        if (n[0] * anX + n[1] * anY + n[2] * anZ < cosLim) {
                            normBad = true; break;
                        }
                    }
                    if (normBad) continue;

                    boundary.clear();
                    bool validDisk = true;
                    for (U q : incQ) {
                        const int r[4] = {
                            findRep(quads[4u * q]),     findRep(quads[4u * q + 1u]),
                            findRep(quads[4u * q + 2u]), findRep(quads[4u * q + 3u])
                        };
                        int ring[4]; int rLen = 0;
                        for (int k = 0; k < 4; ++k) if (r[k] != r[(k + 1) & 3]) ring[rLen++] = r[k];
                        if (rLen > 1 && ring[0] == ring[rLen - 1]) --rLen;
                        if (rLen < 3) continue;
                        for (int k = 0; k < rLen; ++k) {
                            const int a = ring[k], b = ring[(k + 1) % rLen];
                            if (gStamp[static_cast<size_t>(a)] != curGStamp &&
                                gStamp[static_cast<size_t>(b)] != curGStamp) {
                                if (!boundary.connect(a,b) || !boundary.connect(b,a)) {
                                    validDisk = false;
                                    break;
                                }
                            }
                        }
                        if (!validDisk) break;
                    }
                    if (!validDisk || !boundary.cycle()) continue;

                    const U ai0 = pending.compCell[group[0]];
                    const int step = 1 << level;
                    const int bx = (pending.cxList[ai0] >> level) * step;
                    const int by = (pending.cyList[ai0] >> level) * step;
                    const int bz = (pending.czList[ai0] >> level) * step;
                    const float mcx = static_cast<float>(origin[0] + (static_cast<double>(bx) + step * 0.5) * pitch);
                    const float mcy = static_cast<float>(origin[1] + (static_cast<double>(by) + step * 0.5) * pitch);
                    const float mcz = static_cast<float>(origin[2] + (static_cast<double>(bz) + step * 0.5) * pitch);
                    qefReset(scratchQef, scratchCount, 0u, mcx, mcy, mcz);
                    for (U v : group) {
                        if (slot[v] == end)
                            qefMerge(scratchQef, scratchCount, 0u, pending.qefData.data(), pending.qefCounts.data(), v, work);
                        else {
                            const auto& prev = combined[slot[v]];
                            qefMerge(scratchQef, scratchCount, 0u, prev.data, &prev.count, 0u, work);
                        }
                    }
                    const int rk = qefSolveBounded(scratchQef, scratchCount[0], 0u, halfParent, sol, 0.1f);
                    if (rk < 0 || !(static_cast<double>(sol[4]) <= rmsTol)) continue;

                    const float mx = mcx + sol[0], my = mcy + sol[1], mz = mcz + sol[2];
                    double gx0 = 1e30, gx1 = -1e30, gy0 = 1e30, gy1 = -1e30, gz0 = 1e30, gz1 = -1e30;
                    for (U v : group) {
                        const double vx = curPos[3u * v], vy = curPos[3u * v + 1u], vz = curPos[3u * v + 2u];
                        gx0 = std::min(gx0, vx); gx1 = std::max(gx1, vx);
                        gy0 = std::min(gy0, vy); gy1 = std::max(gy1, vy);
                        gz0 = std::min(gz0, vz); gz1 = std::max(gz1, vz);
                    }
                    const double padB = 0.05 * pitch;
                    if (mx < gx0 - padB || mx > gx1 + padB ||
                        my < gy0 - padB || my > gy1 + padB ||
                        mz < gz0 - padB || mz > gz1 + padB) continue;

                    bool planeBad = false;
                    for (U v : group) {
                        const double pd = std::abs((curPos[3u * v] - mx) * anX +
                                                   (curPos[3u * v + 1u] - my) * anY +
                                                   (curPos[3u * v + 2u] - mz) * anZ);
                        if (pd > rmsTol) { planeBad = true; break; }
                    }
                    if (planeBad) continue;

                    bool flipQ = false;
                    auto ptOf = [&](int u) -> D {
                        return u < 0 ? D{mx, my, mz}
                                     : D{curPos[3u * static_cast<size_t>(u)],
                                         curPos[3u * static_cast<size_t>(u) + 1u],
                                         curPos[3u * static_cast<size_t>(u) + 2u]};
                    };
                    auto triDot = [](D pa, D pb, D pc, double nx, double ny, double nz) -> double {
                        return ((pb.y - pa.y) * (pc.z - pa.z) - (pb.z - pa.z) * (pc.y - pa.y)) * nx +
                               ((pb.z - pa.z) * (pc.x - pa.x) - (pb.x - pa.x) * (pc.z - pa.z)) * ny +
                               ((pb.x - pa.x) * (pc.y - pa.y) - (pb.y - pa.y) * (pc.x - pa.x)) * nz;
                    };
                    const double minA = 1.0e-6 * pitch * pitch;
                    for (U q : incQ) {
                        int r[4];
                        for (int k = 0; k < 4; ++k) {
                            const int u = findRep(quads[4u * q + static_cast<U>(k)]);
                            r[k] = (gStamp[static_cast<size_t>(u)] == curGStamp) ? -1 : u;
                        }
                        int rng[4]; int rLen = 0;
                        for (int k = 0; k < 4; ++k) if (r[k] != r[(k + 1) & 3]) rng[rLen++] = r[k];
                        if (rLen > 1 && rng[0] == rng[rLen - 1]) --rLen;
                        if (rLen < 3) continue;
                        const double nx = edgeNormals[3u * q], ny = edgeNormals[3u * q + 1u], nz = edgeNormals[3u * q + 2u];
                        if (rLen == 3) {
                            if (!(triDot(ptOf(rng[0]), ptOf(rng[1]), ptOf(rng[2]), nx, ny, nz) > minA)) { flipQ = true; break; }
                        } else if (rLen == 4) {
                            const D p0 = ptOf(rng[0]), p1 = ptOf(rng[1]), p2 = ptOf(rng[2]), p3 = ptOf(rng[3]);
                            const bool ok02 = triDot(p0, p1, p2, nx, ny, nz) > minA && triDot(p0, p2, p3, nx, ny, nz) > minA;
                            const bool ok13 = triDot(p0, p1, p3, nx, ny, nz) > minA && triDot(p1, p2, p3, nx, ny, nz) > minA;
                            if (!ok02 && !ok13) { flipQ = true; break; }
                        }
                    }
                    if (flipQ) continue;

                    const U keepId = group[0];
                    curPos[3u * keepId] = mx; curPos[3u * keepId + 1u] = my; curPos[3u * keepId + 2u] = mz;
                    if (slot[keepId] == end) {
                        slot[keepId] = static_cast<U>(combined.size());
                        combined.emplace_back();
                    }
                    auto& current = combined[slot[keepId]];
                    current.normal[0] = static_cast<float>(anX);
                    current.normal[1] = static_cast<float>(anY);
                    current.normal[2] = static_cast<float>(anZ);
                    std::copy_n(scratchQef, kQefStride, current.data);
                    current.count = scratchCount[0];
                    for (U v : group) {
                        if (v != keepId) {
                            rep[v] = static_cast<int>(keepId);
                            nextLeaf[tail[keepId]] = v;
                            tail[keepId] = tail[v];
                            --representatives;
                        }
                    }
                    ++levelMerges;
                    ++merges;
                    maxLevelUsed = level;
                }
            }
            if (levelMerges == 0u) break;
        }
        for (U i = 0u; i < vertexCount; ++i) rep[i] = findRep(static_cast<int>(i));
    }

    std::vector<int> remap(vertexCount, -1);
    std::vector<float> outPos;
    std::vector<uint8_t> outCls;
    outPos.reserve(static_cast<size_t>(vertexCount) * 3u);
    outCls.reserve(vertexCount);
    auto getOutV = [&](int v) -> U {
        const U r = static_cast<U>(rep[static_cast<size_t>(v)]);
        if (remap[r] < 0) {
            remap[r] = static_cast<int>(outPos.size() / 3);
            outPos.push_back(curPos[3u * r]);
            outPos.push_back(curPos[3u * r + 1u]);
            outPos.push_back(curPos[3u * r + 2u]);
            outCls.push_back(classes[r]);
        }
        return static_cast<U>(remap[r]);
    };

    size_t liveQuads = 0;
    std::vector<uint8_t> rKind(qCount, 0u);
    std::vector<U> rVerts(static_cast<size_t>(qCount) * 4u, 0u);
    for (U q = 0u; q < qCount; ++q) {
        const int rs[4] = {
            rep[static_cast<size_t>(quads[4u * q])],
            rep[static_cast<size_t>(quads[4u * q + 1u])],
            rep[static_cast<size_t>(quads[4u * q + 2u])],
            rep[static_cast<size_t>(quads[4u * q + 3u])]
        };
        int ring[4]; int rLen = 0;
        for (int r : rs) if (rLen == 0 || ring[rLen - 1] != r) ring[rLen++] = r;
        if (rLen > 1 && ring[0] == ring[rLen - 1]) --rLen;
        if (rLen >= 3) ++liveQuads;
        if (rLen == 3) {
            rKind[q] = 3u;
            rVerts[4u * q] = getOutV(ring[0]);
            rVerts[4u * q + 1u] = getOutV(ring[1]);
            rVerts[4u * q + 2u] = getOutV(ring[2]);
        } else if (rLen == 4) {
            rKind[q] = 4u;
            rVerts[4u * q] = getOutV(ring[0]);
            rVerts[4u * q + 1u] = getOutV(ring[1]);
            rVerts[4u * q + 2u] = getOutV(ring[2]);
            rVerts[4u * q + 3u] = getOutV(ring[3]);
        }
    }

    size_t eCap = 1024;
    while (eCap < liveQuads * 8u) eCap *= 2;
    const size_t eMask = eCap - 1;
    std::vector<U64> eKeys(eCap, ~U64(0));
    auto edgeHas = [&](U u, U v) -> bool {
        const U64 k = packEdgeKey(u, v);
        size_t s = hashU64(k) & eMask;
        while (eKeys[s] != ~U64(0)) {
            if (eKeys[s] == k) return true;
            s = (s + 1) & eMask;
        }
        return false;
    };
    auto edgeAdd = [&](U u, U v) {
        const U64 k = packEdgeKey(u, v);
        size_t s = hashU64(k) & eMask;
        while (eKeys[s] != ~U64(0) && eKeys[s] != k) s = (s + 1) & eMask;
        eKeys[s] = k;
    };
    for (U q = 0u; q < qCount; ++q) {
        const U k = rKind[q];
        if (k == 0u) continue;
        const size_t b = static_cast<size_t>(q) * 4u;
        for (U j = 0u; j < k; ++j) edgeAdd(rVerts[b + j], rVerts[b + ((j + 1u) % k)]);
    }

    std::vector<U> indices;
    indices.reserve(liveQuads * 6u);
    auto crossDot = [&](U a, U b, U c, double nx, double ny, double nz) -> double {
        const double ax = outPos[3u * a], ay = outPos[3u * a + 1u], az = outPos[3u * a + 2u];
        const double ux = outPos[3u * b] - ax, uy = outPos[3u * b + 1u] - ay, uz = outPos[3u * b + 2u] - az;
        const double vx = outPos[3u * c] - ax, vy = outPos[3u * c + 1u] - ay, vz = outPos[3u * c + 2u] - az;
        return (uy * vz - uz * vy) * nx + (uz * vx - ux * vz) * ny + (ux * vy - uy * vx) * nz;
    };
    auto area2 = [&](U a, U b, U c) -> double {
        const double ax = outPos[3u * a], ay = outPos[3u * a + 1u], az = outPos[3u * a + 2u];
        const double ux = outPos[3u * b] - ax, uy = outPos[3u * b + 1u] - ay, uz = outPos[3u * b + 2u] - az;
        const double vx = outPos[3u * c] - ax, vy = outPos[3u * c + 1u] - ay, vz = outPos[3u * c + 2u] - az;
        const double cx = uy * vz - uz * vy, cy = uz * vx - ux * vz, cz = ux * vy - uy * vx;
        return cx * cx + cy * cy + cz * cz;
    };

    for (U q = 0u; q < qCount; ++q) {
        const U k = rKind[q];
        if (k == 0u) continue;
        const size_t b = static_cast<size_t>(q) * 4u;
        const U va = rVerts[b], vb = rVerts[b + 1u], vc = rVerts[b + 2u];
        if (k == 3u) {
            indices.push_back(va); indices.push_back(vb); indices.push_back(vc);
            continue;
        }
        const U vd = rVerts[b + 3u];
        if (va == vc || vb == vd) continue;
        const bool has02 = edgeHas(va, vc), has13 = edgeHas(vb, vd);
        if (has02 && has13) {
            const U vm = static_cast<U>(outPos.size() / 3);
            outPos.push_back(static_cast<float>((static_cast<double>(outPos[3u * va])     + outPos[3u * vb]     + outPos[3u * vc]     + outPos[3u * vd])     * 0.25));
            outPos.push_back(static_cast<float>((static_cast<double>(outPos[3u * va + 1]) + outPos[3u * vb + 1] + outPos[3u * vc + 1] + outPos[3u * vd + 1]) * 0.25));
            outPos.push_back(static_cast<float>((static_cast<double>(outPos[3u * va + 2]) + outPos[3u * vb + 2] + outPos[3u * vc + 2] + outPos[3u * vd + 2]) * 0.25));
            outCls.push_back(2u);
            const U fan[12] = {va, vb, vm, vb, vc, vm, vc, vd, vm, vd, va, vm};
            indices.insert(indices.end(), fan, fan + 12);
            continue;
        }
        bool use02;
        if (has02) use02 = false;
        else if (has13) use02 = true;
        else {
            const double nx = edgeNormals[3u * q], ny = edgeNormals[3u * q + 1u], nz = edgeNormals[3u * q + 2u];
            const double s02 = std::min(crossDot(va, vb, vc, nx, ny, nz), crossDot(va, vc, vd, nx, ny, nz));
            const double s13 = std::min(crossDot(va, vb, vd, nx, ny, nz), crossDot(vb, vc, vd, nx, ny, nz));
            const double a02 = std::min(area2(va, vb, vc), area2(va, vc, vd));
            const double a13 = std::min(area2(va, vb, vd), area2(vb, vc, vd));
            use02 = (!(a02 > 0.0) && (a13 > 0.0)) ? false : ((!(a13 > 0.0) && (a02 > 0.0)) ? true : (s02 >= s13));
        }
        if (use02) {
            edgeAdd(va, vc);
            const U tris[6] = {va, vb, vc, va, vc, vd};
            indices.insert(indices.end(), tris, tris + 6);
        } else {
            edgeAdd(vb, vd);
            const U tris[6] = {va, vb, vd, vb, vc, vd};
            indices.insert(indices.end(), tris, tris + 6);
        }
    }
    out.positions = std::move(outPos);
    out.indices = std::move(indices);
    out.vertexClass = std::move(outCls);
    out.merges = merges;
    out.maxLevelUsed = maxLevelUsed;
    out.collapsed = 0u;
    return true;
}

} // namespace unite_mdc

static U64 rawGridBytes(const unite_field::Grid& raw) {
    return U64(raw.map.capacity()) * sizeof(int) + U64(raw.bricks.capacity()) * sizeof(raw.bricks.front()) +
           U64(raw.bricks.size()) * sizeof(unite_field::Grid::Brick);
}

void volume_ingest_hermite(Volume* v, const U* words, U wordCount, int overflow) {
    if (!v) return;
    if (!v->hermite) v->hermite = std::make_unique<unite_mdc::HermiteState>();
    if (overflow) v->hermite->overflow = true;
    if (words && wordCount >= 3u && !v->hermite->overflow) {
        if (!v->hermite->store.ingestSlab(words, wordCount, rawGridBytes(v->raw))) v->hermite->overflow = true;
    }
}

int volume_hermite_overflow(const Volume* v) {
    return (v && v->hermite && v->hermite->overflow) ? 1 : 0;
}

U prepare_hermite(Volume* v, double ox, double oy, double oz, double pitch) {
    if (!v) return 0u;
    if (!v->hermite) v->hermite = std::make_unique<unite_mdc::HermiteState>();
    if (v->hermite->overflow) return 0u;
    v->hermite->pending.reset();

    const auto& raw = v->raw;
    const int nx = raw.size[0], ny = raw.size[1], nz = raw.size[2];
    const int tx = raw.tiles[0], ty = raw.tiles[1], tz = raw.tiles[2];

    // Per active cell, allow two coordinate arrays during growth, twelve
    // edge IDs and the open-addressed cell map including rehashing.
    constexpr U64 cellBytes = (2 * 3 + 12) * sizeof(int) + 5 * (sizeof(U64) + sizeof(int));
    constexpr U64 vertexBytes = (unite_mdc::kQefStride + 3) * sizeof(float) + (1 + 4 + 1) * sizeof(U) + 1;
    ExpansionBudget budget{ExpansionBudget::available()};
    if (!budget.take(rawGridBytes(raw) + U64(v->hermite->store.cap) * unite_mdc::HermiteStore::entryBytes)) return 0;
    const U64 maxCells = std::min<U64>(INT32_MAX / 12, budget.remaining / (cellBytes + vertexBytes));
    auto pend = std::make_unique<unite_mdc::PendingHermite>();
    pend->origin[0] = ox; pend->origin[1] = oy; pend->origin[2] = oz;
    pend->pitch = pitch;
    pend->activeMap = std::make_unique<unite_mdc::CellIndexMap>(
        static_cast<size_t>(std::min<U64>({262144, U64(raw.bricks.size()) * 64 + 4096, maxCells})));

    for (int bz = 0; bz < tz; ++bz) {
        for (int by = 0; by < ty; ++by) {
            for (int bx = 0; bx < tx; ++bx) {
                if (!raw.different(bx * 8, by * 8, bz * 8, 8, 1)) continue;
                const int z0 = bz * 8, z1 = std::min(nz - 1, z0 + 8);
                const int y0 = by * 8, y1 = std::min(ny - 1, y0 + 8);
                const int x0 = bx * 8, x1 = std::min(nx - 1, x0 + 8);
                for (int z = z0; z < z1; ++z) {
                    for (int y = y0; y < y1; ++y) {
                        for (int x = x0; x < x1; ++x) {
                            int inside = 0;
                            for (int c = 0; c < 8; ++c) {
                                if (raw.value(x + (c & 1), y + ((c >> 1) & 1), z + (c >> 2)) > 0) ++inside;
                            }
                            if (inside > 0 && inside < 8) {
                                const U ai = static_cast<U>(pend->cxList.size());
                                if (ai >= maxCells) return 0u;
                                pend->activeMap->insert(x, y, z, static_cast<int>(ai));
                                pend->cxList.push_back(x);
                                pend->cyList.push_back(y);
                                pend->czList.push_back(z);
                            }
                        }
                    }
                }
            }
        }
    }
    const U activeCells = static_cast<U>(pend->cxList.size());
    if (activeCells == 0u) return 0u;
    pend->activeCells = activeCells;

    if (!budget.take(activeCells * cellBytes)) return 0;
    size_t capV = 0;
    auto resizeVertices = [&](U64 n) {
        // Account for the old data while the largest array is reallocated.
        if (n > INT32_MAX || n * vertexBytes + U64(capV) * unite_mdc::kQefStride * sizeof(float) > budget.remaining)
            return false;
        capV = static_cast<size_t>(n);
        pend->qefData.resize(capV * unite_mdc::kQefStride);
        pend->qefCounts.resize(capV);
        pend->qefMeta.resize(capV * 4u);
        pend->compClass.resize(capV);
        pend->compCell.resize(capV);
        pend->compNorms.resize(capV * 3u);
        return true;
    };
    if (!resizeVertices(activeCells)) return 0;
    pend->edgeVertices.assign(static_cast<size_t>(activeCells) * 12u, -1);

    int8_t neighbors[24];
    uint8_t degree[12], visited[12], queue[12], edgeActive[12], edgeDirect[12], localSigns[8];
    float edgePoints[36], edgeNormals[36], clusterNormals[36], work[4];
    int cornersVal[8];
    auto connect = [&](int a, int b) {
        neighbors[2 * a + degree[a]++] = static_cast<int8_t>(b);
        neighbors[2 * b + degree[b]++] = static_cast<int8_t>(a);
    };
    auto gridFaceKey = [](int x, int y, int z, int face) -> U64 {
        const U axis = face < 2 ? 2u : (face < 4 ? 1u : 0u);
        return unite_mdc::encodeAxisCoord(axis, face == 5 ? x + 1 : x, face == 3 ? y + 1 : y, face == 1 ? z + 1 : z);
    };

    std::unordered_set<U64> flipFaces;
    {
        std::vector<U> ambigCells;
        int8_t compId[12];
        for (U ai = 0u; ai < activeCells; ++ai) {
            const int x = pend->cxList[ai], y = pend->cyList[ai], z = pend->czList[ai];
            for (int c = 0; c < 8; ++c) localSigns[c] = raw.value(x + (c & 1), y + ((c >> 1) & 1), z + (c >> 2)) > 0 ? 1u : 0u;
            for (int face = 0; face < 6; ++face) {
                const int fc = 4 * face;
                const uint8_t s0 = localSigns[unite_mdc::kFaceCorners[fc]];
                const uint8_t s1 = localSigns[unite_mdc::kFaceCorners[fc + 1]];
                const uint8_t s2 = localSigns[unite_mdc::kFaceCorners[fc + 2]];
                const uint8_t s3 = localSigns[unite_mdc::kFaceCorners[fc + 3]];
                if (s0 != s1 && s1 != s2 && s2 != s3) { ambigCells.push_back(ai); break; }
            }
        }
        auto inspectPinches = [&](int ai, int outPinched[6], int& outCount) -> bool {
            outCount = 0;
            if (ai < 0) return true;
            const int x = pend->cxList[static_cast<size_t>(ai)];
            const int y = pend->cyList[static_cast<size_t>(ai)];
            const int z = pend->czList[static_cast<size_t>(ai)];
            for (int c = 0; c < 8; ++c) {
                const int valC = raw.value(x + (c & 1), y + ((c >> 1) & 1), z + (c >> 2));
                cornersVal[c] = valC;
                localSigns[c] = valC > 0 ? 1u : 0u;
            }
            std::fill_n(degree, 12, static_cast<uint8_t>(0));
            std::fill_n(neighbors, 24, static_cast<int8_t>(-1));
            std::fill_n(edgeActive, 12, static_cast<uint8_t>(0));
            std::fill_n(compId, 12, static_cast<int8_t>(-1));
            for (int e = 0; e < 12; ++e) {
                if (localSigns[unite_mdc::kEdgeCorners[2 * e]] != localSigns[unite_mdc::kEdgeCorners[2 * e + 1]]) {
                    edgeActive[e] = 1u;
                }
            }
            int ambF[6], ambCnt = 0;
            for (int face = 0; face < 6; ++face) {
                int cnt = 0, first = -1, second = -1;
                const int fc = 4 * face;
                for (int k = 0; k < 4; ++k) {
                    const int e = unite_mdc::kFaceEdges[fc + k];
                    if (edgeActive[e]) { if (cnt == 0) first = e; else second = e; ++cnt; }
                }
                if (cnt == 2) connect(first, second);
                else if (cnt == 4) {
                    ambF[ambCnt++] = face;
                    int sum = 0;
                    for (int k = 0; k < 4; ++k) sum += cornersVal[unite_mdc::kFaceCorners[fc + k]];
                    bool same = (sum > 0) == (localSigns[unite_mdc::kFaceCorners[fc]] != 0u);
                    if (flipFaces.find(gridFaceKey(x, y, z, face)) != flipFaces.end()) same = !same;
                    const int e0 = unite_mdc::kFaceEdges[fc], e1 = unite_mdc::kFaceEdges[fc + 1];
                    const int e2 = unite_mdc::kFaceEdges[fc + 2], e3 = unite_mdc::kFaceEdges[fc + 3];
                    if (same) { connect(e0, e1); connect(e2, e3); }
                    else      { connect(e3, e0); connect(e1, e2); }
                }
            }
            int8_t cid = 0;
            for (int seed = 0; seed < 12; ++seed) {
                if (edgeActive[seed] && compId[seed] < 0) {
                    int h = 0, t = 1;
                    queue[0] = static_cast<uint8_t>(seed);
                    compId[seed] = cid;
                    while (h < t) {
                        const int e = queue[h++];
                        if (degree[e] != 2u) return false;
                        for (int k = 0; k < 2; ++k) {
                            const int nb = neighbors[2 * e + k];
                            if (compId[nb] < 0) { compId[nb] = cid; queue[t++] = static_cast<uint8_t>(nb); }
                        }
                    }
                    ++cid;
                }
            }
            for (int i = 0; i < ambCnt; ++i) {
                const int f = ambF[i];
                const int fc = 4 * f;
                if (compId[unite_mdc::kFaceEdges[fc]] == compId[unite_mdc::kFaceEdges[fc + 2]]) {
                    outPinched[outCount++] = f;
                }
            }
            return true;
        };
        static constexpr int kNbOff[6][3] = {{0,0,-1},{0,0,1},{0,-1,0},{0,1,0},{-1,0,0},{1,0,0}};
        for (U ai : ambigCells) {
            int pinches[6], pCnt = 0;
            if (!inspectPinches(static_cast<int>(ai), pinches, pCnt) || pCnt == 0) continue;
            const int x = pend->cxList[ai], y = pend->cyList[ai], z = pend->czList[ai];
            for (int pi = 0; pi < pCnt; ++pi) {
                const int f = pinches[pi];
                const U64 fk = gridFaceKey(x, y, z, f);
                const int nb = pend->activeMap->get(x + kNbOff[f][0], y + kNbOff[f][1], z + kNbOff[f][2]);
                int tmpA[6], tmpB[6], cA = 0, cB = 0;
                inspectPinches(static_cast<int>(ai), tmpA, cA);
                if (nb >= 0) inspectPinches(nb, tmpB, cB);
                const int before = cA + cB;
                if (flipFaces.find(fk) != flipFaces.end()) flipFaces.erase(fk);
                else flipFaces.insert(fk);
                int sA = 0, sB = 0;
                const bool okA = inspectPinches(static_cast<int>(ai), tmpA, sA);
                const bool okB = (nb < 0) ? true : inspectPinches(nb, tmpB, sB);
                if (!okA || !okB || (sA + sB) >= before) {
                    if (flipFaces.find(fk) != flipFaces.end()) flipFaces.erase(fk);
                    else flipFaces.insert(fk);
                }
            }
        }
    }

    auto fbits = [](float x) -> U { U b; std::memcpy(&b, &x, 4); return b; };
    const float half = static_cast<float>(pitch * 0.5);
    const float cosFeature = static_cast<float>(std::cos(44.0 * 3.14159265358979323846 / 180.0));
    const U halfBits = fbits(half);
    const U cutTight = fbits(1.0e-5f);
    const U cutSmooth = fbits(0.1f);

    U vertexCount = 0u, ambiguousFaces = 0u, directHits = 0u, fallbackHits = 0u, hermiteEdges = 0u;
    for (U ai = 0u; ai < activeCells; ++ai) {
        const int x = pend->cxList[ai], y = pend->cyList[ai], z = pend->czList[ai];
        const float cx = static_cast<float>(ox + (static_cast<double>(x) + 0.5) * pitch);
        const float cy = static_cast<float>(oy + (static_cast<double>(y) + 0.5) * pitch);
        const float cz = static_cast<float>(oz + (static_cast<double>(z) + 0.5) * pitch);
        for (int c = 0; c < 8; ++c) {
            const int valC = raw.value(x + (c & 1), y + ((c >> 1) & 1), z + (c >> 2));
            cornersVal[c] = valC;
            localSigns[c] = valC > 0 ? 1u : 0u;
        }
        std::fill_n(degree, 12, static_cast<uint8_t>(0));
        std::fill_n(visited, 12, static_cast<uint8_t>(0));
        std::fill_n(neighbors, 24, static_cast<int8_t>(-1));
        std::fill_n(edgeActive, 12, static_cast<uint8_t>(0));

        for (int e = 0; e < 12; ++e) {
            const uint8_t a = unite_mdc::kEdgeCorners[2 * e], b = unite_mdc::kEdgeCorners[2 * e + 1];
            if (localSigns[a] == localSigns[b]) continue;
            const U axis = unite_mdc::kEdgeAxis[e];
            const uint8_t st = unite_mdc::kEdgeStart[e];
            const int ex = x + (st & 1), ey = y + ((st >> 1) & 1), ez = z + (st >> 2);
            const auto hit = unite_mdc::lookupHermiteEdge(&v->hermite->store, raw, axis, ex, ey, ez, cornersVal[a], cornersVal[b]);
            edgeActive[e] = 1u;
            edgeDirect[e] = hit.direct ? 1u : 0u;
            ++hermiteEdges;
            if (hit.direct) ++directHits; else ++fallbackHits;
            edgePoints[3 * e]     = static_cast<float>(ox + (static_cast<double>(ex) + (axis == 0u ? hit.t : 0.0)) * pitch);
            edgePoints[3 * e + 1] = static_cast<float>(oy + (static_cast<double>(ey) + (axis == 1u ? hit.t : 0.0)) * pitch);
            edgePoints[3 * e + 2] = static_cast<float>(oz + (static_cast<double>(ez) + (axis == 2u ? hit.t : 0.0)) * pitch);
            edgeNormals[3 * e] = hit.n[0]; edgeNormals[3 * e + 1] = hit.n[1]; edgeNormals[3 * e + 2] = hit.n[2];
        }
        for (int face = 0; face < 6; ++face) {
            int cnt = 0, first = -1, second = -1;
            const int fc = 4 * face;
            for (int k = 0; k < 4; ++k) {
                const int e = unite_mdc::kFaceEdges[fc + k];
                if (edgeActive[e]) { if (cnt == 0) first = e; else second = e; ++cnt; }
            }
            if (cnt == 2) connect(first, second);
            else if (cnt == 4) {
                ++ambiguousFaces;
                int sum = 0;
                for (int k = 0; k < 4; ++k) sum += cornersVal[unite_mdc::kFaceCorners[fc + k]];
                bool same = (sum > 0) == (localSigns[unite_mdc::kFaceCorners[fc]] != 0u);
                if (flipFaces.find(gridFaceKey(x, y, z, face)) != flipFaces.end()) same = !same;
                const int e0 = unite_mdc::kFaceEdges[fc], e1 = unite_mdc::kFaceEdges[fc + 1];
                const int e2 = unite_mdc::kFaceEdges[fc + 2], e3 = unite_mdc::kFaceEdges[fc + 3];
                if (same) { connect(e0, e1); connect(e2, e3); }
                else      { connect(e3, e0); connect(e1, e2); }
            }
        }
        for (int seed = 0; seed < 12; ++seed) {
            if (!edgeActive[seed] || visited[seed]) continue;
            if (vertexCount >= capV && !resizeVertices(U64(capV) * 2)) return 0;
            int head = 0, tail = 1, clusters = 0;
            double snx = 0.0, sny = 0.0, snz = 0.0;
            bool hasFb = false;
            queue[0] = static_cast<uint8_t>(seed);
            visited[seed] = 1u;
            unite_mdc::qefReset(pend->qefData.data(), pend->qefCounts.data(), vertexCount, cx, cy, cz);
            while (head < tail) {
                const int e = queue[head++];
                if (degree[e] != 2u) return 0u;
                if (!edgeDirect[e]) hasFb = true;
                const float nx0 = edgeNormals[3 * e], ny0 = edgeNormals[3 * e + 1], nz0 = edgeNormals[3 * e + 2];
                unite_mdc::qefAddPlane(pend->qefData.data(), pend->qefCounts.data(), vertexCount,
                                       edgePoints[3 * e], edgePoints[3 * e + 1], edgePoints[3 * e + 2],
                                       nx0, ny0, nz0, work);
                snx += nx0; sny += ny0; snz += nz0;
                bool match = false;
                for (int k = 0; k < clusters; ++k) {
                    const float dp = (nx0 * clusterNormals[3 * k] + ny0 * clusterNormals[3 * k + 1]) + nz0 * clusterNormals[3 * k + 2];
                    if (dp >= cosFeature) { match = true; break; }
                }
                if (!match && clusters < 12) {
                    clusterNormals[3 * clusters] = nx0;
                    clusterNormals[3 * clusters + 1] = ny0;
                    clusterNormals[3 * clusters + 2] = nz0;
                    ++clusters;
                }
                pend->edgeVertices[static_cast<size_t>(ai) * 12u + static_cast<size_t>(e)] = static_cast<int>(vertexCount);
                for (int k = 0; k < 2; ++k) {
                    const int nb = neighbors[2 * e + k];
                    if (!visited[nb]) { visited[nb] = 1u; queue[tail++] = static_cast<uint8_t>(nb); }
                }
            }
            const uint8_t cls = clusters >= 3 ? 0u : (clusters == 2 ? 1u : 2u);
            pend->compClass[vertexCount] = cls;
            pend->compCell[vertexCount] = ai;
            double nLen = std::sqrt(snx * snx + sny * sny + snz * snz);
            if (nLen == 0.0) nLen = 1.0;
            pend->compNorms[3u * vertexCount]      = static_cast<float>(snx / nLen);
            pend->compNorms[3u * vertexCount + 1u] = static_cast<float>(sny / nLen);
            pend->compNorms[3u * vertexCount + 2u] = static_cast<float>(snz / nLen);
            const size_t mb = static_cast<size_t>(vertexCount) * 4u;
            pend->qefMeta[mb]      = pend->qefCounts[vertexCount];
            pend->qefMeta[mb + 1u] = halfBits;
            pend->qefMeta[mb + 2u] = (clusters >= 2 && !hasFb) ? cutTight : cutSmooth;
            pend->qefMeta[mb + 3u] = cls;
            ++vertexCount;
        }
    }

    pend->qefData.resize(static_cast<size_t>(vertexCount) * unite_mdc::kQefStride);
    pend->qefCounts.resize(vertexCount);
    pend->qefMeta.resize(static_cast<size_t>(vertexCount) * 4u);
    pend->compClass.resize(vertexCount);
    pend->compCell.resize(vertexCount);
    pend->compNorms.resize(static_cast<size_t>(vertexCount) * 3u);
    pend->vertexCount = vertexCount;
    pend->ambiguousFaces = ambiguousFaces;
    pend->hermiteEdges = hermiteEdges;
    pend->directHits = directHits;
    pend->fallbackHits = fallbackHits;
    v->hermite->pending = std::move(pend);
    return vertexCount;
}

const float* hermite_qef_data(const Volume* v) {
    return (v && v->hermite && v->hermite->pending) ? v->hermite->pending->qefData.data() : nullptr;
}

const U* hermite_qef_meta(const Volume* v) {
    return (v && v->hermite && v->hermite->pending) ? v->hermite->pending->qefMeta.data() : nullptr;
}

void solve_qef_batch(const float* qefData, const U* qefMeta, U count, float* outSolved) {
    if (!qefData || !qefMeta || !outSolved || count == 0u) return;
    for (U id = 0u; id < count; ++id) {
        const U mb = 4u * id;
        const U cnt = qefMeta[mb];
        float halfSize = 0.0f, relCutoff = 1.0e-5f;
        std::memcpy(&halfSize, &qefMeta[mb + 1u], 4);
        std::memcpy(&relCutoff, &qefMeta[mb + 2u], 4);
        unite_mdc::qefSolveBounded(qefData, cnt, id, halfSize, outSolved + static_cast<size_t>(id) * 8u, relCutoff);
    }
}

int finish_hermite(Volume* v, Surface* s, const float* solved,
                   double ox, double oy, double oz, double pitch,
                   unsigned optimize, int fast, U* outMetrics) {
    if (!v || !s || !solved || !v->hermite || !v->hermite->pending) return 1;
    auto pending = std::move(v->hermite->pending);
    auto runExtract = [&](unsigned opt, bool allowOctree) -> bool {
        unite_mdc::MdcMesh mdc{};
        if (!unite_mdc::clusterOctreeMDC(*pending, v->raw, &v->hermite->store, solved, opt, allowOctree, mdc)) {
            return false;
        }
        const double tinyTol = std::max(1.0e-5, pitch * 1.0e-4);
        const double degenTol = std::max(tinyTol, pitch * 0.25);
        unite_mdc::repairTinyEdgesFast(mdc, tinyTol, degenTol);
        unite_mdc::repairDegenerateTrisFast(mdc.positions, mdc.indices);
        auto preCheck = unite_mdc::validateManifoldFast(mdc.positions, mdc.indices);
        while (preCheck.degenerateTriangles && unite_mdc::repairTinyEdgesFast(mdc, tinyTol, degenTol)) {
            unite_mdc::repairDegenerateTrisFast(mdc.positions, mdc.indices);
            preCheck = unite_mdc::validateManifoldFast(mdc.positions, mdc.indices);
        }
        if (!preCheck.valid) return false;

        // Reset surface and load repaired MDC mesh.
        s->vertices.points.resize(mdc.positions.size() / 3);
        std::vector<U>().swap(s->vertices.slots);
        if (!s->vertices.points.empty()) {
            std::memcpy(s->vertices.points.data(), mdc.positions.data(), mdc.positions.size() * sizeof(float));
        }
        s->indices = std::move(mdc.indices);
        s->regular = s->ambiguous = s->referenceFaces = s->patches = s->fittedCells = s->omittedCrossings = s->fallbackTiles = 0u;
        s->perimeterCells = s->perimeterPatches = s->perimeterHoles = s->perimeterInterior = s->perimeterRimSkipped = 0u;

        U collapsed = 0u;
        U regionCounts[2] = {0u, 0u};
        const unsigned runOpt = fast ? opt : std::max(opt, 3u);
        if (runOpt > 0u) {
            collapsed = refine_contour(s, v, ox, oy, oz, pitch, runOpt, regionCounts);
        }
        U finishStats[6] = {};
        finish_surface(s, pitch, finishStats);

        std::vector<float> outPos(s->vertices.points.size() * 3);
        if (!outPos.empty()) {
            std::memcpy(outPos.data(), s->vertices.points.data(), outPos.size() * sizeof(float));
        }
        auto postCheck = unite_mdc::validateManifoldFast(outPos, s->indices);
        if (!postCheck.valid && postCheck.degenerateTriangles > 0u &&
            !postCheck.boundaryEdges && !postCheck.nonManifoldEdges &&
            !postCheck.inconsistentWindingEdges && !postCheck.badVertexLinks &&
            postCheck.signedVolume > 0.0) {
            unite_mdc::repairDegenerateTrisFast(outPos, s->indices);
            unite_mdc::MdcMesh post{};
            post.positions = std::move(outPos);
            post.indices = std::move(s->indices);
            if (unite_mdc::repairTinyEdgesFast(post, tinyTol, degenTol))
                unite_mdc::repairDegenerateTrisFast(post.positions, post.indices);
            outPos = std::move(post.positions);
            s->indices = std::move(post.indices);
            s->vertices.points.resize(outPos.size() / 3);
            if (!outPos.empty()) {
                std::memcpy(s->vertices.points.data(), outPos.data(), outPos.size() * sizeof(float));
            }
            postCheck = unite_mdc::validateManifoldFast(outPos, s->indices);
        }
        if (!postCheck.valid) return false;

        if (outMetrics) {
            outMetrics[0]  = pending->activeCells;
            outMetrics[1]  = pending->ambiguousFaces;
            outMetrics[2]  = pending->hermiteEdges;
            outMetrics[3]  = pending->directHits;
            outMetrics[4]  = pending->fallbackHits;
            outMetrics[5]  = mdc.merges;
            outMetrics[6]  = mdc.maxLevelUsed;
            outMetrics[7]  = mdc.collapsed;
            outMetrics[8]  = fast ? 0u : collapsed;
            outMetrics[9]  = regionCounts[0];
            outMetrics[10] = regionCounts[1];
            outMetrics[11] = finishStats[0]; // rawTriangles
            outMetrics[12] = finishStats[1]; // droppedOutputSolids
            outMetrics[13] = finishStats[2]; // adaptivePatches
            outMetrics[14] = finishStats[3]; // fittedCells
            outMetrics[15] = finishStats[4]; // omittedCrossings
            outMetrics[16] = finishStats[5]; // fallbackTiles
            outMetrics[17] = postCheck.valid ? 1u : 0u;
        }
        return true;
    };

    if (runExtract(optimize, true)) return 0;
    if (optimize > 0u && runExtract(0u, true)) return 0;
    if (runExtract(0u, false)) return 0;
    return 1;
}

int volume_begin_restore(Volume* v, int* outWorkingDims) {
    if (!v || !v->coarse || !v->working || v->step <= 1) return 0;
    if (!v->hermite) v->hermite = std::make_unique<unite_mdc::HermiteState>();
    if (!v->coarse->packForGPU(v->hermite->restoreBasePacked) ||
        !v->working->packForGPU(v->hermite->restoreSmoothPacked)) return 0;
    v->restoreBase = std::move(v->coarse);
    v->restoreSmooth = std::move(v->working);
    v->restoreStep = v->step;
    v->step = 1;
    v->filtered.reset();
    v->working = std::make_unique<unite_field::Grid>(v->raw.size[0], v->raw.size[1], v->raw.size[2]);
    v->hermite->restoreWorkingDims[0] = v->restoreSmooth->size[0];
    v->hermite->restoreWorkingDims[1] = v->restoreSmooth->size[1];
    v->hermite->restoreWorkingDims[2] = v->restoreSmooth->size[2];
    if (outWorkingDims) {
        outWorkingDims[0] = v->hermite->restoreWorkingDims[0];
        outWorkingDims[1] = v->hermite->restoreWorkingDims[1];
        outWorkingDims[2] = v->hermite->restoreWorkingDims[2];
    }
    return 1;
}

const int32_t* volume_restore_base_packed(const Volume* v) {
    return (v && v->hermite && !v->hermite->restoreBasePacked.empty()) ? v->hermite->restoreBasePacked.data() : nullptr;
}

U volume_restore_base_len(const Volume* v) {
    return (v && v->hermite) ? static_cast<U>(v->hermite->restoreBasePacked.size()) : 0u;
}

const int32_t* volume_restore_smooth_packed(const Volume* v) {
    return (v && v->hermite && !v->hermite->restoreSmoothPacked.empty()) ? v->hermite->restoreSmoothPacked.data() : nullptr;
}

U volume_restore_smooth_len(const Volume* v) {
    return (v && v->hermite) ? static_cast<U>(v->hermite->restoreSmoothPacked.size()) : 0u;
}

int volume_restore_tile(Volume* v, int x, int y, int z, int w, int h, int d, int16_t* dst) {
    if (!v || !v->restoreBase || !v->restoreSmooth || !v->working) return 0;
    const int s = v->restoreStep;
    const bool rawVar = v->raw.differentBox(x, y, z, w, h, d, 1);
    const int cx0 = x / s, cy0 = y / s, cz0 = z / s;
    const int cw = (w + s - 1) / s + 2;
    const int ch = (h + s - 1) / s + 2;
    const int cd = (d + s - 1) / s + 2;
    const bool smVar = v->restoreSmooth->differentBox(cx0, cy0, cz0, cw, ch, cd, 1) ||
                       v->restoreBase->differentBox(cx0, cy0, cz0, cw, ch, cd, 1);
    if (!rawVar && !smVar) {
        const int ux = std::min(v->restoreSmooth->size[0] - 1, cx0);
        const int uy = std::min(v->restoreSmooth->size[1] - 1, cy0);
        const int uz = std::min(v->restoreSmooth->size[2] - 1, cz0);
        const int uVal = v->restoreSmooth->value(ux, uy, uz);
        const int bVal = v->restoreBase->value(ux, uy, uz);
        const int rVal = v->raw.value(x, y, z);
        if (uVal == rVal || bVal == rVal) {
            if (uVal == -unite_field::full) return 0;
            if (uVal == unite_field::full) {
                v->working->fillTileUniform(x, y, z, w, h, d, unite_field::full);
                return 0;
            }
        }
    }
    v->raw.extractTile(x, y, z, w, h, d, dst);
    return 1;
}

void volume_finish_restore(Volume* v) {
    if (!v) return;
    if (v->working) v->filtered = std::move(v->working);
    v->restoreBase.reset();
    v->restoreSmooth.reset();
    v->restoreStep = 1;
    if (v->hermite) {
        std::vector<int32_t>().swap(v->hermite->restoreBasePacked);
        std::vector<int32_t>().swap(v->hermite->restoreSmoothPacked);
    }
}

U prepare_relax(Volume* v, const float* vertices, U nv, const U* indices, U ni,
                const uint8_t* vertexClass, double smoothing, double pitch) {
    if (!v || !vertices || !indices || nv == 0u || ni < 3u || (ni % 3u) != 0u ||
        !std::isfinite(pitch) || !(pitch > 0.0) || !std::isfinite(smoothing)) return 0u;
    for (size_t i = 0u; i < static_cast<size_t>(nv) * 3u; ++i) {
        if (!std::isfinite(vertices[i])) return 0u;
    }
    for (U i = 0u; i < ni; ++i) {
        if (indices[i] >= nv) return 0u;
    }
    if (!v->hermite) v->hermite = std::make_unique<unite_mdc::HermiteState>();
    auto& hs = *v->hermite;
    hs.relaxFreeVertices = 0u;
    ExpansionBudget budget{ExpansionBudget::remainingBytes()};
    const U64 scratch = U64(ni) * sizeof(double) + U64(nv) * (4 * sizeof(double) + sizeof(float));
    if (nv > UINT32_MAX / 3u || !budget.take(scratch) ||
        !budget.reserve(hs.relaxClass, nv) || !budget.reserve(hs.relaxLocks, nv)) return none;
    const U nt = ni / 3u;
    std::vector<double> fn(static_cast<size_t>(nt) * 3u, 0.0);
    std::vector<double> avg(static_cast<size_t>(nv) * 3u, 0.0);
    std::vector<float> edgeMax(nv, 0.0f);
    for (U f = 0u; f < nt; ++f) {
        const U a = indices[3u * f], b = indices[3u * f + 1u], c = indices[3u * f + 2u];
        const size_t pa = static_cast<size_t>(a) * 3u;
        const size_t pb = static_cast<size_t>(b) * 3u;
        const size_t pc = static_cast<size_t>(c) * 3u;
        const double ux = static_cast<double>(vertices[pb])     - static_cast<double>(vertices[pa]);
        const double uy = static_cast<double>(vertices[pb + 1]) - static_cast<double>(vertices[pa + 1]);
        const double uz = static_cast<double>(vertices[pb + 2]) - static_cast<double>(vertices[pa + 2]);
        const double vx = static_cast<double>(vertices[pc])     - static_cast<double>(vertices[pa]);
        const double vy = static_cast<double>(vertices[pc + 1]) - static_cast<double>(vertices[pa + 1]);
        const double vz = static_cast<double>(vertices[pc + 2]) - static_cast<double>(vertices[pa + 2]);
        const double nx = uy * vz - uz * vy;
        const double ny = uz * vx - ux * vz;
        const double nz = ux * vy - uy * vx;
        const double l = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (l > 1.0e-18) {
            fn[3u * f] = nx / l; fn[3u * f + 1u] = ny / l; fn[3u * f + 2u] = nz / l;
            avg[pa] += nx; avg[pa + 1] += ny; avg[pa + 2] += nz;
            avg[pb] += nx; avg[pb + 1] += ny; avg[pb + 2] += nz;
            avg[pc] += nx; avg[pc + 1] += ny; avg[pc + 2] += nz;
        }
        const double d0 = std::sqrt(ux * ux + uy * uy + uz * uz);
        const double wx = static_cast<double>(vertices[pc])     - static_cast<double>(vertices[pb]);
        const double wy = static_cast<double>(vertices[pc + 1]) - static_cast<double>(vertices[pb + 1]);
        const double wz = static_cast<double>(vertices[pc + 2]) - static_cast<double>(vertices[pb + 2]);
        const double d1 = std::sqrt(wx * wx + wy * wy + wz * wz);
        const double d2 = std::sqrt(vx * vx + vy * vy + vz * vz);
        const float m = static_cast<float>(std::max({d0, d1, d2}));
        if (m > edgeMax[a]) edgeMax[a] = m;
        if (m > edgeMax[b]) edgeMax[b] = m;
        if (m > edgeMax[c]) edgeMax[c] = m;
    }
    std::vector<double> minDot(nv, 1.0);
    for (U u = 0u; u < nv; ++u) {
        const double l = std::sqrt(avg[3u * u] * avg[3u * u] + avg[3u * u + 1u] * avg[3u * u + 1u] + avg[3u * u + 2u] * avg[3u * u + 2u]);
        if (l > 1.0e-18) { avg[3u * u] /= l; avg[3u * u + 1u] /= l; avg[3u * u + 2u] /= l; }
    }
    for (U f = 0u; f < nt; ++f) {
        const double nx = fn[3u * f], ny = fn[3u * f + 1u], nz = fn[3u * f + 2u];
        for (U k = 0u; k < 3u; ++k) {
            const U u = indices[3u * f + k];
            const double dp = nx * avg[3u * u] + ny * avg[3u * u + 1u] + nz * avg[3u * u + 2u];
            if (dp < minDot[u]) minDot[u] = dp;
        }
    }
    hs.relaxClass.resize(nv);
    hs.relaxLocks.resize(nv);
    const double flatDot = smoothing > 0.0 ? 0.99999 : 0.9999;
    const double maxRelaxEdge = smoothing > 0.0 ? std::max(6.0 * pitch, smoothing * 1.25) : 4.0 * pitch;
    U freeVertices = 0u;
    for (U u = 0u; u < nv; ++u) {
        const uint8_t c = vertexClass ? vertexClass[u] : 2u;
        if (c == 0u || minDot[u] < 0.72) {
            hs.relaxClass[u] = (c == 1u) ? 1u : 0u;
            hs.relaxLocks[u] = 1u;
        } else if (minDot[u] > flatDot || edgeMax[u] > maxRelaxEdge) {
            hs.relaxClass[u] = 2u;
            hs.relaxLocks[u] = 1u;
        } else {
            hs.relaxClass[u] = 2u;
            hs.relaxLocks[u] = 0u;
            ++freeVertices;
        }
    }
    hs.relaxFreeVertices = freeVertices;
    if (freeVertices == 0u) {
        std::vector<int32_t>().swap(hs.relaxPackedField);
        return 0u;
    }
    const auto& field = (smoothing > 0.0 && v->filtered) ? *v->filtered : v->raw;
    // The packed field can reuse storage released by normal classification.
    std::vector<double>().swap(fn);
    std::vector<double>().swap(avg);
    std::vector<double>().swap(minDot);
    std::vector<float>().swap(edgeMax);
    if (!field.packForGPU(hs.relaxPackedField)) return none;
    return freeVertices;
}

const uint8_t* relax_vertex_class(const Volume* v) {
    return (v && v->hermite && !v->hermite->relaxClass.empty()) ? v->hermite->relaxClass.data() : nullptr;
}

const uint8_t* relax_vertex_locks(const Volume* v) {
    return (v && v->hermite && !v->hermite->relaxLocks.empty()) ? v->hermite->relaxLocks.data() : nullptr;
}

const int32_t* relax_packed_field(const Volume* v) {
    return (v && v->hermite && !v->hermite->relaxPackedField.empty()) ? v->hermite->relaxPackedField.data() : nullptr;
}

U relax_packed_field_len(const Volume* v) {
    return (v && v->hermite) ? static_cast<U>(v->hermite->relaxPackedField.size()) : 0u;
}

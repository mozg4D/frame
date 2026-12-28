#include "geometry/canonical_mesh.hpp"

#include <meshoptimizer.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

namespace {

// Fast quantized position-edge check to detect watertight closed solids (enables hardware backface culling
// in Mesh Shader SV_CullPrimitive while keeping open CAD sheets 100% two-sided in the exact same draw call!).
bool detectClosedSolid(const CanonicalMesh& mesh) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triCount < 4 || mesh.positions.empty()) return false;

    const f32 scale = std::max(mesh.sphere.r, 1e-3f);
    const f32 invGrid = 10000.0f / scale;

    auto posKey = [&](u32 idx) -> u64 {
        const Vec3f& p = mesh.positions[idx];
        const i64 qx = static_cast<i64>(std::llround(p.x * invGrid));
        const i64 qy = static_cast<i64>(std::llround(p.y * invGrid));
        const i64 qz = static_cast<i64>(std::llround(p.z * invGrid));
        const u64 ux = static_cast<u64>(qx) & 0x1FFFFFull;
        const u64 uy = static_cast<u64>(qy) & 0x1FFFFFull;
        const u64 uz = static_cast<u64>(qz) & 0x1FFFFFull;
        return ux | (uy << 21) | (uz << 42);
    };

    struct EdgeCount { i32 balance = 0; u32 uses = 0; };
    std::unordered_map<u64, EdgeCount> edges;
    edges.reserve(triCount * 2);

    auto addEdge = [&](u64 ka, u64 kb) {
        if (ka == kb) return;
        const bool fwd = ka < kb;
        const u64 lo = fwd ? ka : kb;
        const u64 hi = fwd ? kb : ka;
        const u64 key = lo ^ (hi * 0x9e3779b97f4a7c15ull + (lo << 6) + (lo >> 2));
        EdgeCount& ec = edges[key];
        ec.balance += fwd ? 1 : -1;
        ec.uses    += 1;
    };

    f64 signedVol6 = 0.0;
    const size_t nv = mesh.positions.size();
    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) return false;
        const u64 k0 = posKey(i0);
        const u64 k1 = posKey(i1);
        const u64 k2 = posKey(i2);
        addEdge(k0, k1);
        addEdge(k1, k2);
        addEdge(k2, k0);
        const Vec3d a{mesh.positions[i0].x, mesh.positions[i0].y, mesh.positions[i0].z};
        const Vec3d b{mesh.positions[i1].x, mesh.positions[i1].y, mesh.positions[i1].z};
        const Vec3d c{mesh.positions[i2].x, mesh.positions[i2].y, mesh.positions[i2].z};
        signedVol6 += dot(a, cross(b, c));
    }

    u32 openEdges = 0;
    for (const auto& [k, ec] : edges) {
        if (ec.uses < 2 || ec.balance != 0) ++openEdges;
    }
    return openEdges == 0 && signedVol6 > 0.0;
}

struct TriKey {
    u32 a, b, c;
    bool operator==(const TriKey&) const = default;
};
struct TriKeyHash {
    size_t operator()(const TriKey& k) const noexcept {
        u64 h = static_cast<u64>(k.a) * 0x9e3779b97f4a7c15ull;
        h ^= static_cast<u64>(k.b) * 0xbf58476d1ce4e5b9ull + (h << 6) + (h >> 2);
        h ^= static_cast<u64>(k.c) * 0x94d049bb133111ebull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

u32 appendMeshletsForIndices(MeshletizedMesh& out,
                             const CanonicalMesh& mesh,
                             const std::vector<u32>& indices,
                             u8 triMatSlot = 0,
                             const std::vector<u32>* canonTriIds = nullptr) {
    const size_t vCount = mesh.positions.size();
    const size_t iCount = indices.size();
    if (vCount == 0 || iCount < 3) return 0;

    std::unordered_map<TriKey, u32, TriKeyHash> triLookup;
    if (canonTriIds && canonTriIds->size() == iCount / 3) {
        triLookup.reserve(canonTriIds->size());
        for (size_t t = 0; t < canonTriIds->size(); ++t) {
            triLookup.emplace(TriKey{indices[t * 3 + 0], indices[t * 3 + 1], indices[t * 3 + 2]}, (*canonTriIds)[t]);
        }
    }

    std::vector<u32> optIndices(iCount);
    meshopt_optimizeVertexCache(optIndices.data(), indices.data(), iCount, vCount);

    const size_t maxMeshlets = meshopt_buildMeshletsBound(iCount, kMaxMeshletVertices, kMaxMeshletTriangles);
    std::vector<meshopt_Meshlet> rawMeshlets(maxMeshlets);
    std::vector<u32> rawVerts(maxMeshlets * kMaxMeshletVertices);
    std::vector<u8>  rawTris(maxMeshlets * kMaxMeshletTriangles * 3);

    const size_t meshletCount = meshopt_buildMeshlets(
        rawMeshlets.data(),
        rawVerts.data(),
        rawTris.data(),
        optIndices.data(),
        iCount,
        &mesh.positions[0].x,
        vCount,
        sizeof(Vec3f),
        kMaxMeshletVertices,
        kMaxMeshletTriangles,
        0.25f
    );
    if (meshletCount == 0) return 0;

    const u32 vertBaseOffset = static_cast<u32>(out.meshletVertices.size());
    const meshopt_Meshlet& last = rawMeshlets[meshletCount - 1];
    const size_t usedVerts = static_cast<size_t>(last.vertex_offset) + last.vertex_count;
    out.meshletVertices.insert(out.meshletVertices.end(), rawVerts.begin(), rawVerts.begin() + usedVerts);

    out.meshlets.reserve(out.meshlets.size() + meshletCount);
    out.meshletTriangles.reserve(out.meshletTriangles.size() + iCount / 3);
    if (canonTriIds) out.meshletTriToCanonTri.reserve(out.meshletTriToCanonTri.size() + iCount / 3);
    const u32 matBits = static_cast<u32>(triMatSlot) << 24u;

    for (size_t m = 0; m < meshletCount; ++m) {
        const meshopt_Meshlet& rm = rawMeshlets[m];
        const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
            &rawVerts[rm.vertex_offset],
            &rawTris[rm.triangle_offset],
            rm.triangle_count,
            &mesh.positions[0].x,
            vCount,
            sizeof(Vec3f)
        );

        GpuMeshlet gm{};
        gm.vertexOffset   = vertBaseOffset + rm.vertex_offset;
        gm.triangleOffset = static_cast<u32>(out.meshletTriangles.size());
        gm.vertexCount    = rm.vertex_count;
        gm.triangleCount  = rm.triangle_count;
        gm.boundCenter    = {bounds.center[0], bounds.center[1], bounds.center[2]};
        gm.boundRadius    = bounds.radius;
        gm.coneAxis       = {bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]};
        gm.coneCutoff     = bounds.cone_cutoff;
        out.meshlets.push_back(gm);

        const bool hasTriEdges = (mesh.triEdgeFlags.size() == mesh.indices.size() / 3);
        const bool hasCurvMask = (mesh.triCurvatureMask.size() == mesh.indices.size() / 3);
        for (u32 t = 0; t < rm.triangle_count; ++t) {
            const u32 i0 = rawTris[rm.triangle_offset + t * 3 + 0] & kTriIdxMask;
            const u32 i1 = rawTris[rm.triangle_offset + t * 3 + 1] & kTriIdxMask;
            const u32 i2 = rawTris[rm.triangle_offset + t * 3 + 2] & kTriIdxMask;
            u32 canonTri = kInvalidU32;
            u32 rot      = 0u;
            if (canonTriIds) {
                const u32 v0 = rawVerts[rm.vertex_offset + i0];
                const u32 v1 = rawVerts[rm.vertex_offset + i1];
                const u32 v2 = rawVerts[rm.vertex_offset + i2];
                auto it = triLookup.find(TriKey{v0, v1, v2});
                if (it != triLookup.end()) {
                    canonTri = it->second; rot = 0u;
                } else if ((it = triLookup.find(TriKey{v1, v2, v0})) != triLookup.end()) {
                    canonTri = it->second; rot = 1u;
                } else if ((it = triLookup.find(TriKey{v2, v0, v1})) != triLookup.end()) {
                    canonTri = it->second; rot = 2u;
                }
                out.meshletTriToCanonTri.push_back(canonTri);
            }
            u32 extraBits = 0u;
            if (hasTriEdges && canonTri != kInvalidU32 && canonTri < mesh.triEdgeFlags.size()) {
                const u8 ef = mesh.triEdgeFlags[canonTri];
                // Rotate per-triangle edge bits (bit0=bc opp v0, bit1=ca opp v1, bit2=ab opp v2) to match meshopt vertex rotation
                bool bc = (ef & 1u) != 0u;
                bool ca = (ef & 2u) != 0u;
                bool ab = (ef & 4u) != 0u;
                if (rot == 1u) {
                    // TriKey{v1,v2,v0} == {a,b,c} => (v0,v1,v2) = (c,a,b)
                    // => opp v0(c) is ab, opp v1(a) is bc, opp v2(b) is ca
                    bool nb = ab, nc = bc, na = ca;
                    bc = nb; ca = nc; ab = na;
                } else if (rot == 2u) {
                    // TriKey{v2,v0,v1} == {a,b,c} => (v0,v1,v2) = (b,c,a)
                    // => opp v0(b) is ca, opp v1(c) is ab, opp v2(a) is bc
                    bool nb = ca, nc = ab, na = bc;
                    bc = nb; ca = nc; ab = na;
                }
                extraBits |= kTriHasEdgeMaskBit;
                if (bc) extraBits |= kTriEdgeBcBit;
                if (ca) extraBits |= kTriEdgeCaBit;
                if (ab) extraBits |= kTriEdgeAbBit;
            }
            if (hasCurvMask && canonTri != kInvalidU32 && canonTri < mesh.triCurvatureMask.size() &&
                mesh.triCurvatureMask[canonTri] != 0u) {
                extraBits |= kTriCurvatureMaskBit;
            }
            out.meshletTriangles.push_back(i0 | (i1 << 8) | (i2 << 16) | extraBits | matBits);
        }
    }

    return static_cast<u32>(meshletCount);
}

} // namespace

void CanonicalMesh::recomputeBounds() {
    bounds = Aabb3f{};
    if (positions.empty()) {
        sphere = {0.0f, 0.0f, 0.0f, 0.0f};
        return;
    }
    for (const Vec3f& p : positions) bounds.expand(p);
    const Vec3f c = bounds.center();
    f32 maxR2 = 0.0f;
    for (const Vec3f& p : positions) {
        const Vec3f d = p - c;
        maxR2 = std::max(maxR2, dot(d, d));
    }
    sphere = {c.x, c.y, c.z, std::sqrt(maxR2)};
}

// Hash the authored corner sequence, independent of shading row allocation.
static u64 sourceTopology(const CanonicalMesh& mesh) {
    u64 h = 1469598103934665603ull;
    auto mix = [&](u64 value) { h ^= value; h *= 1099511628211ull; };
    mix(mesh.sourceRows.count);
    mix(mesh.indices.size());
    for (u32 v : mesh.indices) {
        if (v >= mesh.positions.size()) return 0;
        mix(mesh.sourceRows.source(v));
    }
    return h;
}

void CanonicalMesh::captureSourceRows() {
    sourceRows = {positions.size(), 0, {}};
    sourceRows.topology = sourceTopology(*this);
}

bool CanonicalMesh::hasSourceRows() const {
    const auto& rows = sourceRows;
    if (!rows.count || !rows.topology || rows.count + rows.extra.size() != positions.size()) return false;
    for (size_t i = 0; i < rows.extra.size(); ++i) {
        if (rows.extra[i] >= rows.count) return false;
        const auto a = positions[rows.count + i], b = positions[rows.extra[i]];
        if (a.x != b.x || a.y != b.y || a.z != b.z) return false;
    }
    return sourceTopology(*this) == rows.topology;
}

void CanonicalMesh::computeSmoothNormals() {
    const size_t nv = positions.size();
    if (nv == 0) {
        normals.clear();
        return;
    }
    normals.assign(nv, Vec3f{0.0f, 0.0f, 0.0f});
    const size_t triCount = indices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = indices[t * 3 + 0];
        const u32 i1 = indices[t * 3 + 1];
        const u32 i2 = indices[t * 3 + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) continue;
        const Vec3f e1 = positions[i1] - positions[i0];
        const Vec3f e2 = positions[i2] - positions[i0];
        const Vec3f fn = cross(e1, e2);
        normals[i0] = normals[i0] + fn;
        normals[i1] = normals[i1] + fn;
        normals[i2] = normals[i2] + fn;
    }
    for (Vec3f& n : normals) n = normalize(n);
}

f32 polygonCreaseCos(f64 degrees) noexcept {
    const f64 angle = std::isfinite(degrees) ? std::clamp(degrees, 0.0, 180.0) : kDefaultPolygonCreaseAngle;
    // Avoid a residual positive cosine splitting a perfectly perpendicular pair.
    return angle == 90.0 ? 0.0f : static_cast<f32>(std::cos(angle * kPiD / 180.0));
}

namespace {

void computeShadingNormalsImpl(CanonicalMesh& mesh,
                               std::span<const std::byte> cornerUvs,
                               bool useHardEdgePairs,
                               std::span<const u32> hardEdgePairs,
                               bool preserveRows = false,
                               std::vector<u32>* splitSources = nullptr) {
    auto& positions       = mesh.positions;
    auto& normals         = mesh.normals;
    auto& uvs             = mesh.uvs;
    auto& indices         = mesh.indices;
    auto& vertexEdgeFlags = mesh.vertexEdgeFlags;

    const size_t origVCount = positions.size();
    const size_t triCount   = indices.size() / 3;
    if (origVCount == 0 || triCount == 0) {
        normals.assign(origVCount, Vec3f{0.0f, 1.0f, 0.0f});
        return;
    }
    for (size_t c = 0; c < triCount * 3; ++c) {
        if (indices[c] >= origVCount) {
            normals.assign(origVCount, Vec3f{0.0f, 1.0f, 0.0f});
            return;
        }
    }

    const size_t cornerCount  = triCount * 3;
    // Packed HASH pairs and Vec2f arrays share a byte view without type punning.
    static_assert(sizeof(Vec2f) == 2 * sizeof(f32));
    const bool   useCornerUvs = (cornerUvs.size() == cornerCount * sizeof(Vec2f));
    const auto readUv = [&](size_t c) {
        Vec2f uv;
        std::memcpy(&uv, cornerUvs.data() + c * sizeof(uv), sizeof(uv));
        return uv;
    };
    const bool   keepOrigUvs  = !useCornerUvs && (uvs.size() == origVCount);
    const bool   keepEdgeFlg  = (vertexEdgeFlags.size() == origVCount);
    const bool   keepWeights  = preserveRows && mesh.vertexSoftWeights.size() == origVCount;
    // Match writeCreaseSettings and classifyEdgeCrease. Authoring stays in double.
    // Round only the compared cosines to the shader's precision and keep ties smooth.
    const f32 threshold = polygonCreaseCos(mesh.creaseAngleDeg);

    // 1. Group exact coincident Float32 3D positions into logical vertex coordinates (exact index.html parity)
    //    so UV-seam / crease aliases share smooth groups across manifold edges without ever welding distinct
    //    micro-scale or Boolean seam vertices into non-manifold edges.
    struct ExactPosKey {
        u32 x, y, z;
        bool operator==(const ExactPosKey&) const = default;
    };
    struct ExactPosHash {
        size_t operator()(const ExactPosKey& k) const noexcept {
            u64 h = 14695981039346656037ull;
            auto mix = [&](u64 v) { h ^= v; h *= 1099511628211ull; };
            mix(static_cast<u64>(k.x));
            mix(static_cast<u64>(k.y));
            mix(static_cast<u64>(k.z));
            return static_cast<size_t>(h);
        }
    };
    std::vector<u32> coords(origVCount, 0u);
    {
        std::unordered_map<ExactPosKey, u32, ExactPosHash> coordMap;
        coordMap.reserve(origVCount * 2u);
        auto normBits = [](f32 c) noexcept -> u32 {
            if (!std::isfinite(c)) return 0u;
            return std::bit_cast<u32>(c == 0.0f ? 0.0f : c);
        };
        for (size_t v = 0; v < origVCount; ++v) {
            const Vec3f& p = positions[v];
            const ExactPosKey key{normBits(p.x), normBits(p.y), normBits(p.z)};
            auto [it, inserted] = coordMap.emplace(key, static_cast<u32>(coordMap.size()));
            coords[v] = it->second;
        }
    }

    std::unordered_set<u64> hardEdgeSet;
    if (useHardEdgePairs && hardEdgePairs.size() >= 2u) {
        hardEdgeSet.reserve(hardEdgePairs.size());
        for (size_t i = 0; i + 1u < hardEdgePairs.size(); i += 2u) {
            const u32 va = hardEdgePairs[i];
            const u32 vb = hardEdgePairs[i + 1u];
            if (va >= origVCount || vb >= origVCount) continue;
            const u32 ca = coords[va];
            const u32 cb = coords[vb];
            if (ca == cb) continue;
            const u32 lo = std::min(ca, cb);
            const u32 hi = std::max(ca, cb);
            hardEdgeSet.insert((static_cast<u64>(lo) << 32u) | static_cast<u64>(hi));
        }
    }

    // 2. Shared-edge Union-Find over triangle corners (exact index.html polygonCreaseData algorithm).
    //    Adjacent faces across a shared edge with dihedral angle <= creaseAngleDeg join their endpoint
    //    corners, keeping curved multi-triangle fans smooth even when total fan span > creaseAngleDeg,
    //    while any edge strictly above creaseAngleDeg remains a crisp hard crease.
    std::vector<Vec3d> faceAreaD(triCount, Vec3d{0.0, 0.0, 0.0});
    std::vector<Vec3d> faceUnitND(triCount, Vec3d{0.0, 1.0, 0.0});
    std::vector<u8>    faceValid(triCount, 0u);

    std::vector<u32> parent(cornerCount);
    for (size_t i = 0; i < cornerCount; ++i) parent[i] = static_cast<u32>(i);
    auto ufRoot = [&](u32 x) -> u32 {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto ufJoin = [&](u32 a, u32 b) {
        a = ufRoot(a);
        b = ufRoot(b);
        if (a != b) parent[b] = a;
    };

    std::vector<u32> nextEdge(cornerCount, kInvalidU32);
    std::unordered_map<u64, u32> edgeHeads;
    edgeHeads.reserve(cornerCount);

    for (size_t f = 0; f < triCount; ++f) {
        const size_t at = f * 3u;
        const u32 i0 = indices[at + 0u];
        const u32 i1 = indices[at + 1u];
        const u32 i2 = indices[at + 2u];
        if (i0 >= origVCount || i1 >= origVCount || i2 >= origVCount) continue;
        const Vec3d p0{positions[i0].x, positions[i0].y, positions[i0].z};
        const Vec3d p1{positions[i1].x, positions[i1].y, positions[i1].z};
        const Vec3d p2{positions[i2].x, positions[i2].y, positions[i2].z};
        const Vec3d fnD  = cross(p1 - p0, p2 - p0);
        const f64   lenD = length(fnD);
        if (!(lenD > 1e-24)) continue;
        faceAreaD[f]  = fnD;
        faceUnitND[f] = fnD * (1.0 / lenD);
        faceValid[f]  = 1u;

        for (u32 k = 0; k < 3u; ++k) {
            const u32 ci = static_cast<u32>(at + k);
            const u32 cj = static_cast<u32>(at + ((k + 1u) % 3u));
            const u32 ca = coords[indices[ci]];
            const u32 cb = coords[indices[cj]];
            if (ca == cb) continue;
            const u32 lo = std::min(ca, cb);
            const u32 hi = std::max(ca, cb);
            const u64 eKey = (static_cast<u64>(lo) << 32u) | static_cast<u64>(hi);
            auto it = edgeHeads.find(eKey);
            const u32 head = (it != edgeHeads.end()) ? it->second : kInvalidU32;
            for (u32 e = head; e != kInvalidU32; e = nextEdge[e]) {
                const size_t other = e / 3u;
                if (useHardEdgePairs) {
                    if (hardEdgeSet.contains(eKey)) continue;
                } else {
                    if (static_cast<f32>(dot(faceUnitND[f], faceUnitND[other])) < threshold) continue;
                }
                const u32 end = static_cast<u32>(other * 3u + ((e % 3u + 1u) % 3u));
                if (coords[indices[e]] == ca) {
                    ufJoin(ci, e);
                    ufJoin(cj, end);
                } else {
                    ufJoin(ci, end);
                    ufJoin(cj, e);
                }
            }
            nextEdge[ci] = head;
            edgeHeads[eKey] = ci;
        }
    }
    edgeHeads.clear();

    // 3. Accumulate area-weighted face normals per connected smooth component
    std::vector<Vec3d> compSum(cornerCount, Vec3d{0.0, 0.0, 0.0});
    for (size_t f = 0; f < triCount; ++f) {
        if (!faceValid[f]) continue;
        const size_t at = f * 3u;
        for (u32 k = 0; k < 3u; ++k) {
            const u32 r = ufRoot(static_cast<u32>(at + k));
            parent[at + k] = r;
            compSum[r] = compSum[r] + faceAreaD[f];
        }
    }

    auto smoothNormal = [&](u32 comp, size_t face) {
        const Vec3d& sum = compSum[comp];
        const f64 len = length(sum);
        return len > 1e-24 ? (sum * (1.0 / len)).toFloat()
                          : (faceValid[face] ? faceUnitND[face].toFloat() : Vec3f{0.f, 1.f, 0.f});
    };

    if (preserveRows) {
        // Coincident rows may share a smooth normal, never an authored ID.
        // Reuse the coordinate map for the first fan. Only extra rows need
        // a lookup, keyed by source, smooth component and exact corner UV.
        std::fill(coords.begin(), coords.end(), kInvalidU32);
        normals.resize(origVCount, Vec3f{0.f, 1.f, 0.f});
        if (useCornerUvs) {
            uvs.resize(origVCount);
            mesh.hasAuthoredUv = true;
        }
        struct SplitKey {
            u64 fan, uv;
            bool operator==(const SplitKey&) const = default;
        };
        struct SplitHash {
            size_t operator()(SplitKey k) const noexcept {
                u64 h = (k.fan * 0x9e3779b97f4a7c15ull) ^ std::rotl(k.uv, 17);
                h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
                return static_cast<size_t>(h ^ (h >> 31));
            }
        };
        std::unordered_map<SplitKey, u32, SplitHash> splits;
        auto& rows = mesh.sourceRows;
        const bool tracked = rows.count && rows.count + rows.extra.size() == origVCount;
        for (size_t c = 0; c < cornerCount; ++c) {
            const size_t face = c / 3u;
            if (!faceValid[face] && !useCornerUvs) continue;
            const u32 v = indices[c];
            const Vec2f uv = useCornerUvs ? readUv(c) : Vec2f{};
            // Collapsed faces still carry UVs but impose no hard edge.
            const u32 comp = !faceValid[face] && coords[v] != kInvalidU32 ? coords[v] : parent[c];
            if (coords[v] == kInvalidU32) {
                coords[v] = comp;
                normals[v] = smoothNormal(comp, face);
                if (useCornerUvs) uvs[v] = uv;
            } else if (coords[v] != comp || (useCornerUvs && std::bit_cast<u64>(uvs[v]) != std::bit_cast<u64>(uv))) {
                const SplitKey key{(static_cast<u64>(v) << 32u) | comp, std::bit_cast<u64>(uv)};
                const auto [it, added] = splits.try_emplace(key, static_cast<u32>(positions.size()));
                if (added) {
                    if (splitSources) splitSources->push_back(v);
                    if (tracked) rows.extra.push_back(rows.source(v));
                    positions.push_back(positions[v]);
                    normals.push_back(smoothNormal(comp, face));
                    if (useCornerUvs) uvs.push_back(uv);
                    else if (keepOrigUvs) uvs.push_back(uvs[v]);
                    if (keepEdgeFlg) vertexEdgeFlags.push_back(vertexEdgeFlags[v]);
                    if (keepWeights) mesh.vertexSoftWeights.push_back(mesh.vertexSoftWeights[v]);
                }
                indices[c] = it->second;
            }
        }
        return;
    }

    // 4. Emit deduplicated shading aliases keyed by (smoothComponent, UV, edgeFlag)
    std::vector<Vec3f> newPos;
    std::vector<Vec3f> newNorm;
    std::vector<Vec2f> newUv;
    std::vector<u32>   newEdgeFlags;
    std::vector<u32>   newIdx(cornerCount, 0u);

    std::vector<u32>   aliasFirstOrig;
    newPos.reserve(origVCount + origVCount / 2);
    newNorm.reserve(origVCount + origVCount / 2);
    aliasFirstOrig.reserve(origVCount + origVCount / 2);
    if (useCornerUvs || keepOrigUvs) newUv.reserve(origVCount + origVCount / 2);
    if (keepEdgeFlg) newEdgeFlags.reserve(origVCount + origVCount / 2);

    struct AliasEntry {
        u32   newVertIdx;
        Vec2f uv;
        u32   edgeFlag;
    };
    std::unordered_map<u32, std::vector<AliasEntry>> compAliases;
    compAliases.reserve(origVCount);

    for (size_t f = 0; f < triCount; ++f) {
        const size_t at = f * 3u;
        for (u32 k = 0; k < 3u; ++k) {
            const size_t ci = at + k;
            const u32 v = indices[ci];
            if (v >= origVCount) continue;
            const u32 comp = parent[ci];
            const Vec2f cornerUv = useCornerUvs ? readUv(ci) : (keepOrigUvs ? uvs[v] : Vec2f{0.0f, 0.0f});
            const u32 cornerEdgeFlg = keepEdgeFlg ? vertexEdgeFlags[v] : 0u;

            u32 matchedIdx = kInvalidU32;
            auto& list = compAliases[comp];
            for (const AliasEntry& a : list) {
                const bool uvMatch = (!useCornerUvs && !keepOrigUvs) ||
                                     (std::abs(a.uv.x - cornerUv.x) < 1e-5f && std::abs(a.uv.y - cornerUv.y) < 1e-5f);
                const bool flgMatch = !keepEdgeFlg || (a.edgeFlag == cornerEdgeFlg);
                if (uvMatch && flgMatch) {
                    matchedIdx = a.newVertIdx;
                    break;
                }
            }

            if (matchedIdx == kInvalidU32) {
                matchedIdx = static_cast<u32>(newPos.size());
                newPos.push_back(positions[v]);
                newNorm.push_back(smoothNormal(comp, f));
                aliasFirstOrig.push_back(v);
                if (useCornerUvs || keepOrigUvs) newUv.push_back(cornerUv);
                if (keepEdgeFlg) newEdgeFlags.push_back(cornerEdgeFlg);
                list.push_back({matchedIdx, cornerUv, cornerEdgeFlg});
            } else if (v < aliasFirstOrig[matchedIdx]) {
                aliasFirstOrig[matchedIdx] = v;
            }
            newIdx[ci] = matchedIdx;
        }
    }

    // Reorder emitted shading aliases so each original logical vertex's primary
    // alias appears first in ascending original index order; extra crease/UV
    // split aliases follow at >= usedLogicalCount.
    const size_t aliasCount = newPos.size();
    if (aliasCount > 1u) {
        std::vector<u8> seenOrig(origVCount, 0u);
        std::vector<u8> isPrimary(aliasCount, 0u);
        for (size_t a = 0; a < aliasCount; ++a) {
            const u32 orig = aliasFirstOrig[a];
            if (orig < origVCount && !seenOrig[orig]) {
                seenOrig[orig] = 1u;
                isPrimary[a]   = 1u;
            }
        }
        std::vector<u32> order(aliasCount);
        for (size_t a = 0; a < aliasCount; ++a) order[a] = static_cast<u32>(a);
        std::stable_sort(order.begin(), order.end(), [&](u32 lhs, u32 rhs) {
            if (isPrimary[lhs] != isPrimary[rhs]) return isPrimary[lhs] > isPrimary[rhs];
            return aliasFirstOrig[lhs] < aliasFirstOrig[rhs];
        });
        bool identity = true;
        for (size_t a = 0; a < aliasCount; ++a) {
            if (order[a] != static_cast<u32>(a)) { identity = false; break; }
        }
        if (!identity) {
            std::vector<u32>   invOrder(aliasCount, 0u);
            std::vector<Vec3f> sortedPos(aliasCount);
            std::vector<Vec3f> sortedNorm(aliasCount);
            std::vector<Vec2f> sortedUv((useCornerUvs || keepOrigUvs) ? aliasCount : 0u);
            std::vector<u32>   sortedEdgeFlags(keepEdgeFlg ? aliasCount : 0u);
            for (size_t na = 0; na < aliasCount; ++na) {
                const u32 oa = order[na];
                invOrder[oa]   = static_cast<u32>(na);
                sortedPos[na]  = newPos[oa];
                sortedNorm[na] = newNorm[oa];
                if (!sortedUv.empty())        sortedUv[na]        = newUv[oa];
                if (!sortedEdgeFlags.empty()) sortedEdgeFlags[na] = newEdgeFlags[oa];
            }
            for (u32& idx : newIdx) {
                if (idx < aliasCount) idx = invOrder[idx];
            }
            newPos  = std::move(sortedPos);
            newNorm = std::move(sortedNorm);
            if (!sortedUv.empty())        newUv        = std::move(sortedUv);
            if (!sortedEdgeFlags.empty()) newEdgeFlags = std::move(sortedEdgeFlags);
        }
    }

    positions = std::move(newPos);
    normals   = std::move(newNorm);
    if (useCornerUvs || keepOrigUvs) {
        uvs = std::move(newUv);
        if (useCornerUvs) mesh.hasAuthoredUv = true;
    }
    if (keepEdgeFlg) vertexEdgeFlags = std::move(newEdgeFlags);
    indices = std::move(newIdx);
}

} // namespace

void CanonicalMesh::computeCreaseNormalsPreservingRows(std::span<const f32> cornerUvPairs,
                                                       std::vector<u32>* splitSources) {
    if (splitSources) splitSources->clear();
    computeShadingNormalsImpl(*this, std::as_bytes(cornerUvPairs), false, {}, true, splitSources);
}

void CanonicalMesh::setPolygonCreaseAngle(f64 degrees) {
    creaseAngleDeg = degrees;
    computeCreaseNormalsPreservingRows();
}

void CanonicalMesh::computeCreaseNormals(std::span<const Vec2f> cornerUvs) {
    computeShadingNormalsImpl(*this, std::as_bytes(cornerUvs), false, {});
}

void CanonicalMesh::computePatchHardNormals(std::span<const u32> hardEdgePairs, std::span<const Vec2f> cornerUvs) {
    computeShadingNormalsImpl(*this, std::as_bytes(cornerUvs), true, hardEdgePairs);
}

void computeCanonicalMeshTopoHashes(const CanonicalMesh& mesh, u64& outIndicesHash, u64& outTriMetaHash) {
    u64 ih = 1469598103934665603ull;
    for (u32 idx : mesh.indices) {
        ih ^= static_cast<u64>(idx);
        ih *= 1099511628211ull;
    }
    outIndicesHash = ih;

    u64 mh = 14695981039346656037ull;
    auto mix = [&](u64 v) {
        mh ^= v;
        mh *= 1099511628211ull;
    };
    mix(mesh.triEdgeFlags.size());
    for (u8 ef : mesh.triEdgeFlags) mix(ef);
    mix(mesh.triMaterialIds.size());
    for (u16 mid : mesh.triMaterialIds) mix(mid);
    mix(mesh.triCurvatureMask.size());
    for (u8 cm : mesh.triCurvatureMask) mix(cm);
    mix(mesh.materialPalette.size());
    for (u32 pid : mesh.materialPalette) mix(pid);
    outTriMetaHash = mh;
}

void computeMeshCurvatureInvMax(const CanonicalMesh& mesh, f32& outBendInvMax, f32& outGaussInvMax) {
    outBendInvMax  = 0.0f;
    outGaussInvMax = 0.0f;
    const size_t vCount   = mesh.positions.size();
    const size_t triCount = mesh.indices.size() / 3;
    if (mesh.normals.size() != vCount || triCount == 0) return;

    std::array<u32, 256> bendHist{};
    std::array<u32, 256> gaussHist{};
    u32 bendNonZero = 0, gaussNonZero = 0;
    f32 bendPeak = 0.0f, gaussPeak = 0.0f;
    auto smoothstepF = [](f32 e0, f32 e1, f32 x) -> f32 {
        const f32 t = std::clamp((x - e0) / std::max(e1 - e0, 1e-20f), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    auto recordSample = [](f32 v, std::array<u32, 256>& hist, u32& nonZero, f32& peak) {
        if (!(v > 1e-12f) || !std::isfinite(v)) return;
        ++nonZero;
        if (v > peak) peak = v;
        const i32 b = std::clamp(static_cast<i32>(std::floor((std::log2(v) + 24.0f) * (255.0f / 40.0f))), 0, 255);
        ++hist[static_cast<size_t>(b)];
    };
    const bool masked = (mesh.triCurvatureMask.size() == triCount);
    for (size_t t = 0; t < triCount; ++t) {
        if (masked && mesh.triCurvatureMask[t] == 0u) continue;
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];
        if (i0 >= vCount || i1 >= vCount || i2 >= vCount) continue;
        const Vec3f p0 = mesh.positions[i0], p1 = mesh.positions[i1], p2 = mesh.positions[i2];
        const Vec3f e0 = p2 - p1, e1 = p0 - p2, e2 = p1 - p0;
        const Vec3f nRaw = cross(p1 - p0, p2 - p0);
        const f32 a2 = length(nRaw);
        const f32 l0 = dot(e0, e0), l1 = dot(e1, e1), l2 = dot(e2, e2);
        const f32 maxL2 = std::max(l0, std::max(l1, l2));
        const f32 minL2 = std::min(l0, std::min(l1, l2));
        if (!(a2 > 1e-12f) || !(a2 > 5e-3f * maxL2) || !(minL2 > 1e-6f * maxL2)) continue;
        const Vec3f nT = nRaw * (1.0f / a2);
        const f32 qShape = smoothstepF(0.005f, 0.08f, a2 / maxL2);
        auto alignN = [&](Vec3f n) {
            if (dot(n, nT) < 0.0f) n = n * -1.0f;
            const f32 cLo = 0.88f + (0.74f - 0.88f) * qShape;
            const f32 cHi = 0.95f + (0.84f - 0.95f) * qShape;
            const f32 w = smoothstepF(cLo, cHi, dot(n, nT));
            return normalize(nT * (1.0f - w) + n * w);
        };
        const Vec3f an0 = alignN(mesh.normals[i0]), an1 = alignN(mesh.normals[i1]), an2 = alignN(mesh.normals[i2]);
        const Vec3f dn0 = an2 - an1, dn1 = an0 - an2, dn2 = an1 - an0;
        Vec3f longE = e0;
        if (l1 > l0 && l1 >= l2) longE = e1;
        else if (l2 > l0 && l2 > l1) longE = e2;
        const f32 longLen = length(longE);
        if (!(longLen > 1e-20f)) continue;
        const Vec3f uT = longE * (1.0f / longLen);
        const Vec3f vT = cross(nT, uT);
        const f32 dnMax = std::max(dot(dn0, dn0), std::max(dot(dn1, dn1), dot(dn2, dn2)));
        if (dnMax < 1e-8f) continue;
        const Vec3f es[3] = {e0, e1, e2};
        const Vec3f dns[3] = {dn0, dn1, dn2};
        f32 m00 = 0.0f, m01 = 0.0f, m22 = 0.0f, r0 = 0.0f, r1 = 0.0f, r2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const f32 el = length(es[k]);
            if (el > 1e-20f) {
                const f32 invL = 1.0f / el;
                const f32 a = dot(es[k], uT) * invL, b = dot(es[k], vT) * invL;
                const f32 c = dot(dns[k], uT) * invL, d = dot(dns[k], vT) * invL;
                m00 += a * a; m01 += a * b; m22 += b * b;
                r0  += a * c; r1  += b * c + a * d; r2 += b * d;
            }
        }
        const f32 D = m00 * m22 - m01 * m01;
        const f32 m11 = m00 + m22;
        if (!(D > 0.015f * m00 * m00) || !(m00 > 1e-12f) || !(m22 > 0.02f * m00)) continue;
        const f32 x1 = (m00 * m22 * r1 - m01 * (m22 * r0 + m00 * r2)) / (m11 * D);
        const f32 x0 = (r0 - m01 * x1) / m00;
        const f32 x2 = (r2 - m01 * x1) / m22;
        if (!(std::abs(x0) < 1e9f && std::abs(x1) < 1e9f && std::abs(x2) < 1e9f)) continue;
        const f32 H = 0.5f * (x0 + x2);
        const f32 df = 0.5f * (x0 - x2);
        const f32 rad = std::sqrt(df * df + x1 * x1);
        const f32 k1 = H + rad, k2 = H - rad;
        recordSample(std::max(std::abs(k1), std::abs(k2)), bendHist, bendNonZero, bendPeak);
        recordSample(std::sqrt(std::abs(k1 * k2)), gaussHist, gaussNonZero, gaussPeak);
    }
    auto p95InvMax = [](const std::array<u32, 256>& hist, u32 nonZero, f32 peak) -> f32 {
        if (nonZero == 0u || !(peak > 1e-12f)) return 0.0f;
        const u32 target = std::max(1u, static_cast<u32>(std::ceil(static_cast<f64>(nonZero) * 0.95)));
        u32 acc = 0;
        f32 p95 = peak;
        for (u32 b = 0; b < 256u; ++b) {
            acc += hist[b];
            if (acc >= target) {
                const f32 val = static_cast<f32>(std::pow(2.0, (static_cast<f64>(b) + 1.0) * (40.0 / 255.0) - 24.0));
                p95 = std::min(peak, val);
                break;
            }
        }
        return (p95 > 1e-12f) ? (1.0f / p95) : 0.0f;
    };
    outBendInvMax  = p95InvMax(bendHist, bendNonZero, bendPeak);
    outGaussInvMax = p95InvMax(gaussHist, gaussNonZero, gaussPeak);
}

bool updateMeshletVerticesAndBoundsInPlace(const CanonicalMesh& mesh,
                                           MeshletizedMesh& ml,
                                           bool recomputeCurvatureScale) {
    const size_t vCount   = mesh.positions.size();
    const size_t triCount = mesh.indices.size() / 3u;
    if (vCount == 0 || triCount == 0) return false;
    if (ml.vertices.size() != vCount || ml.totalTriangles != static_cast<u32>(triCount)) return false;

    u64 idxHash = 0, metaHash = 0;
    computeCanonicalMeshTopoHashes(mesh, idxHash, metaHash);
    if (ml.indicesHash != idxHash || ml.triMetaHash != metaHash) return false;

    const bool hasNormals   = (mesh.normals.size() == vCount);
    const bool hasUvs       = (mesh.uvs.size() == vCount);
    const bool hasEdgeFlags = (mesh.vertexEdgeFlags.size() == vCount);
    const bool hasSoftW     = (mesh.vertexSoftWeights.size() == vCount);

    for (size_t vi = 0; vi < vCount; ++vi) {
        GpuVertex& gv = ml.vertices[vi];
        gv.pos        = mesh.positions[vi];
        gv.octNormal  = packOctNormal(hasNormals ? mesh.normals[vi] : Vec3f{0.0f, 1.0f, 0.0f});
        gv.uv         = hasUvs ? mesh.uvs[vi] : Vec2f{0.0f, 0.0f};
        gv.edgeFlags  = hasEdgeFlags ? mesh.vertexEdgeFlags[vi] : 0u;
        gv.pad        = hasSoftW
                            ? static_cast<u32>(std::clamp(mesh.vertexSoftWeights[vi], 0.0f, 1.0f) * 65535.0f + 0.5f)
                            : 0u;
    }

    ml.localSphere           = mesh.sphere;
    ml.hasAuthoredUv         = mesh.hasAuthoredUv;
    ml.hasCustomUvProjection = mesh.hasCustomUvProjection;
    ml.uvProjectionMatrix    = mesh.uvProjectionMatrix;
    ml.hasSoftWeights        = hasSoftW;
    if (recomputeCurvatureScale) {
        computeMeshCurvatureInvMax(mesh, ml.curvBendInvMax, ml.curvGaussInvMax);
    }

    for (auto& gml : ml.meshlets) {
        Aabb3f bb{};
        for (u32 k = 0; k < gml.vertexCount; ++k) {
            const u32 idxPos = gml.vertexOffset + k;
            if (idxPos < ml.meshletVertices.size()) {
                const u32 vIdx = ml.meshletVertices[idxPos];
                if (vIdx < ml.vertices.size()) bb.expand(ml.vertices[vIdx].pos);
            }
        }
        gml.boundCenter = bb.center();
        gml.boundRadius = std::max(bb.radius(), 1e-4f);
        gml.coneCutoff  = 1.0f; // Conservative: deformed normals may flip orientation
    }
    return true;
}

MeshletizedMesh buildMeshlets(const CanonicalMesh& mesh) {
    MeshletizedMesh out{};
    const size_t vCount = mesh.positions.size();
    const size_t iCount = mesh.indices.size();
    if (vCount == 0 || iCount < 3) return out;

    const size_t triCount = iCount / 3;
    for (size_t c = 0; c < triCount * 3; ++c) {
        if (mesh.indices[c] >= vCount) return out;
    }
    out.localSphere    = mesh.sphere;
    out.totalTriangles   = static_cast<u32>(triCount);
    out.isClosedSolid         = detectClosedSolid(mesh);
    out.hasAuthoredUv         = mesh.hasAuthoredUv;
    out.hasCustomUvProjection = mesh.hasCustomUvProjection;
    out.uvProjectionMatrix    = mesh.uvProjectionMatrix;
    out.hasCurvatureMask      = (mesh.triCurvatureMask.size() == triCount);
    out.hasSoftWeights   = (mesh.vertexSoftWeights.size() == vCount);
    out.materialTable    = mesh.materialPalette;

    // Topology & triangle-metadata hashes for fast deformation check.
    computeCanonicalMeshTopoHashes(mesh, out.indicesHash, out.triMetaHash);

    // 256-bin log2 95th-percentile curvature normalization (exact parity with Web curvBuildMeshState / curvFragEval).
    computeMeshCurvatureInvMax(mesh, out.curvBendInvMax, out.curvGaussInvMax);

    // 1. Pack canonical GPU vertices once (shared across LOD0 and compact LOD1!)
    out.vertices.resize(vCount);
    const bool hasNormals   = mesh.normals.size() == vCount;
    const bool hasUvs       = mesh.uvs.size() == vCount;
    const bool hasEdgeFlags = mesh.vertexEdgeFlags.size() == vCount;
    const bool hasSoftW     = out.hasSoftWeights;
    for (size_t i = 0; i < vCount; ++i) {
        GpuVertex& gv = out.vertices[i];
        gv.pos        = mesh.positions[i];
        gv.octNormal  = packOctNormal(hasNormals ? mesh.normals[i] : Vec3f{0.0f, 1.0f, 0.0f});
        gv.uv         = hasUvs ? mesh.uvs[i] : Vec2f{0.0f, 0.0f};
        gv.edgeFlags  = hasEdgeFlags ? mesh.vertexEdgeFlags[i] : 0u;
        gv.pad        = hasSoftW
                            ? static_cast<u32>(std::clamp(mesh.vertexSoftWeights[i], 0.0f, 1.0f) * 65535.0f + 0.5f)
                            : 0u;
    }

    // 2. Exact canonical LOD0 meshlets (preserving per-triangle material mask slots in bits [24..31]!)
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount) && !mesh.materialPalette.empty();
    if (!hasTriMats) {
        std::vector<u32> canonIds(triCount);
        for (size_t t = 0; t < triCount; ++t) canonIds[t] = static_cast<u32>(t);
        out.lod0MeshletCount = appendMeshletsForIndices(out, mesh, mesh.indices, 0u, &canonIds);
    } else {
        // Group triangles by clamped local material slot (0..255) so meshopt keeps exact per-triangle materials!
        std::unordered_map<u8, std::vector<u32>> grouped;
        std::unordered_map<u8, std::vector<u32>> groupedCanonIds;
        for (size_t t = 0; t < triCount; ++t) {
            const u8 slot = static_cast<u8>(std::min<u16>(mesh.triMaterialIds[t], 255u));
            auto& vec = grouped[slot];
            vec.push_back(mesh.indices[t * 3 + 0]);
            vec.push_back(mesh.indices[t * 3 + 1]);
            vec.push_back(mesh.indices[t * 3 + 2]);
            groupedCanonIds[slot].push_back(static_cast<u32>(t));
        }
        // Deterministic ascending slot order
        std::vector<u8> slots;
        slots.reserve(grouped.size());
        for (const auto& [s, _] : grouped) slots.push_back(s);
        std::sort(slots.begin(), slots.end());

        u32 totalLod0 = 0;
        for (u8 slot : slots) {
            totalLod0 += appendMeshletsForIndices(out, mesh, grouped[slot], slot, &groupedCanonIds[slot]);
        }
        out.lod0MeshletCount = totalLod0;
    }

    // 3. Optional source-owned silhouette proxy LOD1 (1 compact meshlet for sub-10px Solid viewport draws!)
    // Uses exact original vertices; Picking, Wireframe, Curvature, Path Tracer & Export always use LOD0.
    if (out.lod0MeshletCount > 1 && out.totalTriangles > 64) {
        const size_t targetTris = std::clamp<size_t>(out.totalTriangles / 8, 24, 56);
        std::vector<u32> lod1Indices(iCount);
        f32 resultError = 0.0f;
        const size_t lod1IndexCount = meshopt_simplify(
            lod1Indices.data(),
            mesh.indices.data(),
            iCount,
            &mesh.positions[0].x,
            vCount,
            sizeof(Vec3f),
            targetTris * 3,
            0.12f,
            meshopt_SimplifyPermissive,
            &resultError);
        if (lod1IndexCount >= 12 && lod1IndexCount < iCount / 2) {
            lod1Indices.resize(lod1IndexCount);
            out.lod1MeshletOffset = static_cast<u32>(out.meshlets.size());
            out.lod1MeshletCount  = appendMeshletsForIndices(out, mesh, lod1Indices, 0u);
        }
    }

    return out;
}

bool computeSurfaceSampleAreas(const f32* posPtr, u32 vertCount,
                               const u32* idxPtr, u32 triCount,
                               const f64 cols9[9],
                               f64& outTotalArea,
                               f64* outCumAreas,
                               const char** outError) {
    outTotalArea = 0.0;
    if (!posPtr || !idxPtr || !cols9 || !outCumAreas || vertCount == 0u || triCount == 0u) {
        if (outError) *outError = "Object Cloner needs a nondegenerate surface";
        return false;
    }
    const f64 m0 = cols9[0], m1 = cols9[1], m2 = cols9[2];
    const f64 m3 = cols9[3], m4 = cols9[4], m5 = cols9[5];
    const f64 m6 = cols9[6], m7 = cols9[7], m8 = cols9[8];
    f64 total = 0.0;
    for (u32 f = 0; f < triCount; ++f) {
        const u32 ia = idxPtr[f * 3u], ib = idxPtr[f * 3u + 1u], ic = idxPtr[f * 3u + 2u];
        if (ia >= vertCount || ib >= vertCount || ic >= vertCount) {
            if (outError) *outError = "Surface sampler index out of bounds";
            return false;
        }
        const size_t a = static_cast<size_t>(ia) * 3u, b = static_cast<size_t>(ib) * 3u, c = static_cast<size_t>(ic) * 3u;
        const f64 ax = posPtr[a], ay = posPtr[a + 1], az = posPtr[a + 2];
        const f64 bx = posPtr[b], by = posPtr[b + 1], bz = posPtr[b + 2];
        const f64 cx = posPtr[c], cy = posPtr[c + 1], cz = posPtr[c + 2];
        const f64 ux = bx - ax, uy = by - ay, uz = bz - az;
        const f64 vx = cx - ax, vy = cy - ay, vz = cz - az;
        const f64 x = uy * vz - uz * vy, y = uz * vx - ux * vz, z = ux * vy - uy * vx;
        const f64 tx = m0 * x + m3 * y + m6 * z;
        const f64 ty = m1 * x + m4 * y + m7 * z;
        const f64 tz = m2 * x + m5 * y + m8 * z;
        total += std::sqrt(tx * tx + ty * ty + tz * tz);
        outCumAreas[f] = total;
    }
    if (!(total > 0.0) || !std::isfinite(total)) {
        if (outError) *outError = "Object Cloner needs a nondegenerate surface";
        return false;
    }
    outTotalArea = total;
    return true;
}

bool sampleSurfacePointsLcgContinue(const f32* posPtr, u32 vertCount,
                                    const u32* idxPtr, const f64* cumAreas, u32 triCount,
                                    f64 totalArea, u64 stride, u32 count, u32& inOutSeed,
                                    f64* outSamples6,
                                    const char** outError) {
    if (!posPtr || !idxPtr || !cumAreas || (!outSamples6 && count > 0u) ||
        !std::isfinite(totalArea) || !(totalArea > 0.0) || triCount == 0u || stride == 0u) {
        if (outError) *outError = "Invalid surface sampling inputs";
        return false;
    }
    if (count == 0u) return true;
    u32 seed = inOutSeed;
    const bool hasSkip = stride > 1u;
    const auto [skipMul, skipAdd] = hasSkip ? lcg32Jump(3ull * (stride - 1ull)) : std::pair<u32, u32>{1u, 0u};
    auto nextRand = [&]() -> f64 {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<f64>(seed) / 4294967296.0;
    };
    for (u32 i = 0; i < count; ++i) {
        const f64 area = nextRand() * totalArea;
        u32 lo = 0u, hi = triCount - 1u;
        while (lo < hi) {
            const u32 mid = (lo + hi) >> 1u;
            if (cumAreas[mid] <= area) lo = mid + 1u;
            else hi = mid;
        }
        const u32 ia = idxPtr[lo * 3u], ib = idxPtr[lo * 3u + 1u], ic = idxPtr[lo * 3u + 2u];
        if (ia >= vertCount || ib >= vertCount || ic >= vertCount) {
            if (outError) *outError = "Surface sampler index out of bounds";
            return false;
        }
        const size_t a = static_cast<size_t>(ia) * 3u, b = static_cast<size_t>(ib) * 3u, c = static_cast<size_t>(ic) * 3u;
        const f64 u = std::sqrt(nextRand());
        const f64 v = nextRand();
        const f64 w0 = 1.0 - u, w1 = u * (1.0 - v), w2 = u * v;
        const f64 ax = posPtr[a], ay = posPtr[a + 1], az = posPtr[a + 2];
        const f64 bx = posPtr[b], by = posPtr[b + 1], bz = posPtr[b + 2];
        const f64 cx = posPtr[c], cy = posPtr[c + 1], cz = posPtr[c + 2];
        const f64 ux = bx - ax, uy = by - ay, uz = bz - az;
        const f64 vx = cx - ax, vy = cy - ay, vz = cz - az;
        const f64 nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const f64 len = std::sqrt(nx * nx + ny * ny + nz * nz);
        const f64 invLen = len > 0.0 ? (1.0 / len) : 0.0;
        const size_t o = static_cast<size_t>(i) * 6u;
        outSamples6[o + 0] = ax * w0 + bx * w1 + cx * w2;
        outSamples6[o + 1] = ay * w0 + by * w1 + cy * w2;
        outSamples6[o + 2] = az * w0 + bz * w1 + cz * w2;
        outSamples6[o + 3] = len > 0.0 ? (nx * invLen) : 0.0;
        outSamples6[o + 4] = len > 0.0 ? (ny * invLen) : 1.0;
        outSamples6[o + 5] = len > 0.0 ? (nz * invLen) : 0.0;
        if (hasSkip) seed = skipMul * seed + skipAdd;
    }
    inOutSeed = seed;
    return true;
}

bool sampleSurfacePointsLcgRange(const f32* posPtr, u32 vertCount,
                                 const u32* idxPtr, const f64* cumAreas, u32 triCount,
                                 f64 totalArea, u64 first, u64 stride, u32 count, u32 seed,
                                 f64* outSamples6,
                                 u32* outNextSeed,
                                 const char** outError) {
    if (!posPtr || !idxPtr || !cumAreas || (!outSamples6 && count > 0u) ||
        !std::isfinite(totalArea) || !(totalArea > 0.0) || triCount == 0u || stride == 0u) {
        if (outError) *outError = "Invalid surface sampling inputs";
        return false;
    }
    u32 curSeed = lcg32Advance(seed, 3ull * first);
    if (!sampleSurfacePointsLcgContinue(posPtr, vertCount, idxPtr, cumAreas, triCount,
                                        totalArea, stride, count, curSeed, outSamples6, outError)) {
        return false;
    }
    if (outNextSeed) *outNextSeed = curSeed;
    return true;
}

bool sampleSurfacePointsLcg(const f32* posPtr, u32 vertCount,
                            const u32* idxPtr, const f64* cumAreas, u32 triCount,
                            f64 totalArea, u32 count, u32 seed,
                            f64* outSamples6,
                            const char** outError) {
    return sampleSurfacePointsLcgRange(posPtr, vertCount, idxPtr, cumAreas, triCount,
                                       totalArea, 0u, 1u, count, seed, outSamples6, nullptr, outError);
}

} // namespace frame

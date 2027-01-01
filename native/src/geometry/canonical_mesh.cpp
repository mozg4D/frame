#include "geometry/canonical_mesh.hpp"
#include "geometry/retopology.hpp"
#include "geometry/mesh_incidence.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

namespace {

void finishMeshlet(GpuMeshlet& group, const MeshletizedMesh& out) {
    auto point = [&](u32 local) { return out.vertices[out.meshletVertices[group.vertexOffset + local]].pos; };
    Aabb3f box{};
    for (u32 i = 0; i < group.vertexCount; ++i) box.expand(point(i));
    group.boundCenter = box.min * 0.5f + box.max * 0.5f;
    f32 radius2 = 0;
    for (u32 i = 0; i < group.vertexCount; ++i) {
        const auto delta = point(i) - group.boundCenter;
        radius2 = std::max(radius2, dot(delta, delta));
    }
    group.boundRadius = std::nextafter(std::sqrt(radius2), std::numeric_limits<f32>::infinity());
}

u32 appendMeshlets(MeshletizedMesh& out, const CanonicalMesh& mesh,
                   std::span<const u32> indices, bool exact) {
    const u32 count = static_cast<u32>(indices.size() / 3);
    const u32 first = static_cast<u32>(out.meshlets.size());
    const bool edges = exact && mesh.triEdgeFlags.size() == count;
    const bool curvature = exact && mesh.triCurvatureMask.size() == count;
    if (exact) {
        out.meshlets.reserve((count + kMaxMeshletTriangles - 1) / kMaxMeshletTriangles + 2);
        out.meshletTriangles.reserve(count + 2 * kMaxMeshletTriangles);
        out.meshletTriToCanonTri.reserve(count);
    }

    // The current group's vertex range doubles as a breadth-first queue.
    // Consume each corner once, including at high-valence poles. Restart at
    // the first remaining source triangle for disconnected components.
    geometry::TriangleRings rings(mesh.positions.size(), indices);
    constexpr u8 missing = kMaxMeshletVertices;
    std::vector<u8> local(mesh.positions.size(), missing), emitted(count, 0);
    u32 seed = 0;
    while (seed < count) {
        GpuMeshlet group{};
        group.vertexOffset = static_cast<u32>(out.meshletVertices.size());
        group.triangleOffset = static_cast<u32>(out.meshletTriangles.size());
        u32 cursor = group.vertexOffset;
        while (group.triangleCount < kMaxMeshletTriangles && seed < count) {
            u32 t = seed;
            while (cursor < out.meshletVertices.size()) {
                auto& corner = rings.head[out.meshletVertices[cursor]];
                while (corner != kInvalidU32 && emitted[corner / 3]) corner = rings.next[corner];
                if (corner != kInvalidU32) { t = corner / 3; break; }
                ++cursor;
            }
            const u32* v = indices.data() + 3 * t;
            const u32 needed = (local[v[0]] == missing) +
                               (local[v[1]] == missing && v[1] != v[0]) +
                               (local[v[2]] == missing && v[2] != v[0] && v[2] != v[1]);
            if (group.vertexCount + needed > kMaxMeshletVertices) break;
            u32 word = 0;
            for (u32 k = 0; k < 3; ++k) {
                auto& id = local[v[k]];
                if (id == missing) {
                    id = static_cast<u8>(group.vertexCount++);
                    out.meshletVertices.push_back(v[k]);
                }
                word |= static_cast<u32>(id) << (8 * k);
            }
            if (exact) out.meshletTriToCanonTri.push_back(t);
            if (edges) {
                const u8 flags = mesh.triEdgeFlags[t];
                word |= kTriHasEdgeMaskBit;
                if (flags & 1) word |= kTriEdgeBcBit;
                if (flags & 2) word |= kTriEdgeCaBit;
                if (flags & 4) word |= kTriEdgeAbBit;
            }
            if (curvature && mesh.triCurvatureMask[t]) word |= kTriCurvatureMaskBit;
            out.meshletTriangles.push_back(word);
            ++group.triangleCount;
            emitted[t] = 1;
            while (seed < count && emitted[seed]) ++seed;
        }
        finishMeshlet(group, out);
        out.meshlets.push_back(group);
        for (u32 k = 0; k < group.vertexCount; ++k) local[out.meshletVertices[group.vertexOffset + k]] = missing;
    }
    return static_cast<u32>(out.meshlets.size()) - first;
}

} // namespace

std::vector<std::vector<u32>> CanonicalMesh::facesByMaterial() const {
    std::vector<std::vector<u32>> groups(materialPalette.size());
    triMaterialIds.visit([&](const auto& ids) {
        std::vector<u32> counts(groups.size());
        for (u32 slot : ids) if (slot && slot <= counts.size()) ++counts[slot - 1];
        for (size_t i = 0; i < counts.size(); ++i) groups[i].reserve(counts[i]);
        for (size_t i = 0; i < ids.size(); ++i) {
            const u32 slot = ids[i];
            if (slot && slot <= groups.size()) groups[slot - 1].push_back(static_cast<u32>(i));
        }
    });
    return groups;
}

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

// A shading split duplicates exactly one source row. Its authored ID,
// auxiliary channels and optional Morph parent follow the same index.
struct ShadingSplits {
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
    CanonicalMesh& mesh;
    std::vector<u32>* sources;
    const size_t count = mesh.positions.size();
    const bool track = mesh.sourceRows.count && mesh.sourceRows.count + mesh.sourceRows.extra.size() == count;
    const bool edgeFlags = mesh.vertexEdgeFlags.size() == count;
    const bool weights = mesh.vertexSoftWeights.size() == count;
    const bool hasUvs = mesh.uvs.size() == count;
    std::optional<std::unordered_map<SplitKey, u32, SplitHash>> rows;

    u32 row(u32 v, u32 component, Vec3f normal, Vec2f uv) {
        if (!rows) rows.emplace();
        const SplitKey key{(static_cast<u64>(v) << 32u) | component, std::bit_cast<u64>(uv)};
        const auto [it, added] = rows->try_emplace(key, static_cast<u32>(mesh.positions.size()));
        if (added) append(v, normal, uv);
        return it->second;
    }

    void append(u32 v, Vec3f normal, Vec2f uv) {
        if (sources) sources->push_back(v);
        if (track) mesh.sourceRows.extra.push_back(mesh.sourceRows.source(v));
        mesh.positions.push_back(mesh.positions[v]);
        mesh.normals.push_back(normal);
        if (hasUvs) mesh.uvs.push_back(uv);
        if (edgeFlags) mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[v]);
        if (weights) mesh.vertexSoftWeights.push_back(mesh.vertexSoftWeights[v]);
    }
};

void computeShadingNormalsImpl(CanonicalMesh& mesh,
                               std::span<const std::byte> cornerUvs,
                               bool useHardEdgePairs,
                               std::span<const u32> hardEdgePairs,
                               bool preserveRows = false,
                               std::vector<u32>* splitSources = nullptr) {
    if (!useHardEdgePairs) mesh.patchHardEdges.reset();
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
    // Match writeCreaseSettings and classifyEdgeCrease. Authoring stays in double.
    // Round only the compared cosines to the shader's precision and keep ties smooth.
    const f32 threshold = polygonCreaseCos(mesh.creaseAngleDeg);

    using geometry::nextCorner;
    using geometry::prevCorner;
    auto coords = geometry::positionRows(positions);
    const auto hard = geometry::hardEdgeSet(coords, hardEdgePairs);
    auto vertex = [&](u32 c) { return coords[indices[c]]; };
    std::vector<Vec3d> faceAreaD(triCount, Vec3d{0.0, 0.0, 0.0});
    std::vector<Vec3d> faceUnitND(triCount, Vec3d{0.0, 1.0, 0.0});
    std::vector<u8>    faceValid(triCount, 0u);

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
    }

    std::vector<u32> parent(cornerCount, kInvalidU32);
    std::vector<Vec3f> fanNormal(cornerCount);
    {
        auto mate = geometry::edgeMates(std::span{indices}.first(cornerCount), coords, faceValid);
        for (u32 c = 0; c < cornerCount; ++c) {
            const u32 m = mate[c];
            if (m >= cornerCount || m < c) continue;
            const bool crease = useHardEdgePairs
                ? hard.contains(geometry::edgeKey(vertex(c), vertex(nextCorner(c))))
                : static_cast<f32>(geometry::dihedralCos(faceUnitND[c / 3], faceUnitND[m / 3],
                                                        vertex(c) == vertex(m))) < threshold;
            if (crease) mate[c] = mate[m] = geometry::omitted;
        }

        // Walk each fan in both directions, transporting winding just as in
        // smoothWGSL. A reversed face needs the opposite alias for shading.
        for (u32 root = 0; root < cornerCount; ++root) {
            if (parent[root] != kInvalidU32) continue;
            parent[root] = root;
            if (!faceValid[root / 3]) continue;
            Vec3d sum = faceAreaD[root / 3];
            u32 opposite = kInvalidU32;
            for (u32 edge : {root, prevCorner(root)}) {
                bool flip = false;
                while (mate[edge] < cornerCount) {
                    const u32 m = mate[edge];
                    const bool starts = vertex(m) == vertex(root);
                    const u32 current = starts ? m : nextCorner(m);
                    if (parent[current] != kInvalidU32) break;
                    flip ^= vertex(edge) == vertex(m);
                    if (flip && opposite == kInvalidU32) opposite = current;
                    parent[current] = flip ? opposite : root;
                    const auto area = faceAreaD[current / 3];
                    sum = flip ? sum - area : sum + area;
                    edge = starts ? prevCorner(m) : current;
                }
            }
            const f64 len = length(sum);
            if (len > 1e-24) {
                fanNormal[root] = (sum * (1.0 / len)).toFloat();
                if (opposite != kInvalidU32) fanNormal[opposite] = fanNormal[root] * -1.f;
            }
        }
    }
    auto smoothNormal = [&](u32 comp, size_t face) {
        const auto n = fanNormal[comp];
        return dot(n, n) > 0 ? n : faceUnitND[face].toFloat();
    };

    if (preserveRows && useHardEdgePairs) {
        normals.assign(origVCount, Vec3f{0.f, 1.f, 0.f});
        for (size_t c = 0; c < cornerCount; ++c)
            if (faceValid[c / 3]) normals[indices[c]] = smoothNormal(parent[c], c / 3);
        return;
    }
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
        ShadingSplits splits(mesh, splitSources);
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
                const Vec2f corner = useCornerUvs ? uv : keepOrigUvs ? uvs[v] : Vec2f{};
                indices[c] = splits.row(v, comp, smoothNormal(comp, face), corner);
            }
        }
        return;
    }

    // Emit deduplicated shading aliases keyed by (smoothComponent, UV, edgeFlag)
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
    if (useHardEdgePairs) mesh.patchHardEdges = geometry::remapHardEdges(hardEdgePairs, indices, newIdx);
    indices = std::move(newIdx);
}

} // namespace

bool CanonicalMesh::assignCornerUvs(std::span<const Vec2f> values, std::vector<u32>* splitSources,
                                     std::optional<std::span<const u32>> faces, std::span<const u8> membership) {
    if (splitSources) splitSources->clear();
    const size_t n = positions.size(), triangles = indices.size() / 3;
    const size_t count = faces ? faces->size() : triangles;
    if (n > kInvalidU32 || indices.size() % 3 || count > triangles || values.size() != count * 3) return false;
    std::vector<u8> written(n);
    if (count < triangles) {
        if (membership.size() != triangles || uvs.size() != n) return false;
        // Corners outside the edit retain the original row and coordinates.
        for (size_t i = 0; i < triangles; ++i) if (!membership[i]) {
            for (size_t c = 3 * i; c < 3 * i + 3; ++c) {
                if (indices[c] >= n) return false;
                written[indices[c]] = 1;
            }
        }
    }
    uvs.resize(n);
    normals.resize(n, {0,1,0});
    if (!vertexEdgeFlags.empty()) vertexEdgeFlags.resize(n);
    if (!vertexSoftWeights.empty()) vertexSoftWeights.resize(n);
    std::vector<size_t> offsets;
    for (size_t i = 0; i < count; ++i) {
        const size_t face = faces ? (*faces)[i] : i;
        if (face >= triangles) return false;
        for (size_t k = 0; k < 3; ++k) {
            auto& v = indices[face * 3 + k];
            if (v >= n) return false;
            const Vec2f uv = values[i * 3 + k];
            if (!written[v]) {
                written[v] = 1;
                uvs[v] = uv;
            } else if (std::bit_cast<u64>(uvs[v]) != std::bit_cast<u64>(uv)) {
                if (offsets.empty()) offsets.resize(n + 1);
                ++offsets[v];
            }
        }
    }
    if (!offsets.empty()) {
        // Group only divergent corners by original row. Reuse the incidence
        // array for one exact representative of each new UV.
        size_t end = 0;
        for (auto& offset : offsets) {
            end += offset;
            offset = end;
        }
        std::vector<size_t> refs(end);
        for (size_t i = 0; i < count; ++i) {
            const size_t face = faces ? (*faces)[i] : i;
            for (size_t k = 0; k < 3; ++k) {
                const u32 v = indices[face * 3 + k];
                const size_t c = i * 3 + k;
                if (std::bit_cast<u64>(uvs[v]) != std::bit_cast<u64>(values[c])) refs[--offsets[v]] = c;
            }
        }
        const auto bits = [&](size_t c) { return std::bit_cast<u64>(values[c]); };
        size_t unique = 0;
        for (size_t v = 0; v < n; ++v) {
            const size_t lo = offsets[v], hi = offsets[v + 1];
            offsets[v] = unique;
            if (hi == lo) continue;
            // A pair already has all equal values adjacent.
            if (hi > lo + 2)
                std::sort(refs.begin() + lo, refs.begin() + hi, [&](size_t a, size_t b) { return bits(a) < bits(b); });
            for (size_t i = lo; i < hi; ++i) {
                const size_t c = refs[i];
                if (i == lo || bits(c) != bits(refs[unique - 1])) {
                    if (n + unique >= kInvalidU32) return false;
                    refs[unique++] = c;
                }
                const size_t at = faces ? size_t((*faces)[c / 3]) * 3 + c % 3 : c;
                indices[at] = static_cast<u32>(n + unique - 1);
            }
        }
        offsets[n] = unique;
        ShadingSplits splits(*this, splitSources);
        const size_t total = n + unique;
        positions.reserve(total);
        normals.reserve(total);
        uvs.reserve(total);
        if (splits.edgeFlags) vertexEdgeFlags.reserve(total);
        if (splits.weights) vertexSoftWeights.reserve(total);
        if (splits.track) sourceRows.extra.reserve(total - sourceRows.count);
        if (splitSources) splitSources->reserve(unique);
        for (size_t v = 0; v < n; ++v)
            for (size_t i = offsets[v]; i < offsets[v + 1]; ++i)
                splits.append(static_cast<u32>(v), normals[v], values[refs[i]]);
    }
    hasAuthoredUv = true;
    return true;
}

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

void CanonicalMesh::computePatchAliasNormals(std::span<const u32> hardEdgePairs) {
    computeShadingNormalsImpl(*this, {}, true, hardEdgePairs, true);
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
    mesh.triMaterialIds.visit([&](const auto& ids) { for (u32 mid : ids) mix(mid); });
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

    for (auto& group : ml.meshlets) finishMeshlet(group, ml);
    return true;
}

bool MeshletizedMesh::syncMaterialTable(const CanonicalMesh& mesh) {
    bool changed = materialTable.size() != mesh.materialPalette.size();
    if (!changed && materialTable.empty()) return false;
    materialTable = mesh.materialPalette;
    // Raster and DXR enumerate LOD0 triangles in the same meshlet order.
    const bool wide = materialTable.size() > UINT16_MAX;
    mesh.triMaterialIds.visit([&](const auto& ids) {
        const bool masked = !materialTable.empty() && ids.size() == totalTriangles;
        // A mask edit (or Undo) can paint a different face with the same palette.
        for (size_t i = 0; !changed && i < meshletTriToCanonTri.size(); ++i) {
            u32 old = meshletTriangles[i] >> 24;
            if (wide) old = materialHigh[i];
            else if (!materialHigh.empty()) old |= ((materialHigh[i / 4] >> ((i % 4) * 8)) & 255u) << 8;
            changed = old != (masked ? ids[meshletTriToCanonTri[i]] : 0u);
        }
        if (!changed) return;
        materialHigh.assign(wide ? totalTriangles : materialTable.size() > UINT8_MAX ? (size_t(totalTriangles) + 3) / 4 : 0, 0);
        for (size_t i = 0; i < meshletTriToCanonTri.size(); ++i) {
            const u32 slot = masked ? ids[meshletTriToCanonTri[i]] : 0;
            meshletTriangles[i] = (meshletTriangles[i] & 0xffffffu) | (slot << 24);
            if (wide) materialHigh[i] = slot;
            else if (!materialHigh.empty()) materialHigh[i / 4] |= (slot >> 8) << ((i % 4) * 8);
        }
    });
    return changed;
}

MeshletizedMesh buildMeshlets(const CanonicalMesh& mesh, bool silhouetteLod) {
    MeshletizedMesh out{};
    const size_t vCount = mesh.positions.size();
    const size_t iCount = mesh.indices.size();
    if (vCount == 0 || iCount < 3 || iCount % 3 || iCount > kInvalidU32 || vCount > kInvalidU32) return out;

    const size_t triCount = iCount / 3;
    for (const auto& p : mesh.positions)
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return out;
    geometry::OpticalVolume volume;
    for (size_t i = 0; i < iCount; i += 3) {
        const u32 a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (a >= vCount || b >= vCount || c >= vCount) return out;
        volume.add(mesh.positions[a], mesh.positions[b], mesh.positions[c]);
    }
    out.localSphere    = mesh.sphere;
    out.totalTriangles   = static_cast<u32>(triCount);
    out.winding               = volume.winding();
    out.hasAuthoredUv         = mesh.hasAuthoredUv;
    out.hasCustomUvProjection = mesh.hasCustomUvProjection;
    out.uvProjectionMatrix    = mesh.uvProjectionMatrix;
    out.hasCurvatureMask      = (mesh.triCurvatureMask.size() == triCount);
    out.hasSoftWeights   = (mesh.vertexSoftWeights.size() == vCount);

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

    out.lod0MeshletCount = appendMeshlets(out, mesh, mesh.indices, true);

    out.syncMaterialTable(mesh);

    // The sub-10px Solid proxy borrows the source vertex buffer. Keep exact
    // geometry when it cannot be reduced safely to at most two groups.
    if (silhouetteLod && out.lod0MeshletCount > 1 && out.totalTriangles > 64) {
        auto proxy = mesh.indices;
        cad::reduceProxy(mesh.positions, proxy, std::clamp(out.totalTriangles / 8, 24u, 56u),
                         cad::ProxyPurpose::Silhouette);
        if (proxy.size() >= 12 && proxy.size() < iCount / 2 && proxy.size() <= 6 * kMaxMeshletTriangles) {
            const size_t vertices = out.meshletVertices.size();
            const u32 groups = appendMeshlets(out, mesh, proxy, false);
            if (groups <= 2) {
                out.lod1MeshletOffset = out.lod0MeshletCount;
                out.lod1MeshletCount = groups;
            } else {
                // Disconnected pieces can exhaust local rows before the triangle limit.
                out.meshlets.resize(out.lod0MeshletCount);
                out.meshletVertices.resize(vertices);
                out.meshletTriangles.resize(triCount);
            }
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

bool sampleSurfacePointsLcgRange(std::span<const SurfaceSampleSource> sources,
                                 u64 first, u64 stride, u32 count, u32& inOutSeed,
                                 f64* outSamples6, u32* outSources, const char** outError) {
    const f64 totalArea = sources.empty() ? 0.0 : sources.back().cumulativeWorldArea;
    if ((!outSamples6 && count > 0u) || !std::isfinite(totalArea) || !(totalArea > 0.0) || !stride) {
        if (outError) *outError = "Invalid surface sampling inputs";
        return false;
    }
    u32 seed = first ? lcg32Advance(inOutSeed, 3ull * first) : inOutSeed;
    const bool hasSkip = stride > 1u;
    const auto [skipMul, skipAdd] = hasSkip ? lcg32Jump(3ull * (stride - 1ull)) : std::pair<u32, u32>{1u, 0u};
    auto nextRand = [&]() -> f64 {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<f64>(seed) / 4294967296.0;
    };
    for (u32 i = 0; i < count; ++i) {
        const f64 worldArea = nextRand() * totalArea;
        size_t source = 0u, end = sources.size() - 1;
        while (source < end) {
            const size_t mid = source + (end - source) / 2;
            if (sources[mid].cumulativeWorldArea <= worldArea) source = mid + 1;
            else end = mid;
        }
        if (outSources) outSources[i] = static_cast<u32>(source);
        const auto& target = sources[source];
        const auto* posPtr = target.positions;
        const auto* idxPtr = target.indices;
        const auto* cumAreas = target.cumulative;
        const u32 vertCount = target.vertexCount;
        if (!posPtr || !idxPtr || !cumAreas || !target.triangleCount || !(target.areaScale > 0.0)) {
            if (outError) *outError = "Invalid surface sampling inputs";
            return false;
        }
        const f64 previous = source ? sources[source - 1].cumulativeWorldArea : 0.0;
        const f64 area = (worldArea - previous) / target.areaScale;
        u32 lo = 0u, hi = target.triangleCount - 1u;
        while (lo < hi) {
            const u32 mid = lo + (hi - lo) / 2u;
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

} // namespace frame

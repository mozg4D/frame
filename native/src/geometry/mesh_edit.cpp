#include "geometry/mesh_edit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace frame::mesh_edit {

namespace {

f32 calcPosWeldEps(const CanonicalMesh& mesh) {
    const f32 r = std::max(mesh.sphere.r, 1e-3f);
    return std::max(r * 1e-5f, 1e-6f);
}

u64 packPosCellKey(i64 qx, i64 qy, i64 qz) {
    const u64 ux = static_cast<u64>(qx) & 0x1FFFFFull;
    const u64 uy = static_cast<u64>(qy) & 0x1FFFFFull;
    const u64 uz = static_cast<u64>(qz) & 0x1FFFFFull;
    return ux | (uy << 21) | (uz << 42);
}

f32 distSqPointToSegment(Vec3f p, Vec3f a, Vec3f b) {
    const Vec3f ab = b - a;
    const f32 len2 = dot(ab, ab);
    if (len2 < 1e-12f) return dot(p - a, p - a);
    const f32 t = std::clamp(dot(p - a, ab) / len2, 0.0f, 1.0f);
    const Vec3f q = a + ab * t;
    return dot(p - q, p - q);
}

template <typename T>
void insertUniqueSorted(std::vector<T>& v, const T& val) {
    auto it = std::lower_bound(v.begin(), v.end(), val);
    if (it == v.end() || !(*it == val)) v.insert(it, val);
}

template <typename T>
void toggleSorted(std::vector<T>& v, const T& val) {
    auto it = std::lower_bound(v.begin(), v.end(), val);
    if (it != v.end() && *it == val) v.erase(it);
    else v.insert(it, val);
}

void compactOrphanVertices(CanonicalMesh& mesh) {
    const size_t vc = mesh.positions.size();
    if (vc == 0) return;

    std::vector<u32> remap(vc, kInvalidU32);
    u32 nextV = 0;
    for (u32 idx : mesh.indices) {
        if (idx < vc && remap[idx] == kInvalidU32) {
            remap[idx] = nextV++;
        }
    }
    if (nextV == vc) return;

    const bool hasN = (mesh.normals.size() == vc);
    const bool hasU = (mesh.uvs.size() == vc);
    const bool hasE = (mesh.vertexEdgeFlags.size() == vc);

    std::vector<Vec3f> newPos(nextV);
    std::vector<Vec3f> newNorm(hasN ? nextV : 0);
    std::vector<Vec2f> newUv(hasU ? nextV : 0);
    std::vector<u32>   newEf(hasE ? nextV : 0);

    for (size_t v = 0; v < vc; ++v) {
        const u32 nv = remap[v];
        if (nv == kInvalidU32) continue;
        newPos[nv] = mesh.positions[v];
        if (hasN) newNorm[nv] = mesh.normals[v];
        if (hasU) newUv[nv]   = mesh.uvs[v];
        if (hasE) newEf[nv]   = mesh.vertexEdgeFlags[v];
    }
    for (u32& idx : mesh.indices) {
        if (idx < vc) idx = remap[idx];
    }

    mesh.positions = std::move(newPos);
    if (hasN) mesh.normals = std::move(newNorm);
    if (hasU) mesh.uvs     = std::move(newUv);
    if (hasE) mesh.vertexEdgeFlags = std::move(newEf);
}

} // namespace

LogicalMeshTopology LogicalMeshTopology::build(const CanonicalMesh& mesh) {
    LogicalMeshTopology topo{};
    const size_t vc = mesh.positions.size();
    if (vc == 0) return topo;

    topo.vertToLogical.resize(vc, 0u);
    const f32 eps = calcPosWeldEps(mesh);
    const f32 weldRadius = eps * 2.0f;
    const f32 weldRadSq  = weldRadius * weldRadius;
    // Cell width slightly larger than weldRadius guarantees |floor(a/C) - floor(b/C)| <= 1 for all |a - b| <= weldRadius!
    const f64 invCell = 1.0 / (static_cast<f64>(weldRadius) * 1.01);

    std::unordered_map<u64, std::vector<u32>> buckets;
    buckets.reserve(vc);

    for (size_t v = 0; v < vc; ++v) {
        const Vec3f& p = mesh.positions[v];
        const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(p.x) * invCell));
        const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(p.y) * invCell));
        const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(p.z) * invCell));
        const u64 centerKey = packPosCellKey(qx, qy, qz);
        u32 foundLog = kInvalidU32;
        if (auto it = buckets.find(centerKey); it != buckets.end()) {
            for (u32 lid : it->second) {
                const Vec3f d = topo.logicalPositions[lid] - p;
                if (dot(d, d) <= weldRadSq) {
                    foundLog = lid;
                    break;
                }
            }
        }
        if (foundLog == kInvalidU32) {
            f32 bestD2 = weldRadSq;
            for (i64 dz = -1; dz <= 1; ++dz) {
                for (i64 dy = -1; dy <= 1; ++dy) {
                    for (i64 dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0 && dz == 0) continue;
                        auto it = buckets.find(packPosCellKey(qx + dx, qy + dy, qz + dz));
                        if (it == buckets.end()) continue;
                        for (u32 lid : it->second) {
                            const Vec3f d = topo.logicalPositions[lid] - p;
                            const f32 d2 = dot(d, d);
                            if (d2 <= bestD2) {
                                bestD2   = d2;
                                foundLog = lid;
                            }
                        }
                    }
                }
            }
        }
        if (foundLog == kInvalidU32) {
            foundLog = static_cast<u32>(topo.logicalPositions.size());
            topo.logicalPositions.push_back(p);
            topo.logicalToAliases.emplace_back();
            buckets[centerKey].push_back(foundLog);
        }
        topo.vertToLogical[v] = foundLog;
        topo.logicalToAliases[foundLog].push_back(static_cast<u32>(v));
    }

    // Build unique logical edges & incident triangle list
    const size_t triCount = mesh.indices.size() / 3;
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeMap;
    edgeMap.reserve(triCount * 2);

    for (size_t t = 0; t < triCount; ++t) {
        const u32 l0 = topo.vertToLogical[mesh.indices[t * 3 + 0]];
        const u32 l1 = topo.vertToLogical[mesh.indices[t * 3 + 1]];
        const u32 l2 = topo.vertToLogical[mesh.indices[t * 3 + 2]];
        const EdgeKey es[3] = {EdgeKey::make(l0, l1), EdgeKey::make(l1, l2), EdgeKey::make(l2, l0)};
        for (const EdgeKey& ek : es) {
            if (ek.a == ek.b) continue;
            auto [it, inserted] = edgeMap.emplace(ek, static_cast<u32>(topo.uniqueEdges.size()));
            if (inserted) {
                topo.uniqueEdges.push_back(ek);
                topo.edgeIncidentTris.emplace_back();
            }
            topo.edgeIncidentTris[it->second].push_back(static_cast<u32>(t));
        }
    }

    return topo;
}

void ComponentSelection::selectVertex(u32 logV, bool add, bool toggle) {
    if (!add && !toggle) vertices.clear();
    if (toggle) toggleSorted(vertices, logV);
    else        insertUniqueSorted(vertices, logV);
}

void ComponentSelection::selectEdge(EdgeKey e, bool add, bool toggle) {
    if (!add && !toggle) edges.clear();
    if (toggle) toggleSorted(edges, e);
    else        insertUniqueSorted(edges, e);
}

void ComponentSelection::selectFace(u32 triIdx, bool add, bool toggle) {
    if (!add && !toggle) faces.clear();
    if (toggle) toggleSorted(faces, triIdx);
    else        insertUniqueSorted(faces, triIdx);
}

std::vector<u32> ComponentSelection::affectedLogicalVertices(const CanonicalMesh& mesh,
                                                             const LogicalMeshTopology& topo,
                                                             EditMode mode) const {
    std::vector<u32> out;
    const size_t triCount = mesh.indices.size() / 3;

    if (mode == EditMode::Vertex) {
        for (u32 lv : vertices) {
            if (lv < topo.logicalPositions.size()) out.push_back(lv);
        }
    } else if (mode == EditMode::Edge) {
        for (const EdgeKey& e : edges) {
            if (e.a < topo.logicalPositions.size()) out.push_back(e.a);
            if (e.b < topo.logicalPositions.size()) out.push_back(e.b);
        }
    } else if (mode == EditMode::Polygon) {
        for (u32 f : faces) {
            if (f >= triCount) continue;
            for (u32 c = 0; c < 3; ++c) {
                const u32 vi = mesh.indices[f * 3 + c];
                if (vi < topo.vertToLogical.size()) out.push_back(topo.vertToLogical[vi]);
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

ComponentPickHit pickComponentOnTriangle(const CanonicalMesh& mesh,
                                         const LogicalMeshTopology& topo,
                                         u32 triIdx,
                                         Vec3f hitLocal) {
    ComponentPickHit res{};
    const size_t triCount = mesh.indices.size() / 3;
    if (triIdx >= triCount) return res;

    const u32 i0 = mesh.indices[triIdx * 3 + 0];
    const u32 i1 = mesh.indices[triIdx * 3 + 1];
    const u32 i2 = mesh.indices[triIdx * 3 + 2];
    const u32 l0 = topo.vertToLogical[i0];
    const u32 l1 = topo.vertToLogical[i1];
    const u32 l2 = topo.vertToLogical[i2];

    const Vec3f p0 = mesh.positions[i0];
    const Vec3f p1 = mesh.positions[i1];
    const Vec3f p2 = mesh.positions[i2];

    res.valid    = true;
    res.triIndex = triIdx;
    res.hitLocal = hitLocal;

    // Nearest logical vertex
    const f32 d0 = dot(hitLocal - p0, hitLocal - p0);
    const f32 d1 = dot(hitLocal - p1, hitLocal - p1);
    const f32 d2 = dot(hitLocal - p2, hitLocal - p2);
    if (d0 <= d1 && d0 <= d2)      res.logicalVert = l0;
    else if (d1 <= d0 && d1 <= d2) res.logicalVert = l1;
    else                           res.logicalVert = l2;

    // Nearest logical edge
    const f32 e01 = distSqPointToSegment(hitLocal, p0, p1);
    const f32 e12 = distSqPointToSegment(hitLocal, p1, p2);
    const f32 e20 = distSqPointToSegment(hitLocal, p2, p0);
    if (e01 <= e12 && e01 <= e20)      res.edge = EdgeKey::make(l0, l1);
    else if (e12 <= e01 && e12 <= e20) res.edge = EdgeKey::make(l1, l2);
    else                               res.edge = EdgeKey::make(l2, l0);

    return res;
}

bool computeComponentFrame(const CanonicalMesh& mesh,
                           const LogicalMeshTopology& topo,
                           const ComponentSelection& sel,
                           EditMode mode,
                           const Mat4d& ownerWorld,
                           Vec3d& outPivotWorld,
                           Aabb3f* outLocalBounds) {
    const auto verts = sel.affectedLogicalVertices(mesh, topo, mode);
    if (verts.empty()) return false;

    Aabb3f box{};
    for (u32 lv : verts) {
        box.expand(topo.logicalPositions[lv]);
    }
    const Vec3d centerLocal{
        (static_cast<f64>(box.min.x) + static_cast<f64>(box.max.x)) * 0.5,
        (static_cast<f64>(box.min.y) + static_cast<f64>(box.max.y)) * 0.5,
        (static_cast<f64>(box.min.z) + static_cast<f64>(box.max.z)) * 0.5
    };
    outPivotWorld = ownerWorld.transformPoint(centerLocal);
    if (outLocalBounds) *outLocalBounds = box;
    return true;
}

void recomputeCreaseNormalsPreservingUvs(CanonicalMesh& mesh) {
    const size_t triCount = mesh.indices.size() / 3;
    const bool hadAuthoredUv = mesh.hasAuthoredUv;
    std::vector<Vec2f> cornerUvs;
    if (mesh.uvs.size() == mesh.positions.size() && triCount > 0) {
        cornerUvs.resize(triCount * 3);
        for (size_t c = 0; c < triCount * 3; ++c) {
            cornerUvs[c] = mesh.uvs[mesh.indices[c]];
        }
    }

    // Re-weld coincident logical positions BEFORE crease splitting so formerly split creases can smooth if flattened,
    // and newly bent faces can split cleanly at 44 degrees!
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    mesh.positions = topo.logicalPositions;
    for (u32& idx : mesh.indices) {
        if (idx < topo.vertToLogical.size()) idx = topo.vertToLogical[idx];
    }
    mesh.normals.clear();
    mesh.uvs.clear();
    mesh.vertexEdgeFlags.clear();
    mesh.computeCreaseNormals(cornerUvs);
    mesh.hasAuthoredUv = hadAuthoredUv;
    mesh.recomputeBounds();
}

void applyLogicalVertexDelta(CanonicalMesh& mesh,
                             const LogicalMeshTopology& topo,
                             std::span<const u32> affectedLogicalVerts,
                             std::span<const Vec3f> beforePositions,
                             const Mat4d& localDelta) {
    if (beforePositions.size() != mesh.positions.size()) return;
    mesh.positions.assign(beforePositions.begin(), beforePositions.end());

    for (u32 lv : affectedLogicalVerts) {
        if (lv >= topo.logicalToAliases.size()) continue;
        for (u32 aliasIdx : topo.logicalToAliases[lv]) {
            if (aliasIdx >= beforePositions.size()) continue;
            const Vec3f bp = beforePositions[aliasIdx];
            const Vec3d np = localDelta.transformPoint({bp.x, bp.y, bp.z});
            mesh.positions[aliasIdx] = np.toFloat();
        }
    }
    mesh.computeSmoothNormals();
    mesh.recomputeBounds();
}

u32 autoWeldSingleVertex(CanonicalMesh& mesh,
                         u32 movedLogicalVert,
                         f32 weldToleranceLocal,
                         std::span<const u32> movedAliasIndices,
                         std::vector<u32>* outOldToNewTriMap) {
    if (outOldToNewTriMap) outOldToNewTriMap->clear();
    if (mesh.positions.empty() || mesh.indices.size() < 3) return kInvalidU32;

    std::unordered_set<u32> movedAliasSet;
    Vec3f movedPos{};
    if (!movedAliasIndices.empty()) {
        for (u32 vi : movedAliasIndices) {
            if (vi < mesh.positions.size()) movedAliasSet.insert(vi);
        }
        if (movedAliasSet.empty()) return kInvalidU32;
        movedPos = mesh.positions[*movedAliasSet.begin()];
    } else {
        const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
        if (movedLogicalVert >= topo.logicalPositions.size()) return kInvalidU32;
        movedPos = topo.logicalPositions[movedLogicalVert];
        for (u32 vi : topo.logicalToAliases[movedLogicalVert]) movedAliasSet.insert(vi);
    }

    // Coordinate-relative Float32 coincidence check matching canonical HTML (index.html:36311)
    // with slight allowance for inv(world)*world affine roundoff when snapped.
    auto isCoincident = [&](const Vec3f& a, const Vec3f& b) -> bool {
        if (weldToleranceLocal > 0.0f) {
            const Vec3f d = a - b;
            return dot(d, d) <= weldToleranceLocal * weldToleranceLocal;
        }
        const f32 tx = std::max(1e-6f, std::max(std::abs(a.x), std::abs(b.x)) * 1e-5f);
        const f32 ty = std::max(1e-6f, std::max(std::abs(a.y), std::abs(b.y)) * 1e-5f);
        const f32 tz = std::max(1e-6f, std::max(std::abs(a.z), std::abs(b.z)) * 1e-5f);
        return std::abs(a.x - b.x) <= tx && std::abs(a.y - b.y) <= ty && std::abs(a.z - b.z) <= tz;
    };

    u32 targetAlias = kInvalidU32;
    f32 bestDistSq  = std::numeric_limits<f32>::max();
    for (u32 v = 0; v < static_cast<u32>(mesh.positions.size()); ++v) {
        if (movedAliasSet.contains(v)) continue;
        const Vec3f& p = mesh.positions[v];
        if (!isCoincident(p, movedPos)) continue;
        const Vec3f d = p - movedPos;
        const f32 d2 = dot(d, d);
        if (d2 < bestDistSq) {
            bestDistSq  = d2;
            targetAlias = v;
        }
    }

    Vec3f stationaryPos = movedPos;
    if (targetAlias != kInvalidU32) {
        // Snap all aliases of moved vertex to the STATIONARY target vertex position (Frame contract!)
        stationaryPos = mesh.positions[targetAlias];
        for (u32 alias : movedAliasSet) {
            mesh.positions[alias] = stationaryPos;
        }
    } else {
        // When called without movedAliasIndices after an exact bitwise snap, LogicalMeshTopology may
        // have already merged source & target aliases into `movedAliasSet`; check if any incident triangle
        // became zero-area.
        bool hasIncidentDegenerate = false;
        const size_t tcCheck = mesh.indices.size() / 3;
        for (size_t t = 0; t < tcCheck; ++t) {
            const u32 i0 = mesh.indices[t * 3 + 0];
            const u32 i1 = mesh.indices[t * 3 + 1];
            const u32 i2 = mesh.indices[t * 3 + 2];
            if (!movedAliasSet.contains(i0) && !movedAliasSet.contains(i1) && !movedAliasSet.contains(i2)) continue;
            const Vec3f e1 = mesh.positions[i1] - mesh.positions[i0];
            const Vec3f e2 = mesh.positions[i2] - mesh.positions[i0];
            const Vec3f c  = cross(e1, e2);
            const f32 scale = std::max({dot(e1, e1), dot(e2, e2), 1e-30f});
            if (dot(c, c) <= scale * scale * 1e-12f || (c.x == 0.0f && c.y == 0.0f && c.z == 0.0f)) {
                hasIncidentDegenerate = true;
                break;
            }
        }
        if (!hasIncidentDegenerate) return kInvalidU32;
    }

    // Remove ONLY incident triangles that became zero-area/degenerate (never drop thin non-incident faces!).
    const size_t triCount = mesh.indices.size() / 3;
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);

    std::vector<u32> newIndices;
    std::vector<u16> newTriMats;
    std::vector<u8>  newTriEdges;
    newIndices.reserve(mesh.indices.size());
    if (hasTriMats) newTriMats.reserve(triCount);
    if (hasTriEdge) newTriEdges.reserve(triCount);
    if (outOldToNewTriMap) outOldToNewTriMap->assign(triCount, kInvalidU32);
    bool droppedAnyTri = false;

    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];
        const bool incident = movedAliasSet.contains(i0) || movedAliasSet.contains(i1) || movedAliasSet.contains(i2);
        if (incident) {
            const Vec3f e1 = mesh.positions[i1] - mesh.positions[i0];
            const Vec3f e2 = mesh.positions[i2] - mesh.positions[i0];
            const Vec3f c  = cross(e1, e2);
            const f32 scale = std::max({dot(e1, e1), dot(e2, e2), 1e-30f});
            if (dot(c, c) <= scale * scale * 1e-12f || (c.x == 0.0f && c.y == 0.0f && c.z == 0.0f)) {
                droppedAnyTri = true;
                continue;
            }
        }
        const u32 newTriIdx = static_cast<u32>(newIndices.size() / 3u);
        if (outOldToNewTriMap) (*outOldToNewTriMap)[t] = newTriIdx;
        newIndices.push_back(i0);
        newIndices.push_back(i1);
        newIndices.push_back(i2);
        if (hasTriMats) newTriMats.push_back(mesh.triMaterialIds[t]);
        if (hasTriEdge) newTriEdges.push_back(mesh.triEdgeFlags[t]);
    }
    if (outOldToNewTriMap && !droppedAnyTri) outOldToNewTriMap->clear();

    mesh.indices = std::move(newIndices);
    if (hasTriMats) mesh.triMaterialIds = std::move(newTriMats);
    if (hasTriEdge) mesh.triEdgeFlags   = std::move(newTriEdges);
    mesh.triCellIds.clear();
    mesh.triCurvatureMask.clear();

    compactOrphanVertices(mesh);
    if (mesh.indices.empty()) {
        mesh.positions.clear();
        mesh.normals.clear();
        mesh.uvs.clear();
        mesh.vertexEdgeFlags.clear();
        mesh.vertexSoftWeights.clear();
        mesh.recomputeBounds();
        return kInvalidU32;
    }
    recomputeCreaseNormalsPreservingUvs(mesh);

    // Resolve the surviving destination logical vertex matching stationaryPos
    const LogicalMeshTopology postTopo = LogicalMeshTopology::build(mesh);
    u32 bestPost = kInvalidU32;
    f32 bestD = std::numeric_limits<f32>::max();
    for (u32 lv = 0; lv < postTopo.logicalPositions.size(); ++lv) {
        const Vec3f d = postTopo.logicalPositions[lv] - stationaryPos;
        const f32 d2 = dot(d, d);
        if (d2 < bestD) { bestD = d2; bestPost = lv; }
    }
    return bestPost;
}

namespace {

// Compare logical IDs while keeping the caller's corner indices intact. The
// native mesh can have several shading/UV aliases for a single logical point.
std::vector<u8> componentRemovalMask(std::span<const u32> indices,
                                     const std::vector<u32>* aliases, u32 vertexCount,
                                     EditMode mode, std::span<const u32> ids,
                                     std::span<const EdgeKey> edges) {
    const size_t faces = indices.size() / 3u;
    std::vector<u8> removed(faces);
    if (mode == EditMode::Polygon) {
        for (u32 id : ids) if (id < faces) removed[id] = 1;
        return removed;
    }
    std::vector<u8> selected(vertexCount);
    if (mode == EditMode::Vertex) {
        for (u32 id : ids) if (id < vertexCount) selected[id] = 1;
    }
    std::unordered_set<EdgeKey, EdgeKeyHash> chosen;
    if (mode == EditMode::Edge) {
        chosen.reserve(edges.size());
        for (auto [a, b] : edges) {
            if (a >= vertexCount || b >= vertexCount) continue;
            selected[a] = selected[b] = 1;
            chosen.insert(EdgeKey::make(a, b));
        }
    }
    auto hit = [&](u32 a, u32 b) {
        return selected[a] && selected[b] && chosen.contains(EdgeKey::make(a, b));
    };
    auto logical = [&](u32 i) { return aliases ? (*aliases)[i] : i; };
    for (size_t f = 0; f < faces; ++f) {
        const u32 a = logical(indices[f * 3]), b = logical(indices[f * 3 + 1]), c = logical(indices[f * 3 + 2]);
        removed[f] = mode == EditMode::Vertex ? (selected[a] || selected[b] || selected[c])
                                             : (hit(a, b) || hit(b, c) || hit(c, a));
    }
    return removed;
}

} // namespace

namespace {

struct PackedLogicalMesh {
    std::vector<f32> pos;
    std::vector<u32> idx;
    std::vector<f32> uv;
    u32              vertCount = 0u;
    u32              triCount  = 0u;
    bool             hasUv     = false;
};

PackedLogicalMesh packCanonicalForWebPoly(const CanonicalMesh& mesh,
                                          const LogicalMeshTopology& topo,
                                          bool includeUv) {
    PackedLogicalMesh out{};
    out.vertCount = topo.logicalVertexCount();
    out.triCount  = static_cast<u32>(mesh.indices.size() / 3u);
    out.pos.resize(static_cast<size_t>(out.vertCount) * 3u);
    for (u32 v = 0; v < out.vertCount; ++v) {
        const Vec3f& pt = topo.logicalPositions[v];
        out.pos[static_cast<size_t>(v) * 3u + 0u] = pt.x;
        out.pos[static_cast<size_t>(v) * 3u + 1u] = pt.y;
        out.pos[static_cast<size_t>(v) * 3u + 2u] = pt.z;
    }
    out.idx.resize(static_cast<size_t>(out.triCount) * 3u);
    for (size_t c = 0; c < out.idx.size(); ++c) {
        const u32 vi = mesh.indices[c];
        out.idx[c] = (vi < topo.vertToLogical.size()) ? topo.vertToLogical[vi] : 0u;
    }
    out.hasUv = includeUv && mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size() && out.triCount > 0u;
    if (out.hasUv) {
        out.uv.resize(static_cast<size_t>(out.triCount) * 6u);
        for (size_t c = 0; c < out.idx.size(); ++c) {
            const Vec2f uv = mesh.uvs[mesh.indices[c]];
            out.uv[c * 2u + 0u] = uv.x;
            out.uv[c * 2u + 1u] = uv.y;
        }
    }
    return out;
}

void applyWebPolyEditOutput(CanonicalMesh& mesh,
                            const web_poly::PolyEditOutput& out,
                            bool isAppendOnly,
                            std::vector<i32>* outSourceFaces) {
    const size_t oldTriCount = mesh.indices.size() / 3u;
    const bool hadAuthoredUv = mesh.hasAuthoredUv;
    const auto oldMats  = std::move(mesh.triMaterialIds);
    const auto oldCells = std::move(mesh.triCellIds);
    const auto oldCurv  = std::move(mesh.triCurvatureMask);
    const auto oldEdge  = std::move(mesh.triEdgeFlags);

    const bool hasMats  = (oldMats.size() == oldTriCount);
    const bool hasCells = (oldCells.size() == oldTriCount);
    const bool hasCurv  = (oldCurv.size() == oldTriCount);
    const bool hasEdge  = (oldEdge.size() == oldTriCount);

    const size_t newTriCount = static_cast<size_t>(out.triCount);
    const bool hasSrcMap = (out.sourceFaces.size() == newTriCount);

    mesh.triMaterialIds.clear();
    mesh.triCellIds.clear();
    mesh.triCurvatureMask.clear();
    mesh.triEdgeFlags.clear();
    mesh.vertexSoftWeights.clear();
    mesh.normals.clear();
    mesh.uvs.clear();
    mesh.vertexEdgeFlags.clear();

    if (newTriCount == 0u || out.indices.empty()) {
        mesh.positions.clear();
        mesh.indices.clear();
        mesh.hasAuthoredUv = hadAuthoredUv;
        mesh.recomputeBounds();
        if (outSourceFaces) *outSourceFaces = out.sourceFaces;
        return;
    }

    if (hasMats && hasSrcMap) {
        mesh.triMaterialIds.resize(newTriCount, 0u);
        for (size_t f = 0; f < newTriCount; ++f) {
            const i32 s = out.sourceFaces[f];
            if (s >= 0 && static_cast<size_t>(s) < oldTriCount) mesh.triMaterialIds[f] = oldMats[static_cast<size_t>(s)];
        }
    }
    if (hasCells && hasSrcMap) {
        mesh.triCellIds.resize(newTriCount, 0u);
        for (size_t f = 0; f < newTriCount; ++f) {
            const i32 s = out.sourceFaces[f];
            if (s >= 0 && static_cast<size_t>(s) < oldTriCount) mesh.triCellIds[f] = oldCells[static_cast<size_t>(s)];
        }
    }
    if (hasCurv && hasSrcMap) {
        mesh.triCurvatureMask.resize(newTriCount, 0u);
        for (size_t f = 0; f < newTriCount; ++f) {
            const i32 s = out.sourceFaces[f];
            if (s >= 0 && static_cast<size_t>(s) < oldTriCount) mesh.triCurvatureMask[f] = oldCurv[static_cast<size_t>(s)];
        }
    }
    if (hasEdge && hasSrcMap) {
        mesh.triEdgeFlags.resize(newTriCount, 0u);
        if (isAppendOnly) {
            for (size_t f = 0; f < newTriCount && f < oldTriCount; ++f) {
                const i32 s = out.sourceFaces[f];
                if (s >= 0 && static_cast<size_t>(s) == f) mesh.triEdgeFlags[f] = oldEdge[f];
            }
        } else {
            std::vector<u32> srcCounts(oldTriCount, 0u);
            for (size_t f = 0; f < newTriCount; ++f) {
                const i32 s = out.sourceFaces[f];
                if (s >= 0 && static_cast<size_t>(s) < oldTriCount) ++srcCounts[static_cast<size_t>(s)];
            }
            for (size_t f = 0; f < newTriCount; ++f) {
                const i32 s = out.sourceFaces[f];
                if (s >= 0 && static_cast<size_t>(s) < oldTriCount && srcCounts[static_cast<size_t>(s)] == 1u) {
                    mesh.triEdgeFlags[f] = oldEdge[static_cast<size_t>(s)];
                }
            }
        }
    }

    mesh.positions.resize(out.vertexCount);
    for (u32 v = 0; v < out.vertexCount; ++v) {
        const size_t o = static_cast<size_t>(v) * 3u;
        mesh.positions[v] = {out.vertices[o], out.vertices[o + 1u], out.vertices[o + 2u]};
    }
    mesh.indices = out.indices;

    std::vector<Vec2f> cornerUvs;
    if (hadAuthoredUv && out.uv.size() == newTriCount * 6u) {
        cornerUvs.resize(newTriCount * 3u);
        for (size_t c = 0; c < cornerUvs.size(); ++c) {
            cornerUvs[c] = {out.uv[c * 2u], out.uv[c * 2u + 1u]};
        }
    }
    mesh.computeCreaseNormals(cornerUvs);
    mesh.hasAuthoredUv = hadAuthoredUv;
    mesh.recomputeBounds();
    if (outSourceFaces) *outSourceFaces = out.sourceFaces;
}

struct LocalTriBvh {
    struct Node {
        Vec3d bmin{};
        Vec3d bmax{};
        u32   leftOrFirst = 0u;
        u32   count       = 0u;
    };
    const std::vector<f32>* pos = nullptr;
    const std::vector<u32>* idx = nullptr;
    std::vector<u32>        order;
    std::vector<Node>       nodes;

    Vec3d vertex(u32 v) const {
        const size_t o = static_cast<size_t>(v) * 3u;
        return {(*pos)[o], (*pos)[o + 1u], (*pos)[o + 2u]};
    }

    void build(const std::vector<f32>& positions, const std::vector<u32>& indices) {
        pos = &positions;
        idx = &indices;
        const u32 triCount = static_cast<u32>(indices.size() / 3u);
        order.resize(triCount);
        nodes.clear();
        if (triCount == 0u) return;
        for (u32 i = 0; i < triCount; ++i) order[i] = i;
        nodes.reserve(triCount * 2u);

        struct BuildTask { u32 nodeIdx; u32 start; u32 count; };
        nodes.push_back({});
        std::vector<BuildTask> stack{{0u, 0u, triCount}};
        while (!stack.empty()) {
            const BuildTask task = stack.back();
            stack.pop_back();
            Vec3d bmin{1e300, 1e300, 1e300}, bmax{-1e300, -1e300, -1e300};
            Vec3d cmin{1e300, 1e300, 1e300}, cmax{-1e300, -1e300, -1e300};
            for (u32 i = 0; i < task.count; ++i) {
                const u32 f = order[task.start + i];
                const Vec3d a = vertex(indices[static_cast<size_t>(f) * 3u + 0u]);
                const Vec3d b = vertex(indices[static_cast<size_t>(f) * 3u + 1u]);
                const Vec3d c = vertex(indices[static_cast<size_t>(f) * 3u + 2u]);
                bmin = {std::min({bmin.x, a.x, b.x, c.x}), std::min({bmin.y, a.y, b.y, c.y}), std::min({bmin.z, a.z, b.z, c.z})};
                bmax = {std::max({bmax.x, a.x, b.x, c.x}), std::max({bmax.y, a.y, b.y, c.y}), std::max({bmax.z, a.z, b.z, c.z})};
                const Vec3d ctr{(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0, (a.z + b.z + c.z) / 3.0};
                cmin = {std::min(cmin.x, ctr.x), std::min(cmin.y, ctr.y), std::min(cmin.z, ctr.z)};
                cmax = {std::max(cmax.x, ctr.x), std::max(cmax.y, ctr.y), std::max(cmax.z, ctr.z)};
            }
            nodes[task.nodeIdx].bmin = bmin;
            nodes[task.nodeIdx].bmax = bmax;
            const Vec3d ext{cmax.x - cmin.x, cmax.y - cmin.y, cmax.z - cmin.z};
            const int axis = (ext.y > ext.x && ext.y >= ext.z) ? 1 : (ext.z > ext.x ? 2 : 0);
            const f64 span = axis == 0 ? ext.x : (axis == 1 ? ext.y : ext.z);
            if (task.count <= 8u || span <= 1e-12) {
                nodes[task.nodeIdx].leftOrFirst = task.start;
                nodes[task.nodeIdx].count       = task.count;
                continue;
            }
            const u32 mid = task.start + task.count / 2u;
            auto coord = [&](u32 f) -> f64 {
                const Vec3d a = vertex(indices[static_cast<size_t>(f) * 3u + 0u]);
                const Vec3d b = vertex(indices[static_cast<size_t>(f) * 3u + 1u]);
                const Vec3d c = vertex(indices[static_cast<size_t>(f) * 3u + 2u]);
                return axis == 0 ? (a.x + b.x + c.x) : (axis == 1 ? (a.y + b.y + c.y) : (a.z + b.z + c.z));
            };
            std::nth_element(order.begin() + task.start, order.begin() + mid, order.begin() + task.start + task.count,
                             [&](u32 lhs, u32 rhs) { return coord(lhs) < coord(rhs); });
            const u32 leftIdx = static_cast<u32>(nodes.size());
            nodes.push_back({});
            nodes.push_back({});
            nodes[task.nodeIdx].leftOrFirst = leftIdx;
            nodes[task.nodeIdx].count       = 0u;
            stack.push_back({leftIdx + 1u, mid, task.start + task.count - mid});
            stack.push_back({leftIdx, task.start, mid - task.start});
        }
    }

    static bool intersectAabb(const Vec3d& bmin, const Vec3d& bmax, const Vec3d& ro, const Vec3d& invRd, f64 minT, f64 maxT) {
        const f64 tx0 = (bmin.x - ro.x) * invRd.x, tx1 = (bmax.x - ro.x) * invRd.x;
        f64 t0 = std::max(minT, std::min(tx0, tx1));
        f64 t1 = std::min(maxT, std::max(tx0, tx1));
        if (t1 < t0) return false;
        const f64 ty0 = (bmin.y - ro.y) * invRd.y, ty1 = (bmax.y - ro.y) * invRd.y;
        t0 = std::max(t0, std::min(ty0, ty1));
        t1 = std::min(t1, std::max(ty0, ty1));
        if (t1 < t0) return false;
        const f64 tz0 = (bmin.z - ro.z) * invRd.z, tz1 = (bmax.z - ro.z) * invRd.z;
        t0 = std::max(t0, std::min(tz0, tz1));
        t1 = std::min(t1, std::max(tz0, tz1));
        return t1 >= t0;
    }

    u32 raycast(const Vec3d& ro, const Vec3d& rd, f64 minT) const {
        if (nodes.empty()) return kInvalidU32;
        auto safeInv = [](f64 v) -> f64 {
            return std::abs(v) > 1e-30 ? (1.0 / v) : (v < 0.0 ? -1e30 : 1e30);
        };
        const Vec3d invRd{safeInv(rd.x), safeInv(rd.y), safeInv(rd.z)};
        const f64 rdLen = std::max(length(rd), 1.0);
        f64 bestT = 1e300;
        u32 bestFace = kInvalidU32;
        u32 stack[128];
        int sp = 0;
        stack[sp++] = 0u;
        while (sp > 0) {
            const Node& node = nodes[stack[--sp]];
            if (!intersectAabb(node.bmin, node.bmax, ro, invRd, minT, bestT)) continue;
            if (node.count > 0u) {
                for (u32 i = 0; i < node.count; ++i) {
                    const u32 f = order[node.leftOrFirst + i];
                    const Vec3d a = vertex((*idx)[static_cast<size_t>(f) * 3u + 0u]);
                    const Vec3d b = vertex((*idx)[static_cast<size_t>(f) * 3u + 1u]);
                    const Vec3d c = vertex((*idx)[static_cast<size_t>(f) * 3u + 2u]);
                    const Vec3d e1 = b - a, e2 = c - a;
                    const Vec3d h = cross(rd, e2);
                    const f64 det = dot(e1, h);
                    const f64 eps = 1e-12 * std::max(length(e1) * length(e2), 1e-30) * rdLen;
                    if (std::abs(det) <= eps) continue;
                    const f64 invDet = 1.0 / det;
                    const Vec3d s = ro - a;
                    const f64 u = dot(s, h) * invDet;
                    if (u < -1e-9 || u > 1.0 + 1e-9) continue;
                    const Vec3d q = cross(s, e1);
                    const f64 v = dot(rd, q) * invDet;
                    if (v < -1e-9 || u + v > 1.0 + 1e-9) continue;
                    const f64 t = dot(e2, q) * invDet;
                    if (t >= minT && t < bestT) {
                        bestT    = t;
                        bestFace = f;
                    }
                }
            } else if (sp + 2 <= 128) {
                stack[sp++] = node.leftOrFirst;
                stack[sp++] = node.leftOrFirst + 1u;
            }
        }
        return bestFace;
    }
};

} // namespace

u32 deleteSelectedComponents(CanonicalMesh& mesh,
                             ComponentSelection& sel,
                             EditMode mode,
                             std::vector<i32>* outSourceFaces) {
    const u32 oldTriCount = static_cast<u32>(mesh.indices.size() / 3u);
    if (!oldTriCount || mode == EditMode::Object) return 0u;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, true);

    u32 modeCode = 2u;
    std::vector<u32> rem;
    if (mode == EditMode::Polygon) {
        modeCode = 2u;
        rem.assign(sel.faces.begin(), sel.faces.end());
    } else if (mode == EditMode::Edge) {
        modeCode = 1u;
        rem.reserve(sel.edges.size() * 2u);
        for (const EdgeKey& e : sel.edges) { rem.push_back(e.a); rem.push_back(e.b); }
    } else {
        modeCode = 0u;
        rem.assign(sel.vertices.begin(), sel.vertices.end());
    }
    const u32 remCount = (modeCode == 1u) ? static_cast<u32>(rem.size() / 2u) : static_cast<u32>(rem.size());
    web_poly::PolyEditOutput out{};
    std::string err;
    if (!web_poly::deleteComponents(packed.pos.data(), packed.vertCount,
                                    packed.idx.data(), static_cast<u32>(packed.idx.size()),
                                    packed.hasUv ? packed.uv.data() : nullptr,
                                    static_cast<u32>(packed.uv.size()),
                                    modeCode, rem.empty() ? nullptr : rem.data(), remCount,
                                    out, err)) {
        return 0u;
    }
    if (out.unchanged) return 0u;
    applyWebPolyEditOutput(mesh, out, false, outSourceFaces);
    sel.clear();
    return oldTriCount - out.triCount;
}

u32 extrudeSelectedFaces(CanonicalMesh& mesh,
                         ComponentSelection& sel,
                         f32 distance,
                         const Vec3f* customOffsetLocal,
                         bool deferWeldNormals,
                         std::vector<u32>* outDirectVerts) {
    const size_t origTriCount = mesh.indices.size() / 3;
    if (origTriCount == 0 || sel.faces.empty()) return 0;

    LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    std::vector<u8> isSelTri(origTriCount, 0u);
    std::vector<u32> validSelFaces;
    for (u32 f : sel.faces) {
        if (f < origTriCount && !isSelTri[f]) {
            isSelTri[f] = 1u;
            validSelFaces.push_back(f);
        }
    }
    if (validSelFaces.empty()) return 0;

    // 1. Compute average outward normal across selected faces
    Vec3f avgN{0.0f, 0.0f, 0.0f};
    for (u32 f : validSelFaces) {
        const Vec3f& p0 = mesh.positions[mesh.indices[f * 3 + 0]];
        const Vec3f& p1 = mesh.positions[mesh.indices[f * 3 + 1]];
        const Vec3f& p2 = mesh.positions[mesh.indices[f * 3 + 2]];
        avgN = avgN + cross(p1 - p0, p2 - p0);
    }
    avgN = length(avgN) > 1e-12f ? normalize(avgN) : Vec3f{0.0f, 1.0f, 0.0f};
    const Vec3f offset = customOffsetLocal ? *customOffsetLocal : (avgN * distance);

    // 2. Find directed perimeter boundary edges of the selected face region (NO interior walls!)
    struct BoundaryHalfEdge {
        u32 logA = 0;
        u32 logB = 0;
        u16 matSlot = 0;
    };
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> selEdgeCounts;
    const bool hasTriMats = (mesh.triMaterialIds.size() == origTriCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == origTriCount);

    for (u32 f : validSelFaces) {
        const u32 l0 = topo.vertToLogical[mesh.indices[f * 3 + 0]];
        const u32 l1 = topo.vertToLogical[mesh.indices[f * 3 + 1]];
        const u32 l2 = topo.vertToLogical[mesh.indices[f * 3 + 2]];
        ++selEdgeCounts[EdgeKey::make(l0, l1)];
        ++selEdgeCounts[EdgeKey::make(l1, l2)];
        ++selEdgeCounts[EdgeKey::make(l2, l0)];
    }

    std::vector<BoundaryHalfEdge> perimeter;
    for (u32 f : validSelFaces) {
        const u32 ls[3] = {
            topo.vertToLogical[mesh.indices[f * 3 + 0]],
            topo.vertToLogical[mesh.indices[f * 3 + 1]],
            topo.vertToLogical[mesh.indices[f * 3 + 2]]
        };
        const u16 matSlot = hasTriMats ? mesh.triMaterialIds[f] : 0u;
        for (int e = 0; e < 3; ++e) {
            const u32 la = ls[e];
            const u32 lb = ls[(e + 1) % 3];
            if (selEdgeCounts[EdgeKey::make(la, lb)] == 1u) {
                perimeter.push_back({la, lb, matSlot});
            }
        }
    }

    // 3. Create translated cap vertices for every logical vertex touched by selected faces
    const bool hasUvs = (mesh.uvs.size() == mesh.positions.size());
    const bool hasNrm = (mesh.normals.size() == mesh.positions.size());
    const bool hasEf  = (mesh.vertexEdgeFlags.size() == mesh.positions.size());

    std::unordered_map<u32, u32> origToExtrudedVert;
    std::unordered_map<u32, u32> logToExtrudedVert;
    std::unordered_map<u32, u32> logToBaseVert;
    if (outDirectVerts) outDirectVerts->clear();

    for (u32 f : validSelFaces) {
        for (int c = 0; c < 3; ++c) {
            const u32 origV = mesh.indices[f * 3 + c];
            const u32 lv    = topo.vertToLogical[origV];
            if (!logToBaseVert.contains(lv)) {
                logToBaseVert[lv] = origV;
            }
            auto itExt = origToExtrudedVert.find(origV);
            u32 newV = 0;
            if (itExt == origToExtrudedVert.end()) {
                newV = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(topo.logicalPositions[lv] + offset);
                if (hasNrm) mesh.normals.push_back(mesh.normals[origV]);
                if (hasUvs) mesh.uvs.push_back(mesh.uvs[origV]);
                if (hasEf)  mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[origV]);
                origToExtrudedVert.emplace(origV, newV);
                if (outDirectVerts) outDirectVerts->push_back(newV);
            } else {
                newV = itExt->second;
            }
            if (!logToExtrudedVert.contains(lv)) {
                logToExtrudedVert[lv] = newV;
            }
            mesh.indices[f * 3 + c] = newV;
        }
    }

    // 4. Emit perimeter wall quads (2 triangles per boundary half-edge, outward CCW winding!)
    u32 addedTris = 0;
    for (const auto& bh : perimeter) {
        const u32 baseA = logToBaseVert[bh.logA];
        const u32 baseB = logToBaseVert[bh.logB];
        const u32 topA  = logToExtrudedVert[bh.logA];
        const u32 topB  = logToExtrudedVert[bh.logB];

        mesh.indices.push_back(baseA); mesh.indices.push_back(baseB); mesh.indices.push_back(topB);
        mesh.indices.push_back(baseA); mesh.indices.push_back(topB);  mesh.indices.push_back(topA);
        if (hasTriMats) {
            mesh.triMaterialIds.push_back(bh.matSlot);
            mesh.triMaterialIds.push_back(bh.matSlot);
        }
        if (hasTriEdge) {
            mesh.triEdgeFlags.push_back(0u);
            mesh.triEdgeFlags.push_back(0u);
        }
        addedTris += 2u;
    }

    if (!deferWeldNormals) {
        recomputeCreaseNormalsPreservingUvs(mesh);
    } else {
        mesh.recomputeBounds();
    }
    return addedTris;
}

u32 extrudeSelectedEdges(CanonicalMesh& mesh,
                         ComponentSelection& sel,
                         Vec3f offsetLocal,
                         bool deferWeldNormals,
                         std::vector<u32>* outDirectVerts,
                         std::vector<std::pair<u32, u32>>* outFrontierAliasPairs) {
    if (mesh.positions.empty() || sel.edges.empty()) return 0;

    LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const bool hasUvs     = (mesh.uvs.size() == mesh.positions.size());
    const bool hasNrm     = (mesh.normals.size() == mesh.positions.size());
    const bool hasEf      = (mesh.vertexEdgeFlags.size() == mesh.positions.size());
    const size_t triCount = mesh.indices.size() / 3;
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);

    std::unordered_map<u32, u32> logToNewVert;
    if (outDirectVerts) outDirectVerts->clear();
    if (outFrontierAliasPairs) outFrontierAliasPairs->clear();

    auto getNewVert = [&](u32 lv, u32 preferredAlias) -> u32 {
        if (auto it = logToNewVert.find(lv); it != logToNewVert.end()) return it->second;
        const u32 origV = (preferredAlias < mesh.positions.size()) ? preferredAlias : topo.logicalToAliases[lv].front();
        const u32 nv = static_cast<u32>(mesh.positions.size());
        mesh.positions.push_back(topo.logicalPositions[lv] + offsetLocal);
        if (hasNrm) mesh.normals.push_back(mesh.normals[origV]);
        if (hasUvs) mesh.uvs.push_back(mesh.uvs[origV]);
        if (hasEf)  mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[origV]);
        logToNewVert[lv] = nv;
        if (outDirectVerts) outDirectVerts->push_back(nv);
        return nv;
    };

    std::vector<std::pair<Vec3f, Vec3f>> newFrontierPos;
    u32 addedTris = 0;

    for (const EdgeKey& ek : sel.edges) {
        if (ek.a >= topo.logicalPositions.size() || ek.b >= topo.logicalPositions.size()) continue;
        u32 dirA = ek.a;
        u32 dirB = ek.b;
        u32 aliasA = topo.logicalToAliases[dirA].front();
        u32 aliasB = topo.logicalToAliases[dirB].front();
        u16 wallMat = 0u;
        const auto itEdge = std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek);
        if (itEdge != topo.uniqueEdges.end()) {
            const auto& inc = topo.edgeIncidentTris[static_cast<size_t>(itEdge - topo.uniqueEdges.begin())];
            if (!inc.empty()) {
                const u32 ti = inc[0];
                if (hasTriMats && ti < mesh.triMaterialIds.size()) wallMat = mesh.triMaterialIds[ti];
                const u32 cis[3] = {mesh.indices[ti * 3 + 0], mesh.indices[ti * 3 + 1], mesh.indices[ti * 3 + 2]};
                const u32 ls[3]  = {topo.vertToLogical[cis[0]], topo.vertToLogical[cis[1]], topo.vertToLogical[cis[2]]};
                for (int e = 0; e < 3; ++e) {
                    const u32 u = ls[e];
                    const u32 v = ls[(e + 1) % 3];
                    if (EdgeKey::make(u, v) == ek) {
                        dirA = v;
                        dirB = u;
                        aliasA = cis[(e + 1) % 3];
                        aliasB = cis[e];
                        break;
                    }
                }
            }
        }
        const u32 bA = aliasA;
        const u32 bB = aliasB;
        const u32 tA = getNewVert(dirA, bA);
        const u32 tB = getNewVert(dirB, bB);

        mesh.indices.push_back(bA); mesh.indices.push_back(bB); mesh.indices.push_back(tB);
        mesh.indices.push_back(bA); mesh.indices.push_back(tB); mesh.indices.push_back(tA);
        if (hasTriMats) {
            mesh.triMaterialIds.push_back(wallMat);
            mesh.triMaterialIds.push_back(wallMat);
        }
        if (hasTriEdge) {
            mesh.triEdgeFlags.push_back(0u);
            mesh.triEdgeFlags.push_back(0u);
        }
        newFrontierPos.push_back({mesh.positions[tA], mesh.positions[tB]});
        if (outFrontierAliasPairs) outFrontierAliasPairs->push_back({tA, tB});
        addedTris += 2u;
    }

    if (addedTris > 0) {
        if (!deferWeldNormals) {
            recomputeCreaseNormalsPreservingUvs(mesh);
            LogicalMeshTopology postTopo = LogicalMeshTopology::build(mesh);
            sel.edges.clear();
            auto findLog = [&](Vec3f p) -> u32 {
                u32 best = 0; f32 bd = std::numeric_limits<f32>::max();
                for (u32 i = 0; i < postTopo.logicalPositions.size(); ++i) {
                    const Vec3f d = postTopo.logicalPositions[i] - p;
                    const f32 dd = dot(d, d);
                    if (dd < bd) { bd = dd; best = i; }
                }
                return best;
            };
            for (const auto& [pa, pb] : newFrontierPos) {
                const EdgeKey nek = EdgeKey::make(findLog(pa), findLog(pb));
                if (nek.a != nek.b) insertUniqueSorted(sel.edges, nek);
            }
        } else {
            mesh.recomputeBounds();
        }
    }
    return addedTris;
}

bool connectMeshes(std::span<const ConnectSource> sources, CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "ConnectedMesh";

    bool anyValid = false;
    bool anyHaveUv = false;
    std::unordered_map<u32, u16> globalMatToSlot;

    auto registerMatSlot = [&](u32 globalMatId) -> u16 {
        if (globalMatId == kInvalidU32) return 0u;
        if (auto it = globalMatToSlot.find(globalMatId); it != globalMatToSlot.end()) return it->second;
        if (outMesh.materialPalette.size() >= 254) return 0u;
        outMesh.materialPalette.push_back(globalMatId);
        const u16 slot = static_cast<u16>(outMesh.materialPalette.size());
        globalMatToSlot.emplace(globalMatId, slot);
        return slot;
    };

    bool anyEdgeFlags = false;
    bool anyCellIds   = false;
    for (const auto& src : sources) {
        if (!src.mesh || src.mesh->positions.empty() || src.mesh->indices.size() < 3) continue;
        anyValid = true;
        if (src.mesh->hasAuthoredUv && src.mesh->uvs.size() == src.mesh->positions.size()) anyHaveUv = true;
        const size_t tc = src.mesh->indices.size() / 3;
        if (src.mesh->triEdgeFlags.size() == tc) anyEdgeFlags = true;
        if (src.mesh->triCellIds.size() == tc)   anyCellIds   = true;
    }
    if (!anyValid) return false;

    std::vector<Vec2f> cornerUvs;
    bool useMultiMat = false;
    for (const auto& src : sources) {
        if (!src.mesh) continue;
        if (!src.mesh->materialPalette.empty() || src.baseMaterialId != kInvalidU32) useMultiMat = true;
    }

    u32 cellOffset = 0u;
    for (const auto& src : sources) {
        if (!src.mesh || src.mesh->positions.empty() || src.mesh->indices.size() < 3) continue;
        const CanonicalMesh& m = *src.mesh;
        const u32 vBase = static_cast<u32>(outMesh.positions.size());
        const bool flipWinding = (src.relativeTransform.determinant3x3() < 0.0);

        outMesh.positions.reserve(outMesh.positions.size() + m.positions.size());
        for (const Vec3f& p : m.positions) {
            outMesh.positions.push_back(src.relativeTransform.transformPoint({p.x, p.y, p.z}).toFloat());
        }

        const size_t triCount = m.indices.size() / 3;
        const bool srcHasUv      = m.hasAuthoredUv && (m.uvs.size() == m.positions.size());
        const bool srcHasTriMats = (m.triMaterialIds.size() == triCount) && !m.materialPalette.empty();
        const bool srcHasEdges   = (m.triEdgeFlags.size() == triCount);
        const bool srcHasCells   = (m.triCellIds.size() == triCount);
        const u16 baseSlot = useMultiMat ? registerMatSlot(src.baseMaterialId) : 0u;
        u32 maxLocalCell = 0u;

        for (size_t t = 0; t < triCount; ++t) {
            u32 i0 = vBase + m.indices[t * 3 + 0];
            u32 i1 = vBase + m.indices[t * 3 + 1];
            u32 i2 = vBase + m.indices[t * 3 + 2];
            if (flipWinding) std::swap(i1, i2);
            outMesh.indices.push_back(i0);
            outMesh.indices.push_back(i1);
            outMesh.indices.push_back(i2);

            if (anyEdgeFlags) {
                u8 ef = srcHasEdges ? m.triEdgeFlags[t] : 7u;
                if (flipWinding) {
                    // Swapping (v1 <-> v2): bit0(bc) stays bit0, bit1(ca) <-> bit2(ab)
                    ef = static_cast<u8>((ef & 1u) | ((ef & 2u) << 1u) | ((ef & 4u) >> 1u));
                }
                outMesh.triEdgeFlags.push_back(ef);
            }
            if (anyCellIds) {
                if (srcHasCells && m.triCellIds[t] != kInvalidU32) {
                    outMesh.triCellIds.push_back(cellOffset + m.triCellIds[t]);
                    if (m.triCellIds[t] + 1u > maxLocalCell) maxLocalCell = m.triCellIds[t] + 1u;
                } else {
                    outMesh.triCellIds.push_back(kInvalidU32);
                }
            }

            if (anyHaveUv) {
                if (srcHasUv) {
                    const u32 c0 = m.indices[t * 3 + 0];
                    const u32 c1 = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                    const u32 c2 = m.indices[t * 3 + (flipWinding ? 1 : 2)];
                    cornerUvs.push_back(m.uvs[c0]);
                    cornerUvs.push_back(m.uvs[c1]);
                    cornerUvs.push_back(m.uvs[c2]);
                } else {
                    cornerUvs.push_back({0.0f, 0.0f});
                    cornerUvs.push_back({0.0f, 0.0f});
                    cornerUvs.push_back({0.0f, 0.0f});
                }
            }

            if (useMultiMat) {
                u16 slot = baseSlot;
                if (srcHasTriMats) {
                    const u16 sLocal = m.triMaterialIds[t];
                    if (sLocal > 0 && static_cast<size_t>(sLocal - 1) < m.materialPalette.size()) {
                        slot = registerMatSlot(m.materialPalette[sLocal - 1]);
                    }
                }
                outMesh.triMaterialIds.push_back(slot);
            }
        }
        cellOffset += maxLocalCell;
    }

    outMesh.hasAuthoredUv = anyHaveUv && !cornerUvs.empty();
    outMesh.computeCreaseNormals(outMesh.hasAuthoredUv ? std::span<const Vec2f>(cornerUvs) : std::span<const Vec2f>{});
    outMesh.recomputeBounds();
    return true;
}

// =============================================================================
// Advanced Frame Core Polygon Tools (routed through unified web_poly kernel)
// =============================================================================

bool meshAvailability(const CanonicalMesh& mesh, bool& outCloseHole, bool& outBridge) {
    outCloseHole = false;
    outBridge    = false;
    if (mesh.indices.size() < 3u) return true;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, false);
    std::string err;
    return web_poly::availability(packed.pos.data(), packed.vertCount,
                                  packed.idx.data(), static_cast<u32>(packed.idx.size()),
                                  outCloseHole, outBridge, err);
}

bool hasBoundaryHole(const CanonicalMesh& mesh) {
    bool ch = false, br = false;
    return meshAvailability(mesh, ch, br) && ch;
}

bool findSimpleBoundaryLoop(const CanonicalMesh& mesh,
                            const LogicalMeshTopology& topo,
                            EdgeKey boundaryEdge,
                            std::vector<u32>& outLoop,
                            bool validateCap) {
    outLoop.clear();
    if (mesh.indices.size() < 3u) return false;
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, false);
    if (!validateCap) {
        return web_poly::findSimpleBoundaryLoopUnvalidated(
            packed.pos.data(), packed.vertCount,
            packed.idx.data(), static_cast<u32>(packed.idx.size()),
            boundaryEdge, outLoop);
    }
    web_poly::LoopOrBoundaryOutput out{};
    std::string err;
    if (!web_poly::loopOrBoundary(packed.pos.data(), packed.vertCount,
                                  packed.idx.data(), static_cast<u32>(packed.idx.size()),
                                  false, 1u, boundaryEdge.a, boundaryEdge.b, out, err)) {
        return false;
    }
    if (!out.found) return false;
    outLoop = std::move(out.vertices);
    return true;
}

u32 closeHole(CanonicalMesh& mesh,
              const CloseHoleRequest& req,
              std::vector<i32>* outSourceFaces,
              std::string* outError) {
    if (mesh.indices.size() < 3u) {
        if (outError) *outError = "Choose one closed boundary";
        return 0u;
    }
    const u32 oldTris = static_cast<u32>(mesh.indices.size() / 3u);
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, true);

    u32 flags = req.interactive ? 1u : 0u;
    u32 targetA = 0u, targetB = 0u;
    if (req.hasEdge) {
        flags |= 2u;
        targetA = req.edge.a;
        targetB = req.edge.b;
    } else if (req.hasVertex) {
        flags |= 8u;
        targetA = req.vertex;
    }

    std::vector<u32> selEdgesFlat;
    if (!req.selectedEdges.empty()) {
        selEdgesFlat.reserve(req.selectedEdges.size() * 2u);
        for (const EdgeKey& ek : req.selectedEdges) {
            selEdgesFlat.push_back(ek.a);
            selEdgesFlat.push_back(ek.b);
        }
    }

    web_poly::PolyEditOutput out{};
    std::string err;
    if (!web_poly::closeHole(packed.pos.data(), packed.vertCount,
                             packed.idx.data(), static_cast<u32>(packed.idx.size()),
                             packed.hasUv ? packed.uv.data() : nullptr,
                             static_cast<u32>(packed.uv.size()),
                             flags, targetA, targetB,
                             selEdgesFlat.empty() ? nullptr : selEdgesFlat.data(),
                             static_cast<u32>(req.selectedEdges.size()),
                             req.selectedVertices.empty() ? nullptr : req.selectedVertices.data(),
                             static_cast<u32>(req.selectedVertices.size()),
                             req.selectedFaces.empty() ? nullptr : req.selectedFaces.data(),
                             static_cast<u32>(req.selectedFaces.size()),
                             out, err)) {
        if (outError) *outError = std::move(err);
        return 0u;
    }
    if (out.interactiveNoOp || out.triCount <= packed.triCount) return 0u;
    applyWebPolyEditOutput(mesh, out, true, outSourceFaces);
    return static_cast<u32>(mesh.indices.size() / 3u) - oldTris;
}

u32 closeBoundaryHole(CanonicalMesh& mesh, EdgeKey boundaryEdge, std::vector<i32>* outSourceFaces) {
    CloseHoleRequest req{};
    req.hasEdge = true;
    req.edge    = boundaryEdge;
    return closeHole(mesh, req, outSourceFaces, nullptr);
}

u32 bridge(CanonicalMesh& mesh,
           std::span<const EdgeKey> edges,
           bool hasExplicitEdges,
           std::vector<i32>* outSourceFaces,
           std::string* outError) {
    if (mesh.indices.size() < 3u) {
        if (outError) *outError = "Choose boundary edges";
        return 0u;
    }
    const u32 oldTris = static_cast<u32>(mesh.indices.size() / 3u);
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, true);

    std::vector<u32> flatEdges;
    if (hasExplicitEdges && !edges.empty()) {
        flatEdges.reserve(edges.size() * 2u);
        for (const EdgeKey& ek : edges) {
            flatEdges.push_back(ek.a);
            flatEdges.push_back(ek.b);
        }
    }

    web_poly::PolyEditOutput out{};
    std::string err;
    if (!web_poly::bridge(packed.pos.data(), packed.vertCount,
                          packed.idx.data(), static_cast<u32>(packed.idx.size()),
                          packed.hasUv ? packed.uv.data() : nullptr,
                          static_cast<u32>(packed.uv.size()),
                          flatEdges.empty() ? nullptr : flatEdges.data(),
                          static_cast<u32>(edges.size()),
                          hasExplicitEdges,
                          out, err)) {
        if (outError) *outError = std::move(err);
        return 0u;
    }
    if (out.triCount <= packed.triCount) return 0u;
    applyWebPolyEditOutput(mesh, out, true, outSourceFaces);
    return static_cast<u32>(mesh.indices.size() / 3u) - oldTris;
}

u32 bridgeEdges(CanonicalMesh& mesh, EdgeKey edgeA, EdgeKey edgeB, std::vector<i32>* outSourceFaces) {
    const EdgeKey pair[2] = {edgeA, edgeB};
    return bridge(mesh, pair, true, outSourceFaces, nullptr);
}

u32 bridgeEdgeChains(CanonicalMesh& mesh, std::span<const EdgeKey> selectedEdges, std::vector<i32>* outSourceFaces) {
    return bridge(mesh, selectedEdges, !selectedEdges.empty(), outSourceFaces, nullptr);
}

namespace {

// Desktop already has logical edges. WASM has packed triangles or the edge
// table used for boundary queries. Both feed the same sparse graph and walks.
struct PolygonGraph {
    std::vector<size_t> offsets;
    std::vector<u32> adj;

    template<class Enumerate>
    PolygonGraph(u32 count, Enumerate edges, bool deduplicate = false)
        : offsets(static_cast<size_t>(count) + 1u) {
        edges([&](u32 a, u32 b) {
            if (a != b) { ++offsets[a + 1u]; ++offsets[b + 1u]; }
        });
        for (size_t i = 1; i < offsets.size(); ++i) offsets[i] += offsets[i - 1];
        adj.resize(offsets.back());
        auto cursor = offsets;
        edges([&](u32 a, u32 b) {
            if (a != b) { adj[cursor[a]++] = b; adj[cursor[b]++] = a; }
        });
        if (!deduplicate) return;
        size_t written = 0;
        for (u32 v = 0; v < count; ++v) {
            auto first = adj.begin() + offsets[v], last = adj.begin() + offsets[v + 1u];
            offsets[v] = written;
            if (first == last) continue;
            std::sort(first, last);
            u32 previous = kInvalidU32;
            for (; first != last; ++first) {
                if (*first != previous) adj[written++] = previous = *first;
            }
        }
        offsets.back() = written;
        adj.resize(written);
    }
};

auto logicalEdges(const auto& edges) {
    return [&edges](auto emit) {
        for (const auto& edge : edges) emit(edge.a, edge.b);
    };
}

auto logicalPoint(const LogicalMeshTopology& topo) {
    return [&topo](u32 id) {
        const auto p = topo.logicalPositions[id];
        return Vec3d{p.x, p.y, p.z};
    };
}

std::pair<std::vector<u32>, bool> walkEdgeLoop(const PolygonGraph& graph,
                                               EdgeKey seed, const auto& point) {
    const Vec3d pa = point(seed.a), pb = point(seed.b);
    const f64 ref = std::hypot(pb.x - pa.x, pb.y - pa.y, pb.z - pa.z);
    const f64 cosLim = -std::cos(kPiD / 8.0);

    auto walk = [&](u32 start, u32 next) -> std::pair<std::vector<u32>, bool> {
        std::vector<u32> path{start};
        std::unordered_set<u32> seen{start};
        u32 prevV = start, curV = next;
        while (!seen.contains(curV)) {
            path.push_back(curV);
            seen.insert(curV);
            const Vec3d pCur = point(curV), pPrev = point(prevV);
            const Vec3d dir{pPrev.x - pCur.x, pPrev.y - pCur.y, pPrev.z - pCur.z};
            const f64 len = std::hypot(dir.x, dir.y, dir.z);
            u32 bestN = kInvalidU32;
            f64 bestCost = std::numeric_limits<f64>::infinity();
            for (size_t i = graph.offsets[curV]; i < graph.offsets[curV + 1u]; ++i) {
                const u32 n = graph.adj[i];
                if (n == prevV) continue;
                const Vec3d pN = point(n);
                const Vec3d v{pN.x - pCur.x, pN.y - pCur.y, pN.z - pCur.z};
                const f64 l = std::hypot(v.x, v.y, v.z);
                const f64 prod = len * l;
                const f64 cosVal = (dir.x * v.x + dir.y * v.y + dir.z * v.z) / ((prod != 0.0) ? prod : 1.0);
                if (cosVal > cosLim) continue;
                const f64 numL = (l != 0.0) ? l : 1.0;
                const f64 denRef = (ref != 0.0) ? ref : 1.0;
                const f64 cost = cosVal + 1.0 + 0.35 * std::abs(std::log(numL / denRef));
                if (cost < bestCost || (cost == bestCost && n < bestN)) {
                    bestCost = cost;
                    bestN = n;
                }
            }
            if (bestN == kInvalidU32) break;
            prevV = curV;
            curV = bestN;
        }
        return {std::move(path), curV == start};
    };

    auto [fwd, closed] = walk(seed.a, seed.b);
    std::vector<u32> ids = std::move(fwd);
    if (!closed) {
        auto [bwd, bClosed] = walk(seed.b, seed.a);
        (void)bClosed;
        if (bwd.size() > 2u) {
            std::vector<u32> combined;
            combined.reserve(bwd.size() - 2u + ids.size());
            for (size_t i = bwd.size(); i-- > 2u;) combined.push_back(bwd[i]);
            combined.insert(combined.end(), ids.begin(), ids.end());
            ids = std::move(combined);
        }
    }
    return {std::move(ids), closed};
}

void geodesicWeights(const PolygonGraph& graph, const auto& point, std::span<const u32> seeds,
                     f64 radius, const f64* mat16Ptr, std::vector<f32>& outWeights) {
    const auto vertCount = static_cast<u32>(graph.offsets.size() - 1u);
    const bool hasMat = (mat16Ptr != nullptr);
    f64 m00 = 1, m10 = 0, m20 = 0, m01 = 0, m11 = 1, m21 = 0, m02 = 0, m12 = 0, m22 = 1;
    if (hasMat) {
        m00 = mat16Ptr[0]; m10 = mat16Ptr[1]; m20 = mat16Ptr[2];
        m01 = mat16Ptr[4]; m11 = mat16Ptr[5]; m21 = mat16Ptr[6];
        m02 = mat16Ptr[8]; m12 = mat16Ptr[9]; m22 = mat16Ptr[10];
    }

    const f64 kInf = std::numeric_limits<f64>::infinity();
    std::vector<f64> dist(vertCount, kInf);
    struct HeapNode { f64 d; u32 v; };
    std::vector<HeapNode> heap;
    heap.reserve(std::min<size_t>(vertCount, 4096u));
    auto pushHeap = [&](f64 d, u32 v) {
        size_t i = heap.size();
        heap.push_back({d, v});
        while (i > 0u) {
            const size_t p = (i - 1u) >> 1u;
            if (heap[p].d <= d) break;
            heap[i] = heap[p];
            i = p;
        }
        heap[i] = {d, v};
    };
    auto popHeap = [&]() -> HeapNode {
        const HeapNode top = heap[0];
        const HeapNode last = heap.back();
        heap.pop_back();
        if (!heap.empty()) {
            size_t i = 0u, n = heap.size();
            heap[0] = last;
            while (i * 2u + 1u < n) {
                size_t j = i * 2u + 1u;
                if (j + 1u < n && heap[j + 1u].d < heap[j].d) ++j;
                if (heap[i].d <= heap[j].d) break;
                std::swap(heap[i], heap[j]);
                i = j;
            }
        }
        return top;
    };

    for (u32 s : seeds) {
        if (s < vertCount && dist[s] != 0.0) {
            dist[s] = 0.0;
            pushHeap(0.0, s);
        }
    }

    while (!heap.empty()) {
        const HeapNode cur = popHeap();
        if (cur.d != dist[cur.v] || cur.d > radius) continue;
        const Vec3d p = point(cur.v);
        const size_t aBeg = graph.offsets[cur.v], aEnd = graph.offsets[cur.v + 1u];
        for (size_t k = aBeg; k < aEnd; ++k) {
            const u32 q = graph.adj[k];
            if (q == cur.v || dist[q] <= cur.d) continue;
            const Vec3d neighbor = point(q);
            f64 dx = p.x - neighbor.x, dy = p.y - neighbor.y, dz = p.z - neighbor.z;
            if (hasMat) {
                const f64 tx = m00 * dx + m01 * dy + m02 * dz;
                const f64 ty = m10 * dx + m11 * dy + m12 * dz;
                const f64 tz = m20 * dx + m21 * dy + m22 * dz;
                dx = tx; dy = ty; dz = tz;
            }
            const f64 nextD = cur.d + std::hypot(dx, dy, dz);
            if (nextD < dist[q] && nextD <= radius) {
                dist[q] = nextD;
                pushHeap(nextD, q);
            }
        }
    }

    outWeights.resize(vertCount);
    const f64 invR = kPiD / radius;
    for (u32 i = 0; i < vertCount; ++i) {
        const f64 x = dist[i];
        outWeights[i] = (x > radius) ? 0.0f : static_cast<f32>(0.5 + 0.5 * std::cos(x * invR));
    }
}

} // namespace

std::vector<EdgeKey> selectEdgeLoop(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, EdgeKey seedEdge) {
    std::vector<EdgeKey> loop;
    const u32 nVerts = topo.logicalVertexCount();
    if (seedEdge.a >= nVerts || seedEdge.b >= nVerts || seedEdge.a == seedEdge.b) return loop;
    if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), seedEdge) == topo.uniqueEdges.end()) return loop;

    const PolygonGraph graph(nVerts, logicalEdges(topo.uniqueEdges));
    auto [ids, closed] = walkEdgeLoop(graph, seedEdge, logicalPoint(topo));
    loop.reserve(ids.size());
    for (size_t i = 1; i < ids.size(); ++i) loop.push_back(EdgeKey::make(ids[i - 1], ids[i]));
    if (closed && ids.size() >= 3u) loop.push_back(EdgeKey::make(ids.back(), ids.front()));
    std::sort(loop.begin(), loop.end());
    loop.erase(std::unique(loop.begin(), loop.end()), loop.end());
    (void)mesh;
    return loop;
}

std::vector<u32> selectConnectedIsland(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, u32 seedTri) {
    std::vector<u32> out;
    const u32 triCount = static_cast<u32>(mesh.indices.size() / 3);
    if (seedTri >= triCount) return out;

    // Vertex-adjacent triangle traversal (matches canonical HTML traverseConnected, including vertex-pinched islands)
    std::vector<std::vector<u32>> vertTris(topo.logicalVertexCount());
    for (u32 t = 0; t < triCount; ++t) {
        const u32 l0 = topo.vertToLogical[mesh.indices[t * 3 + 0]];
        const u32 l1 = topo.vertToLogical[mesh.indices[t * 3 + 1]];
        const u32 l2 = topo.vertToLogical[mesh.indices[t * 3 + 2]];
        if (l0 < vertTris.size()) vertTris[l0].push_back(t);
        if (l1 < vertTris.size() && l1 != l0) vertTris[l1].push_back(t);
        if (l2 < vertTris.size() && l2 != l0 && l2 != l1) vertTris[l2].push_back(t);
    }

    std::vector<u8> visited(triCount, 0);
    std::vector<u32> queue{seedTri};
    visited[seedTri] = 1;
    size_t head = 0;
    while (head < queue.size()) {
        const u32 t = queue[head++];
        out.push_back(t);
        const u32 lv[3] = {
            topo.vertToLogical[mesh.indices[t * 3 + 0]],
            topo.vertToLogical[mesh.indices[t * 3 + 1]],
            topo.vertToLogical[mesh.indices[t * 3 + 2]]
        };
        for (int c = 0; c < 3; ++c) {
            if (lv[c] >= vertTris.size()) continue;
            for (u32 nbTri : vertTris[lv[c]]) {
                if (nbTri < triCount && !visited[nbTri]) {
                    visited[nbTri] = 1;
                    queue.push_back(nbTri);
                }
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<f32> computeSoftSelectionWeights(const LogicalMeshTopology& topo,
                                             std::span<const u32> seedLogicalVerts,
                                             f32 radius,
                                             const Mat4d* ownerWorld) {
    const u32 nv = topo.logicalVertexCount();
    std::vector<f32> weights(nv, 0.0f);
    if (nv == 0 || seedLogicalVerts.empty()) return weights;
    if (radius <= 1e-12f) {
        for (u32 v : seedLogicalVerts) if (v < nv) weights[v] = 1.0f;
        return weights;
    }

    const PolygonGraph graph(nv, logicalEdges(topo.uniqueEdges));
    geodesicWeights(graph, logicalPoint(topo), seedLogicalVerts, radius,
                    ownerWorld ? ownerWorld->m : nullptr, weights);
    return weights;
}

void applySoftLogicalVertexDelta(CanonicalMesh& mesh,
                                 const LogicalMeshTopology& topo,
                                 std::span<const f32> weights,
                                 std::span<const Vec3f> beforePositions,
                                 const Mat4d& localDelta) {
    if (beforePositions.size() != mesh.positions.size()) return;
    mesh.positions.assign(beforePositions.begin(), beforePositions.end());
    const u32 nv = std::min<u32>(topo.logicalVertexCount(), static_cast<u32>(weights.size()));
    for (u32 lv = 0; lv < nv; ++lv) {
        const f32 w = weights[lv];
        if (w <= 1e-5f) continue;
        for (u32 aliasIdx : topo.logicalToAliases[lv]) {
            const Vec3f p0 = beforePositions[aliasIdx];
            const Vec3d p1 = localDelta.transformPoint({p0.x, p0.y, p0.z});
            mesh.positions[aliasIdx] = {
                p0.x + (static_cast<f32>(p1.x) - p0.x) * w,
                p0.y + (static_cast<f32>(p1.y) - p0.y) * w,
                p0.z + (static_cast<f32>(p1.z) - p0.z) * w
            };
        }
    }
    mesh.computeSmoothNormals();
    mesh.recomputeBounds();
}

bool addPointOnEdge(CanonicalMesh& mesh,
                    u32 lvLo,
                    u32 lvHi,
                    f64 tFromMin,
                    u32& outNewLogicalVert,
                    std::vector<i32>* outSourceFaces,
                    std::string* outError) {
    if (mesh.indices.size() < 3u || lvLo == lvHi) {
        if (outError) *outError = "Unknown mesh edge";
        return false;
    }
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, true);
    const u32 a = std::min(lvLo, lvHi);
    const u32 b = std::max(lvLo, lvHi);
    web_poly::PolyEditOutput out{};
    std::string err;
    if (!web_poly::addPoint(packed.pos.data(), packed.vertCount,
                            packed.idx.data(), static_cast<u32>(packed.idx.size()),
                            packed.hasUv ? packed.uv.data() : nullptr,
                            static_cast<u32>(packed.uv.size()),
                            true, a, b, tFromMin, 0.0, 0.0, out, err)) {
        if (outError) *outError = std::move(err);
        return false;
    }
    applyWebPolyEditOutput(mesh, out, false, outSourceFaces);
    outNewLogicalVert = out.hasCreatedVertex && out.createdVertex >= 0
                            ? static_cast<u32>(out.createdVertex)
                            : kInvalidU32;
    return true;
}

bool addPointOnFace(CanonicalMesh& mesh,
                    u32 triIdx,
                    Vec3d barycentric,
                    u32& outNewLogicalVert,
                    std::vector<i32>* outSourceFaces,
                    std::string* outError) {
    if (mesh.indices.size() < 3u) {
        if (outError) *outError = "Choose a triangle";
        return false;
    }
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, true);
    web_poly::PolyEditOutput out{};
    std::string err;
    if (!web_poly::addPoint(packed.pos.data(), packed.vertCount,
                            packed.idx.data(), static_cast<u32>(packed.idx.size()),
                            packed.hasUv ? packed.uv.data() : nullptr,
                            static_cast<u32>(packed.uv.size()),
                            false, triIdx, 0u,
                            barycentric.x, barycentric.y, barycentric.z, out, err)) {
        if (outError) *outError = std::move(err);
        return false;
    }
    applyWebPolyEditOutput(mesh, out, false, outSourceFaces);
    outNewLogicalVert = out.hasCreatedVertex && out.createdVertex >= 0
                            ? static_cast<u32>(out.createdVertex)
                            : kInvalidU32;
    return true;
}

bool insertVertexOnEdge(CanonicalMesh& mesh,
                        u32 lvA,
                        u32 lvB,
                        f32 t,
                        u32& outNewLogicalVert,
                        std::vector<i32>* outSourceFaces) {
    if (lvA == lvB || !std::isfinite(t) || t <= 1e-6f || t >= 1.0f - 1e-6f) return false;
    const f64 tFromMin = (lvA < lvB) ? static_cast<f64>(t) : (1.0 - static_cast<f64>(t));
    return addPointOnEdge(mesh, std::min(lvA, lvB), std::max(lvA, lvB), tFromMin, outNewLogicalVert, outSourceFaces, nullptr);
}

bool insertVertexOnTriangleOrEdge(CanonicalMesh& mesh,
                                  u32 triIdx,
                                  Vec3f hitLocal,
                                  bool snapToEdge,
                                  u32& outNewLogicalVert,
                                  std::vector<i32>* outSourceFaces) {
    const size_t triCount = mesh.indices.size() / 3u;
    if (triIdx >= triCount) return false;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const u32 i0 = mesh.indices[triIdx * 3u + 0u];
    const u32 i1 = mesh.indices[triIdx * 3u + 1u];
    const u32 i2 = mesh.indices[triIdx * 3u + 2u];
    const Vec3f p[3] = {mesh.positions[i0], mesh.positions[i1], mesh.positions[i2]};
    const u32 lv[3]  = {topo.vertToLogical[i0], topo.vertToLogical[i1], topo.vertToLogical[i2]};

    if (snapToEdge) {
        f32 bestEdgeDist = std::numeric_limits<f32>::max();
        int bestEdge = 0;
        f32 bestEdgeT = 0.5f;
        for (int e = 0; e < 3; ++e) {
            const Vec3f a = p[e], b = p[(e + 1) % 3];
            const Vec3f ab = b - a;
            const f32 ab2 = dot(ab, ab);
            const f32 t = ab2 > 1e-12f ? std::clamp(dot(hitLocal - a, ab) / ab2, 1e-6f, 1.0f - 1e-6f) : 0.5f;
            const Vec3f proj = a + ab * t;
            const f32 d = length(hitLocal - proj);
            if (d < bestEdgeDist) { bestEdgeDist = d; bestEdge = e; bestEdgeT = t; }
        }
        return insertVertexOnEdge(mesh, lv[bestEdge], lv[(bestEdge + 1) % 3], bestEdgeT, outNewLogicalVert, outSourceFaces);
    }

    const Vec3d p0{p[0].x, p[0].y, p[0].z};
    const Vec3d p1{p[1].x, p[1].y, p[1].z};
    const Vec3d p2{p[2].x, p[2].y, p[2].z};
    const Vec3d hp{hitLocal.x, hitLocal.y, hitLocal.z};
    const Vec3d v0 = p1 - p0, v1 = p2 - p0, v2 = hp - p0;
    const f64 d00 = dot(v0, v0), d01 = dot(v0, v1), d11 = dot(v1, v1);
    const f64 d20 = dot(v2, v0), d21 = dot(v2, v1);
    const f64 denom = d00 * d11 - d01 * d01;
    f64 w0 = 1.0 / 3.0, w1 = 1.0 / 3.0, w2 = 1.0 / 3.0;
    if (std::abs(denom) > 1e-24) {
        w1 = (d11 * d20 - d01 * d21) / denom;
        w2 = (d00 * d21 - d01 * d20) / denom;
        w0 = 1.0 - w1 - w2;
    }
    w0 = std::max(w0, 1e-5);
    w1 = std::max(w1, 1e-5);
    w2 = std::max(w2, 1e-5);
    const f64 invSum = 1.0 / (w0 + w1 + w2);
    return addPointOnFace(mesh, triIdx, {w0 * invSum, w1 * invSum, w2 * invSum}, outNewLogicalVert, outSourceFaces, nullptr);
}

u32 lineCutWithCamera(CanonicalMesh& mesh,
                      const LineCutCameraDesc& cam,
                      std::span<const Vec2d> screenLine,
                      bool visibleOnly,
                      std::span<const u32> cutFaces,
                      std::span<const EdgeKey> cutEdges,
                      std::vector<i32>* outSourceFaces,
                      std::string* outError,
                      bool* outChanged) {
    if (outChanged) *outChanged = false;
    if (mesh.indices.size() < 3u || screenLine.size() < 2u) {
        if (outError) *outError = "Line Cut needs projected vertices and a line";
        return 0u;
    }
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, true);

    const f64 w = static_cast<f64>(std::max<u32>(cam.viewW, 1u));
    const f64 h = static_cast<f64>(std::max<u32>(cam.viewH, 1u));
    const f64 aspect = w / h;
    const f64 tanHalfY = std::tan(cam.fovYRad * 0.5);
    const Vec3d r = cam.rightWorld;
    const Vec3d u = cam.upWorld;
    const Vec3d f = cam.forwardWorld;

    std::vector<f64> screen(static_cast<size_t>(packed.vertCount) * 3u);
    for (u32 vi = 0; vi < packed.vertCount; ++vi) {
        const size_t o = static_cast<size_t>(vi) * 3u;
        const Vec3d lp{packed.pos[o], packed.pos[o + 1u], packed.pos[o + 2u]};
        const Vec3d wp = cam.worldMatrix.transformPoint(lp);
        const Vec3d rel = wp - cam.camPosWorld;
        const f64 vx = dot(rel, r);
        const f64 vy = dot(rel, u);
        const f64 vz = dot(rel, f);
        if (cam.ortho) {
            const f64 halfH = std::max(cam.orthoHalfHeight, 1e-6);
            const f64 halfW = halfH * aspect;
            screen[o + 0u] = ((vx / halfW) * 0.5 + 0.5) * w;
            screen[o + 1u] = (0.5 - (vy / halfH) * 0.5) * h;
            screen[o + 2u] = 1.0;
        } else if (vz <= 1e-5) {
            screen[o + 0u] = 0.0;
            screen[o + 1u] = 0.0;
            screen[o + 2u] = vz;
        } else {
            screen[o + 0u] = ((vx / (vz * tanHalfY * aspect)) * 0.5 + 0.5) * w;
            screen[o + 1u] = (0.5 - (vy / (vz * tanHalfY)) * 0.5) * h;
            screen[o + 2u] = vz;
        }
    }

    std::vector<f64> lineFlat(screenLine.size() * 2u);
    for (size_t i = 0; i < screenLine.size(); ++i) {
        lineFlat[i * 2u + 0u] = screenLine[i].x;
        lineFlat[i * 2u + 1u] = screenLine[i].y;
    }

    std::vector<web_poly::VisibleLineRun> visRuns;
    if (visibleOnly) {
        LocalTriBvh bvh;
        bvh.build(packed.pos, packed.idx);
        const Mat4d invWorld = Mat4d::inverseAffine(cam.worldMatrix);
        const f64 minT = cam.ortho ? -1e30 : 1e-5;
        for (size_t i = 1; i < screenLine.size(); ++i) {
            const Vec2d A = screenLine[i - 1u];
            const Vec2d B = screenLine[i];
            const f64 segLen = std::hypot(B.x - A.x, B.y - A.y);
            const u32 n = std::clamp<u32>(static_cast<u32>(std::ceil(segLen)), 1u, 16384u);
            std::vector<u32> hits(n, kInvalidU32);
            for (u32 j = 0; j < n; ++j) {
                const f64 t = (static_cast<f64>(j) + 0.5) / static_cast<f64>(n);
                const f64 px = A.x + (B.x - A.x) * t;
                const f64 py = A.y + (B.y - A.y) * t;
                const f64 ndcX = (px / w) * 2.0 - 1.0;
                const f64 ndcY = 1.0 - (py / h) * 2.0;
                Vec3d roW{}, rdW{};
                if (cam.ortho) {
                    const f64 halfH = cam.orthoHalfHeight;
                    const f64 halfW = halfH * aspect;
                    roW = cam.camPosWorld + r * (ndcX * halfW) + u * (ndcY * halfH);
                    rdW = f;
                } else {
                    roW = cam.camPosWorld;
                    rdW = normalize(f + r * (ndcX * aspect * tanHalfY) + u * (ndcY * tanHalfY));
                }
                const Vec3d roL = invWorld.transformPoint(roW);
                const Vec3d rdL = invWorld.transformVector(rdW);
                hits[j] = bvh.raycast(roL, rdL, minT);
            }
            for (u32 j = 0; j < n;) {
                const u32 face = hits[j];
                const u32 start = j;
                while (++j < n && hits[j] == face) {}
                if (face == kInvalidU32 || face >= packed.triCount) continue;
                visRuns.push_back(web_poly::VisibleLineRun{
                    static_cast<u32>(i), face,
                    A.x, A.y, B.x, B.y,
                    static_cast<f64>(start) / static_cast<f64>(n),
                    static_cast<f64>(j) / static_cast<f64>(n),
                    1.0 / static_cast<f64>(n)
                });
            }
        }
    }

    std::vector<u32> flatCutEdges;
    if (!cutEdges.empty()) {
        flatCutEdges.reserve(cutEdges.size() * 2u);
        for (const EdgeKey& ek : cutEdges) {
            flatCutEdges.push_back(ek.a);
            flatCutEdges.push_back(ek.b);
        }
    }

    web_poly::PolyEditOutput out{};
    std::string err;
    if (!web_poly::lineCut(packed.pos.data(), packed.vertCount,
                           packed.idx.data(), static_cast<u32>(packed.idx.size()),
                           packed.hasUv ? packed.uv.data() : nullptr,
                           static_cast<u32>(packed.uv.size()),
                           nullptr, screen.data(), static_cast<u32>(screen.size()),
                           lineFlat.data(), static_cast<u32>(screenLine.size()),
                           visibleOnly, visRuns.empty() ? nullptr : visRuns.data(), static_cast<u32>(visRuns.size()),
                           cutFaces.empty() ? nullptr : cutFaces.data(), static_cast<u32>(cutFaces.size()),
                           flatCutEdges.empty() ? nullptr : flatCutEdges.data(), static_cast<u32>(cutEdges.size()),
                           out, err)) {
        if (outError) *outError = std::move(err);
        return 0u;
    }

    const bool changed = (out.vertexCount != packed.vertCount || out.triCount != packed.triCount);
    if (outChanged) *outChanged = changed;
    if (!changed) return 0u;
    applyWebPolyEditOutput(mesh, out, false, outSourceFaces);
    return (out.triCount > packed.triCount) ? (out.triCount - packed.triCount) : 0u;
}

u32 meshLineCut(CanonicalMesh& mesh,
                std::span<const Vec3f> localPolyline,
                Vec3f viewDirLocal,
                bool visibleOnly) {
    if (mesh.indices.size() < 3u || localPolyline.size() < 2u) return 0u;
    const Vec3d fwd = normalize(Vec3d{viewDirLocal.x, viewDirLocal.y, viewDirLocal.z});
    if (length(fwd) < 1e-9) return 0u;
    const Vec3d refUp = (std::abs(fwd.y) > 0.9) ? Vec3d{0.0, 0.0, 1.0} : Vec3d{0.0, 1.0, 0.0};
    const Vec3d right = normalize(cross(fwd, refUp));
    const Vec3d up    = cross(right, fwd);

    Vec3d cmin{1e300, 1e300, 1e300}, cmax{-1e300, -1e300, -1e300};
    auto expand = [&](const Vec3d& p) {
        cmin = {std::min(cmin.x, p.x), std::min(cmin.y, p.y), std::min(cmin.z, p.z)};
        cmax = {std::max(cmax.x, p.x), std::max(cmax.y, p.y), std::max(cmax.z, p.z)};
    };
    for (const Vec3f& p : mesh.positions) expand({p.x, p.y, p.z});
    for (const Vec3f& p : localPolyline) expand({p.x, p.y, p.z});
    const Vec3d center{(cmin.x + cmax.x) * 0.5, (cmin.y + cmax.y) * 0.5, (cmin.z + cmax.z) * 0.5};
    const f64 radius = std::max(0.5 * length(cmax - cmin), 1.0);

    LineCutCameraDesc cam{};
    cam.worldMatrix     = Mat4d::identity();
    cam.camPosWorld     = center - fwd * (radius * 4.0);
    cam.rightWorld      = right;
    cam.upWorld         = up;
    cam.forwardWorld    = fwd;
    cam.orthoHalfHeight = radius * 1.25;
    cam.viewW           = 1024u;
    cam.viewH           = 1024u;
    cam.ortho           = true;

    std::vector<Vec2d> screenLine;
    screenLine.reserve(localPolyline.size());
    for (const Vec3f& lp : localPolyline) {
        const Vec3d rel = Vec3d{lp.x, lp.y, lp.z} - cam.camPosWorld;
        const f64 vx = dot(rel, right);
        const f64 vy = dot(rel, up);
        const f64 sx = ((vx / cam.orthoHalfHeight) * 0.5 + 0.5) * 1024.0;
        const f64 sy = (0.5 - (vy / cam.orthoHalfHeight) * 0.5) * 1024.0;
        screenLine.push_back({sx, sy});
    }
    return lineCutWithCamera(mesh, cam, screenLine, visibleOnly);
}

bool assignMaterialToFaces(CanonicalMesh& mesh,
                           std::span<const u32> faceIndices,
                           u32 globalMaterialId) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triCount == 0 || faceIndices.empty() || globalMaterialId == kInvalidU32) return false;
    if (mesh.triMaterialIds.size() != triCount) {
        mesh.triMaterialIds.assign(triCount, 0u);
    }
    u16 paletteSlot = 0;
    for (size_t i = 0; i < mesh.materialPalette.size(); ++i) {
        if (mesh.materialPalette[i] == globalMaterialId) {
            paletteSlot = static_cast<u16>(i + 1u);
            break;
        }
    }
    if (paletteSlot == 0) {
        mesh.materialPalette.push_back(globalMaterialId);
        paletteSlot = static_cast<u16>(mesh.materialPalette.size());
    }
    bool changed = false;
    for (u32 f : faceIndices) {
        if (f < triCount) {
            mesh.triMaterialIds[f] = paletteSlot;
            changed = true;
        }
    }
    return changed;
}

u32 duplicateSelectedFaces(CanonicalMesh& mesh, ComponentSelection& sel) {
    const u32 triCount = static_cast<u32>(mesh.indices.size() / 3);
    if (triCount == 0 || sel.faces.empty()) return 0;

    const bool hasUvs     = (mesh.uvs.size() == mesh.positions.size());
    const bool hasNormals = (mesh.normals.size() == mesh.positions.size());
    const bool hasEf      = (mesh.vertexEdgeFlags.size() == mesh.positions.size());
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);

    std::unordered_map<u32, u32> vertRemap;
    vertRemap.reserve(sel.faces.size() * 3);

    std::vector<u32> newFaces;
    newFaces.reserve(sel.faces.size());

    for (u32 f : sel.faces) {
        if (f >= triCount) continue;
        const u32 newTriIdx = static_cast<u32>(mesh.indices.size() / 3);
        for (int c = 0; c < 3; ++c) {
            const u32 oldVi = mesh.indices[f * 3 + c];
            auto it = vertRemap.find(oldVi);
            u32 newVi = 0;
            if (it != vertRemap.end()) {
                newVi = it->second;
            } else {
                newVi = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(mesh.positions[oldVi]);
                if (hasNormals) mesh.normals.push_back(mesh.normals[oldVi]);
                if (hasUvs) mesh.uvs.push_back(mesh.uvs[oldVi]);
                if (hasEf) mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[oldVi]);
                vertRemap.emplace(oldVi, newVi);
            }
            mesh.indices.push_back(newVi);
        }
        if (hasTriMats) mesh.triMaterialIds.push_back(mesh.triMaterialIds[f]);
        if (hasTriEdge) mesh.triEdgeFlags.push_back(mesh.triEdgeFlags[f]);
        newFaces.push_back(newTriIdx);
    }

    if (newFaces.empty()) return 0;
    mesh.recomputeBounds();
    sel.faces = std::move(newFaces);
    return static_cast<u32>(sel.faces.size());
}

// =============================================================================
// Unified PWA / WASM Polygon Kernel (1:1 Float64 topology & UV parity with FramePolygonKernel)
// =============================================================================
namespace web_poly {

namespace {

constexpr u64 kInvalidEdgeU64 = ~static_cast<u64>(0u);

inline u64 packEdgeU64(u32 a, u32 b) {
    if (a == kInvalidU32 || b == kInvalidU32) return kInvalidEdgeU64;
    const u32 lo = (a < b) ? a : b;
    const u32 hi = (a < b) ? b : a;
    return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
}

inline u64 mixEdgeU64(u64 k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return k;
}

struct FlatEdgeSet {
    std::vector<u64> keys;
    std::vector<u8>  used;
    size_t           mask = 0;

    void init(size_t expected) {
        size_t cap = 16u;
        const size_t target = expected * 2u + 8u;
        while (cap < target) cap <<= 1u;
        keys.assign(cap, 0u);
        used.assign(cap, 0u);
        mask = cap - 1u;
    }

    void insert(u64 k) {
        size_t s = static_cast<size_t>(mixEdgeU64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) return;
            s = (s + 1u) & mask;
        }
        used[s] = 1u;
        keys[s] = k;
    }

    bool contains(u64 k) const {
        if (used.empty()) return false;
        size_t s = static_cast<size_t>(mixEdgeU64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) return true;
            s = (s + 1u) & mask;
        }
        return false;
    }

    void erase(u64 k) {
        if (used.empty()) return;
        size_t s = static_cast<size_t>(mixEdgeU64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) {
                // Backward-shift deletion in linear-probing table
                size_t hole = s;
                size_t cur = (s + 1u) & mask;
                while (used[cur]) {
                    const size_t ideal = static_cast<size_t>(mixEdgeU64(keys[cur])) & mask;
                    const bool move = (hole <= cur) ? (ideal <= hole || ideal > cur)
                                                    : (ideal <= hole && ideal > cur);
                    if (move) {
                        keys[hole] = keys[cur];
                        hole = cur;
                    }
                    cur = (cur + 1u) & mask;
                }
                used[hole] = 0u;
                return;
            }
            s = (s + 1u) & mask;
        }
    }
};

struct PolyEdgeEntry {
    u32 a     = 0;
    u32 b     = 0;
    u32 count = 0;
    i32 f0    = -1;
};

struct PolyEdgeTable {
    std::vector<u64>           slotKeys;
    std::vector<u32>           slotIdx;
    std::vector<u8>            slotUsed;
    size_t                     mask = 0;
    std::vector<PolyEdgeEntry> entries;

    void build(const u32* ix, u32 fLen) {
        const size_t ixLen = static_cast<size_t>(fLen) * 3u;
        size_t cap = 16u;
        while (cap <= ixLen * 2u) cap <<= 1u;
        slotKeys.assign(cap, 0u);
        slotIdx.assign(cap, 0u);
        slotUsed.assign(cap, 0u);
        mask = cap - 1u;
        entries.clear();
        entries.reserve(std::max<size_t>(4u, ixLen));

        for (u32 f = 0; f < fLen; ++f) {
            const u32 i0 = ix[f * 3u], i1 = ix[f * 3u + 1u], i2 = ix[f * 3u + 2u];
            const u32 tri[3] = {i0, i1, i2};
            for (int k = 0; k < 3; ++k) {
                const u32 a = tri[k], b = tri[(k + 1) % 3];
                const u64 id = packEdgeU64(a, b);
                size_t s = static_cast<size_t>(mixEdgeU64(id)) & mask;
                while (true) {
                    if (!slotUsed[s]) {
                        const u32 ei = static_cast<u32>(entries.size());
                        slotUsed[s] = 1u;
                        slotKeys[s] = id;
                        slotIdx[s] = ei;
                        entries.push_back({a, b, 1u, static_cast<i32>(f)});
                        break;
                    }
                    if (slotKeys[s] == id) {
                        ++entries[slotIdx[s]].count;
                        break;
                    }
                    s = (s + 1u) & mask;
                }
            }
        }
    }

    const PolyEdgeEntry* get(u64 id) const {
        if (id == kInvalidEdgeU64 || slotUsed.empty()) return nullptr;
        size_t s = static_cast<size_t>(mixEdgeU64(id)) & mask;
        while (slotUsed[s]) {
            if (slotKeys[s] == id) return &entries[slotIdx[s]];
            s = (s + 1u) & mask;
        }
        return nullptr;
    }

    std::vector<PolyEdgeEntry> boundaryEdges() const {
        std::vector<PolyEdgeEntry> out;
        for (const auto& e : entries) {
            if (e.count == 1u) out.push_back(e);
        }
        return out;
    }
};

std::vector<std::vector<u32>> buildBoundaryLoops(const std::vector<PolyEdgeEntry>& chosen) {
    std::unordered_map<u32, std::vector<size_t>> incident;
    incident.reserve(chosen.size() * 2u);
    for (size_t i = 0; i < chosen.size(); ++i) {
        incident[chosen[i].a].push_back(i);
        incident[chosen[i].b].push_back(i);
    }
    std::vector<u8> visited(chosen.size(), 0u);
    std::unordered_set<u32> visitedVertices;
    visitedVertices.reserve(chosen.size() * 2u);
    std::vector<std::vector<u32>> loops;

    for (size_t fi = 0; fi < chosen.size(); ++fi) {
        if (visited[fi]) continue;
        std::vector<size_t> queue{fi};
        visited[fi] = 1u;
        bool closed = true;
        for (size_t qi = 0; qi < queue.size(); ++qi) {
            const PolyEdgeEntry& edge = chosen[queue[qi]];
            const u32 verts[2] = {edge.a, edge.b};
            for (int vi = 0; vi < 2; ++vi) {
                const u32 v = verts[vi];
                if (visitedVertices.contains(v)) continue;
                visitedVertices.insert(v);
                const auto& at = incident[v];
                if (at.size() != 2u) closed = false;
                for (size_t nextIdx : at) {
                    if (!visited[nextIdx]) {
                        visited[nextIdx] = 1u;
                        queue.push_back(nextIdx);
                    }
                }
            }
        }
        if (!closed) continue;
        std::vector<u32> ids;
        u32 v = chosen[fi].a;
        size_t edgeIdx = fi;
        do {
            ids.push_back(v);
            const PolyEdgeEntry& e = chosen[edgeIdx];
            v = (e.a == v) ? e.b : e.a;
            const auto& at = incident[v];
            edgeIdx = (at[0] == edgeIdx) ? at[1] : at[0];
        } while (v != ids[0]);
        if (ids.size() >= 3u) loops.push_back(std::move(ids));
    }
    return loops;
}

const std::vector<u32>* findBoundaryAt(const std::vector<std::vector<u32>>& loops,
                                       u32 targetKind, u32 targetA, u32 targetB) {
    if (targetKind == 3u) return nullptr; // explicit invalid edge
    if (targetKind == 1u) {
        const u64 target = packEdgeU64(targetA, targetB);
        if (target == kInvalidEdgeU64) return nullptr;
        for (const auto& ids : loops) {
            for (size_t i = 0; i < ids.size(); ++i) {
                if (packEdgeU64(ids[i], ids[(i + 1u) % ids.size()]) == target) return &ids;
            }
        }
        return nullptr;
    }
    if (targetKind == 2u) {
        for (const auto& ids : loops) {
            if (std::find(ids.begin(), ids.end(), targetA) != ids.end()) return &ids;
        }
        return nullptr;
    }
    return (loops.size() == 1u) ? &loops[0] : nullptr;
}

struct PolyWorkspace {
    std::vector<f64> p;
    std::vector<u32> ix;
    std::vector<i32> sources;
    std::vector<f64> uv;
    u32              vLen   = 0;
    u32              fLen   = 0;
    bool             hasUV  = false;

    struct BvhNode {
        u32 start = 0;
        u32 end   = 0;
        f64 minX  = 0.0, minY = 0.0, minZ = 0.0;
        f64 maxX  = 0.0, maxY = 0.0, maxZ = 0.0;
        i32 left  = -1;
        i32 right = -1;
    };
    struct BvhTree {
        bool                 valid   = false;
        u32                  indexed = 0;
        std::vector<f64>     boxes;
        std::vector<u32>     order;
        std::vector<BvhNode> nodes;
        std::vector<i32>     stack;
    } bvh;

    bool initReadOnly(const f32* posPtr, u32 vertCount, const u32* idxPtr, u32 idxCount, std::string& outError) {
        vLen = vertCount;
        fLen = idxCount / 3u;
        hasUV = false;
        p.resize(static_cast<size_t>(vLen) * 3u);
        for (size_t i = 0; i < p.size(); ++i) p[i] = static_cast<f64>(posPtr[i]);
        ix.assign(idxPtr, idxPtr + static_cast<size_t>(fLen) * 3u);
        for (u32 idx : ix) {
            if (idx >= vLen) {
                outError = "Polygon mesh index out of bounds";
                return false;
            }
        }
        return true;
    }

    bool initEditable(const f32* posPtr, u32 vertCount,
                      const u32* idxPtr, u32 idxCount,
                      const f32* uvPtr, u32 uvFloatCount,
                      std::string& outError) {
        vLen = vertCount;
        fLen = idxCount / 3u;
        hasUV = (uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(fLen) * 6u);
        p.resize(static_cast<size_t>(vLen) * 3u);
        p.reserve(static_cast<size_t>(vLen) * 3u + 48u);
        for (size_t i = 0; i < p.size(); ++i) p[i] = static_cast<f64>(posPtr[i]);
        ix.assign(idxPtr, idxPtr + static_cast<size_t>(fLen) * 3u);
        ix.reserve(static_cast<size_t>(fLen) * 3u + 48u);
        for (u32 idx : ix) {
            if (idx >= vLen) {
                outError = "Polygon mesh index out of bounds";
                return false;
            }
        }
        sources.resize(fLen);
        sources.reserve(static_cast<size_t>(fLen) + 16u);
        for (u32 i = 0; i < fLen; ++i) sources[i] = static_cast<i32>(i);
        if (hasUV) {
            uv.resize(static_cast<size_t>(fLen) * 6u);
            uv.reserve(static_cast<size_t>(fLen) * 6u + 96u);
            for (size_t i = 0; i < uv.size(); ++i) uv[i] = static_cast<f64>(uvPtr[i]);
        }
        return true;
    }

    Vec3d point(u32 i) const {
        const size_t o = static_cast<size_t>(i) * 3u;
        return {p[o], p[o + 1u], p[o + 2u]};
    }

    u32 addCoord(f64 x, f64 y, f64 z) {
        const u32 id = vLen++;
        p.push_back(x);
        p.push_back(y);
        p.push_back(z);
        return id;
    }

    void append(std::array<u32, 3> tri, i32 source = -1, const f64* cornerUV = nullptr) {
        ix.push_back(tri[0]);
        ix.push_back(tri[1]);
        ix.push_back(tri[2]);
        sources.push_back(source);
        ++fLen;
        if (hasUV) {
            if (cornerUV) {
                for (int k = 0; k < 6; ++k) uv.push_back(cornerUV[k]);
            } else {
                for (int k = 0; k < 6; ++k) uv.push_back(0.0);
            }
        }
        if (bvh.valid && fLen - bvh.indexed > 128u) bvh.valid = false;
    }

    bool triangulate(const std::vector<u32>& loop,
                     std::vector<std::array<u32, 3>>& outTris,
                     std::string& outError) const {
        outTris.clear();
        const size_t m = loop.size();
        if (m < 3u) {
            outError = "Boundary needs three vertices";
            return false;
        }
        const size_t o0 = static_cast<size_t>(loop[0]) * 3u;
        const f64 ox = p[o0], oy = p[o0 + 1u], oz = p[o0 + 2u];
        std::vector<f64> lx(m), ly(m), lz(m);
        for (size_t i = 0; i < m; ++i) {
            const size_t v3 = static_cast<size_t>(loop[i]) * 3u;
            lx[i] = p[v3] - ox;
            ly[i] = p[v3 + 1u] - oy;
            lz[i] = p[v3 + 2u] - oz;
        }
        f64 nx = 0.0, ny = 0.0, nz = 0.0;
        for (size_t i = 0; i < m; ++i) {
            const size_t j = (i + 1u) % m;
            nx += ly[i] * lz[j] - lz[i] * ly[j];
            ny += lz[i] * lx[j] - lx[i] * lz[j];
            nz += lx[i] * ly[j] - ly[i] * lx[j];
        }
        const f64 ax0 = std::abs(nx), ax1 = std::abs(ny), ax2 = std::abs(nz);
        const int axis = (ax0 >= ax1 && ax0 >= ax2) ? 0 : ((ax1 >= ax2) ? 1 : 2);
        const std::vector<f64>& lu = (axis == 0) ? ly : ((axis == 1) ? lz : lx);
        const std::vector<f64>& lv = (axis == 0) ? lz : ((axis == 1) ? lx : ly);
        const f64 nComp = (axis == 0) ? nx : ((axis == 1) ? ny : nz);
        const int sign = (nComp > 0.0) ? 1 : ((nComp < 0.0) ? -1 : 0);
        if (sign == 0) {
            outError = "Degenerate boundary";
            return false;
        }
        if (m == 3u) {
            outTris.push_back({loop[0], loop[1], loop[2]});
            return true;
        }

        auto turn = [&](i32 i, i32 j, i32 k) -> int {
            const f64 au = lu[static_cast<size_t>(i)], av = lv[static_cast<size_t>(i)];
            const f64 left = (lu[static_cast<size_t>(j)] - au) * (lv[static_cast<size_t>(k)] - av);
            const f64 right = (lv[static_cast<size_t>(j)] - av) * (lu[static_cast<size_t>(k)] - au);
            const f64 diff = left - right;
            if (std::abs(diff) <= 8.0 * std::numeric_limits<f64>::epsilon() * (std::abs(left) + std::abs(right))) {
                return 0;
            }
            return ((diff > 0.0) ? 1 : -1) * sign;
        };

        const i32 mi = static_cast<i32>(m);
        std::vector<i32> prev(m), next(m), blocker(m, -1);
        std::vector<u8> active(m, 1u);
        std::vector<i8> isConvex(m, 0), isEar(m, 0);
        std::vector<std::vector<i32>> blockedBy(m);
        for (i32 i = 0; i < mi; ++i) {
            prev[static_cast<size_t>(i)] = (i + mi - 1) % mi;
            next[static_cast<size_t>(i)] = (i + 1) % mi;
        }

        std::vector<i32> heap;
        heap.reserve(m * 3u + 4u);
        auto pushEar = [&](i32 v) {
            size_t i = heap.size();
            heap.push_back(v);
            while (i > 0u) {
                const size_t j = (i - 1u) >> 1u;
                if (heap[j] <= v) break;
                heap[i] = heap[j];
                i = j;
            }
            heap[i] = v;
        };
        auto popEar = [&]() -> i32 {
            const i32 top = heap[0];
            const i32 last = heap.back();
            heap.pop_back();
            if (!heap.empty()) {
                size_t i = 0u;
                const size_t n = heap.size();
                while (i * 2u + 1u < n) {
                    size_t j = i * 2u + 1u;
                    if (j + 1u < n && heap[j + 1u] < heap[j]) ++j;
                    if (last <= heap[j]) break;
                    heap[i] = heap[j];
                    i = j;
                }
                heap[i] = last;
            }
            return top;
        };

        auto classify = [&](i32 b) {
            const size_t bs = static_cast<size_t>(b);
            const i32 a = prev[bs], c = next[bs];
            if (turn(a, b, c) <= 0) {
                isConvex[bs] = 0;
                isEar[bs] = 0;
                blocker[bs] = -1;
                return;
            }
            isConvex[bs] = 1;
            const f64 au = lu[static_cast<size_t>(a)], av = lv[static_cast<size_t>(a)];
            const f64 bu = lu[bs], bv = lv[bs];
            const f64 cu = lu[static_cast<size_t>(c)], cv = lv[static_cast<size_t>(c)];
            const f64 minU = std::min({au, bu, cu}), maxU = std::max({au, bu, cu});
            const f64 minV = std::min({av, bv, cv}), maxV = std::max({av, bv, cv});
            const f64 padU = (maxU - minU) * 1e-12 + 1e-15;
            const f64 padV = (maxV - minV) * 1e-12 + 1e-15;
            const f64 loU = minU - padU, hiU = maxU + padU;
            const f64 loV = minV - padV, hiV = maxV + padV;
            for (i32 k = next[static_cast<size_t>(c)]; k != a; k = next[static_cast<size_t>(k)]) {
                const f64 ku = lu[static_cast<size_t>(k)];
                if (ku < loU || ku > hiU) continue;
                const f64 kv = lv[static_cast<size_t>(k)];
                if (kv < loV || kv > hiV) continue;
                if (turn(a, b, k) >= 0 && turn(b, c, k) >= 0 && turn(c, a, k) >= 0) {
                    isEar[bs] = 0;
                    blocker[bs] = k;
                    blockedBy[static_cast<size_t>(k)].push_back(b);
                    return;
                }
            }
            isEar[bs] = 1;
            blocker[bs] = -1;
            pushEar(b);
        };

        for (i32 i = 0; i < mi; ++i) classify(i);
        outTris.reserve(m - 2u);
        size_t rem = m;
        while (rem > 3u) {
            i32 ear = -1;
            while (!heap.empty()) {
                const i32 cand = popEar();
                if (active[static_cast<size_t>(cand)] && isEar[static_cast<size_t>(cand)] == 1) {
                    ear = cand;
                    break;
                }
            }
            if (ear < 0) {
                outError = "Boundary cannot be triangulated";
                return false;
            }
            const size_t es = static_cast<size_t>(ear);
            const i32 a = prev[es], c = next[es];
            outTris.push_back({loop[static_cast<size_t>(a)], loop[es], loop[static_cast<size_t>(c)]});
            active[es] = 0u;
            isEar[es] = 0;
            next[static_cast<size_t>(a)] = c;
            prev[static_cast<size_t>(c)] = a;
            --rem;
            if (rem == 3u) break;
            if (!blockedBy[es].empty()) {
                std::vector<i32> wait = std::move(blockedBy[es]);
                blockedBy[es].clear();
                for (i32 q : wait) {
                    const size_t qs = static_cast<size_t>(q);
                    if (q != a && q != c && active[qs] && isEar[qs] == 0 && blocker[qs] == ear) {
                        classify(q);
                    }
                }
            }
            classify(a);
            classify(c);
        }

        i32 first = 0;
        while (!active[static_cast<size_t>(first)]) ++first;
        const i32 second = next[static_cast<size_t>(first)];
        const i32 third = next[static_cast<size_t>(second)];
        std::array<i32, 3> remIdx{first, second, third};
        if (!(first < second && second < third)) {
            std::sort(remIdx.begin(), remIdx.end());
        }
        outTris.push_back({
            loop[static_cast<size_t>(remIdx[0])],
            loop[static_cast<size_t>(remIdx[1])],
            loop[static_cast<size_t>(remIdx[2])]
        });
        return true;
    }

    BvhTree& ensureBVH() {
        if (bvh.valid) return bvh;
        const u32 n = fLen;
        bvh.indexed = n;
        bvh.boxes.resize(static_cast<size_t>(n) * 6u);
        bvh.order.resize(n);
        f64 rMinX = std::numeric_limits<f64>::infinity(), rMinY = rMinX, rMinZ = rMinX;
        f64 rMaxX = -rMinX, rMaxY = -rMinX, rMaxZ = -rMinX;
        for (u32 f = 0; f < n; ++f) {
            bvh.order[f] = f;
            const size_t f3 = static_cast<size_t>(f) * 3u;
            const size_t a = static_cast<size_t>(ix[f3]) * 3u;
            const size_t b = static_cast<size_t>(ix[f3 + 1u]) * 3u;
            const size_t c = static_cast<size_t>(ix[f3 + 2u]) * 3u;
            const size_t o = static_cast<size_t>(f) * 6u;
            const f64 x0 = std::min({p[a], p[b], p[c]}), x1 = std::max({p[a], p[b], p[c]});
            const f64 y0 = std::min({p[a + 1u], p[b + 1u], p[c + 1u]}), y1 = std::max({p[a + 1u], p[b + 1u], p[c + 1u]});
            const f64 z0 = std::min({p[a + 2u], p[b + 2u], p[c + 2u]}), z1 = std::max({p[a + 2u], p[b + 2u], p[c + 2u]});
            bvh.boxes[o + 0u] = x0; bvh.boxes[o + 1u] = y0; bvh.boxes[o + 2u] = z0;
            bvh.boxes[o + 3u] = x1; bvh.boxes[o + 4u] = y1; bvh.boxes[o + 5u] = z1;
            if (x0 < rMinX) rMinX = x0;
            if (x1 > rMaxX) rMaxX = x1;
            if (y0 < rMinY) rMinY = y0;
            if (y1 > rMaxY) rMaxY = y1;
            if (z0 < rMinZ) rMinZ = z0;
            if (z1 > rMaxZ) rMaxZ = z1;
        }
        bvh.nodes.clear();
        bvh.nodes.push_back({0u, n, rMinX, rMinY, rMinZ, rMaxX, rMaxY, rMaxZ, -1, -1});
        bvh.stack.clear();
        bvh.stack.reserve(128u);
        bvh.valid = true;
        return bvh;
    }

    static bool splitBVHNode(BvhTree& tree, size_t ni) {
        const u32 start = tree.nodes[ni].start;
        const u32 end = tree.nodes[ni].end;
        const auto& boxes = tree.boxes;
        auto& order = tree.order;
        f64 cMinX = std::numeric_limits<f64>::infinity(), cMinY = cMinX, cMinZ = cMinX;
        f64 cMaxX = -cMinX, cMaxY = -cMinX, cMaxZ = -cMinX;
        for (u32 i = start; i < end; ++i) {
            const size_t o = static_cast<size_t>(order[i]) * 6u;
            const f64 cx = boxes[o] + boxes[o + 3u];
            const f64 cy = boxes[o + 1u] + boxes[o + 4u];
            const f64 cz = boxes[o + 2u] + boxes[o + 5u];
            if (cx < cMinX) cMinX = cx;
            if (cx > cMaxX) cMaxX = cx;
            if (cy < cMinY) cMinY = cy;
            if (cy > cMaxY) cMaxY = cy;
            if (cz < cMinZ) cMinZ = cz;
            if (cz > cMaxZ) cMaxZ = cz;
        }
        const f64 sx = cMaxX - cMinX, sy = cMaxY - cMinY, sz = cMaxZ - cMinZ;
        const size_t ax = (sx >= sy && sx >= sz) ? 0u : ((sy >= sz) ? 1u : 2u);
        const f64 span = (ax == 0u) ? sx : ((ax == 1u) ? sy : sz);
        if (!(span > 0.0)) {
            tree.nodes[ni].left = -2;
            return false;
        }
        const f64 mid = (ax == 0u) ? ((cMinX + cMaxX) * 0.5)
                      : ((ax == 1u) ? ((cMinY + cMaxY) * 0.5) : ((cMinZ + cMaxZ) * 0.5));
        i64 l = static_cast<i64>(start), r = static_cast<i64>(end) - 1;
        while (l <= r) {
            const size_t fl = static_cast<size_t>(order[static_cast<size_t>(l)]) * 6u + ax;
            if (boxes[fl] + boxes[fl + 3u] < mid) {
                ++l;
            } else {
                std::swap(order[static_cast<size_t>(l)], order[static_cast<size_t>(r)]);
                --r;
            }
        }
        const u32 split = static_cast<u32>(l);
        if (split == start || split == end) {
            tree.nodes[ni].left = -2;
            return false;
        }
        auto mk = [&](u32 s, u32 e) -> BvhNode {
            f64 x0 = std::numeric_limits<f64>::infinity(), y0 = x0, z0 = x0;
            f64 x1 = -x0, y1 = -x0, z1 = -x0;
            for (u32 i = s; i < e; ++i) {
                const size_t o = static_cast<size_t>(order[i]) * 6u;
                if (boxes[o] < x0) x0 = boxes[o];
                if (boxes[o + 3u] > x1) x1 = boxes[o + 3u];
                if (boxes[o + 1u] < y0) y0 = boxes[o + 1u];
                if (boxes[o + 4u] > y1) y1 = boxes[o + 4u];
                if (boxes[o + 2u] < z0) z0 = boxes[o + 2u];
                if (boxes[o + 5u] > z1) z1 = boxes[o + 5u];
            }
            return {s, e, x0, y0, z0, x1, y1, z1, -1, -1};
        };
        const i32 li = static_cast<i32>(tree.nodes.size());
        tree.nodes.push_back(mk(start, split));
        tree.nodes.push_back(mk(split, end));
        tree.nodes[ni].left = li;
        tree.nodes[ni].right = li + 1;
        return true;
    }

    bool fits(const std::array<Vec3d, 3>& face, const std::array<Vec3d, 3>* other = nullptr) {
        const Vec3d& f0 = face[0];
        const Vec3d& f1 = face[1];
        const Vec3d& f2 = face[2];
        const f64 e1x = f1.x - f0.x, e1y = f1.y - f0.y, e1z = f1.z - f0.z;
        const f64 e2x = f2.x - f0.x, e2y = f2.y - f0.y, e2z = f2.z - f0.z;
        const f64 nx = e1y * e2z - e1z * e2y;
        const f64 ny = e1z * e2x - e1x * e2z;
        const f64 nz = e1x * e2y - e1y * e2x;
        const f64 magnitude = std::hypot(nx, ny, nz);
        if (!(magnitude > 0.0)) return false;

        const f64 ax0 = std::abs(nx), ax1 = std::abs(ny), ax2 = std::abs(nz);
        const int axis = (ax0 >= ax1 && ax0 >= ax2) ? 0 : ((ax1 >= ax2) ? 1 : 2);
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        const f64 min0 = std::min({f0.x, f1.x, f2.x}), max0 = std::max({f0.x, f1.x, f2.x});
        const f64 min1 = std::min({f0.y, f1.y, f2.y}), max1 = std::max({f0.y, f1.y, f2.y});
        const f64 min2 = std::min({f0.z, f1.z, f2.z}), max2 = std::max({f0.z, f1.z, f2.z});
        const f64 copScale = 64.0 * std::numeric_limits<f64>::epsilon() * magnitude;

        auto comp = [](const Vec3d& pt, int c) -> f64 {
            return (c == 0) ? pt.x : ((c == 1) ? pt.y : pt.z);
        };
        auto side = [&](const Vec3d& a, const Vec3d& b, const Vec3d& c) -> int {
            const f64 left = (comp(b, u) - comp(a, u)) * (comp(c, v) - comp(a, v));
            const f64 right = (comp(b, v) - comp(a, v)) * (comp(c, u) - comp(a, u));
            const f64 diff = left - right;
            if (std::abs(diff) <= 32.0 * std::numeric_limits<f64>::epsilon() * (std::abs(left) + std::abs(right))) {
                return 0;
            }
            return (diff > 0.0) ? 1 : -1;
        };
        auto separated = [&](const std::array<Vec3d, 3>& tri, const std::array<Vec3d, 3>& against) -> bool {
            const int sign = side(tri[0], tri[1], tri[2]);
            if (sign == 0) return true;
            for (int k = 0; k < 3; ++k) {
                const Vec3d& pk = tri[static_cast<size_t>(k)];
                const Vec3d& pn = tri[static_cast<size_t>((k + 1) % 3)];
                if (side(pk, pn, against[0]) * sign <= 0 &&
                    side(pk, pn, against[1]) * sign <= 0 &&
                    side(pk, pn, against[2]) * sign <= 0) {
                    return true;
                }
            }
            return false;
        };
        auto overlapsPts = [&](const Vec3d& q0, const Vec3d& q1, const Vec3d& q2) -> bool {
            const Vec3d qs[3] = {q0, q1, q2};
            for (int k = 0; k < 3; ++k) {
                const f64 dx = qs[k].x - f0.x, dy = qs[k].y - f0.y, dz = qs[k].z - f0.z;
                if (std::abs(dx * nx + dy * ny + dz * nz) > copScale * std::hypot(dx, dy, dz)) return false;
            }
            const std::array<Vec3d, 3> test{q0, q1, q2};
            return !separated(face, test) && !separated(test, face);
        };
        auto overlapsFace = [&](size_t i3) -> bool {
            const size_t a = static_cast<size_t>(ix[i3]) * 3u;
            const size_t b = static_cast<size_t>(ix[i3 + 1u]) * 3u;
            const size_t c = static_cast<size_t>(ix[i3 + 2u]) * 3u;
            const f64 d0x = p[a] - f0.x, d0y = p[a + 1u] - f0.y, d0z = p[a + 2u] - f0.z;
            if (std::abs(d0x * nx + d0y * ny + d0z * nz) > copScale * std::hypot(d0x, d0y, d0z)) return false;
            const f64 d1x = p[b] - f0.x, d1y = p[b + 1u] - f0.y, d1z = p[b + 2u] - f0.z;
            if (std::abs(d1x * nx + d1y * ny + d1z * nz) > copScale * std::hypot(d1x, d1y, d1z)) return false;
            const f64 d2x = p[c] - f0.x, d2y = p[c + 1u] - f0.y, d2z = p[c + 2u] - f0.z;
            if (std::abs(d2x * nx + d2y * ny + d2z * nz) > copScale * std::hypot(d2x, d2y, d2z)) return false;
            const std::array<Vec3d, 3> test{{
                {p[a], p[a + 1u], p[a + 2u]},
                {p[b], p[b + 1u], p[b + 2u]},
                {p[c], p[c + 1u], p[c + 2u]}
            }};
            return !separated(face, test) && !separated(test, face);
        };

        if (other && overlapsPts((*other)[0], (*other)[1], (*other)[2])) return false;
        if (fLen < 48u) {
            for (u32 f = 0; f < fLen; ++f) {
                const size_t i3 = static_cast<size_t>(f) * 3u;
                const size_t a = static_cast<size_t>(ix[i3]) * 3u;
                const size_t b = static_cast<size_t>(ix[i3 + 1u]) * 3u;
                const size_t c = static_cast<size_t>(ix[i3 + 2u]) * 3u;
                if (std::max({p[a], p[b], p[c]}) >= min0 && std::min({p[a], p[b], p[c]}) <= max0 &&
                    std::max({p[a + 1u], p[b + 1u], p[c + 1u]}) >= min1 && std::min({p[a + 1u], p[b + 1u], p[c + 1u]}) <= max1 &&
                    std::max({p[a + 2u], p[b + 2u], p[c + 2u]}) >= min2 && std::min({p[a + 2u], p[b + 2u], p[c + 2u]}) <= max2 &&
                    overlapsFace(i3)) {
                    return false;
                }
            }
            return true;
        }

        BvhTree& tree = ensureBVH();
        tree.stack.clear();
        tree.stack.push_back(0);
        while (!tree.stack.empty()) {
            const size_t ni = static_cast<size_t>(tree.stack.back());
            tree.stack.pop_back();
            if (tree.nodes[ni].maxX < min0 || tree.nodes[ni].minX > max0 ||
                tree.nodes[ni].maxY < min1 || tree.nodes[ni].minY > max1 ||
                tree.nodes[ni].maxZ < min2 || tree.nodes[ni].minZ > max2) {
                continue;
            }
            if (tree.nodes[ni].left == -1 && (tree.nodes[ni].end - tree.nodes[ni].start) > 24u) {
                splitBVHNode(tree, ni);
            }
            if (tree.nodes[ni].left >= 0) {
                tree.stack.push_back(tree.nodes[ni].right);
                tree.stack.push_back(tree.nodes[ni].left);
            } else {
                const u32 s = tree.nodes[ni].start, e = tree.nodes[ni].end;
                for (u32 i = s; i < e; ++i) {
                    const u32 f = tree.order[i];
                    const size_t o = static_cast<size_t>(f) * 6u;
                    if (tree.boxes[o + 3u] >= min0 && tree.boxes[o] <= max0 &&
                        tree.boxes[o + 4u] >= min1 && tree.boxes[o + 1u] <= max1 &&
                        tree.boxes[o + 5u] >= min2 && tree.boxes[o + 2u] <= max2 &&
                        overlapsFace(static_cast<size_t>(f) * 3u)) {
                        return false;
                    }
                }
            }
        }
        for (u32 f = tree.indexed; f < fLen; ++f) {
            const size_t i3 = static_cast<size_t>(f) * 3u;
            const size_t a = static_cast<size_t>(ix[i3]) * 3u;
            const size_t b = static_cast<size_t>(ix[i3 + 1u]) * 3u;
            const size_t c = static_cast<size_t>(ix[i3 + 2u]) * 3u;
            if (std::max({p[a], p[b], p[c]}) >= min0 && std::min({p[a], p[b], p[c]}) <= max0 &&
                std::max({p[a + 1u], p[b + 1u], p[c + 1u]}) >= min1 && std::min({p[a + 1u], p[b + 1u], p[c + 1u]}) <= max1 &&
                std::max({p[a + 2u], p[b + 2u], p[c + 2u]}) >= min2 && std::min({p[a + 2u], p[b + 2u], p[c + 2u]}) <= max2 &&
                overlapsFace(i3)) {
                return false;
            }
        }
        return true;
    }

    bool holeCap(const PolyEdgeTable& edges,
                 const std::vector<u32>& loopIn,
                 std::vector<std::array<u32, 3>>& outCap,
                 std::string& outError) {
        std::vector<u32> loop = loopIn;
        const PolyEdgeEntry* first = edges.get(packEdgeU64(loop[0], loop[1]));
        if (first && first->a == loop[0]) {
            std::reverse(loop.begin(), loop.end());
        }
        if (!triangulate(loop, outCap, outError)) return false;
        for (const auto& tri : outCap) {
            if (!fits({point(tri[0]), point(tri[1]), point(tri[2])}, nullptr)) {
                outError = "Boundary is already covered";
                return false;
            }
        }
        return true;
    }

    void finalize(PolyEditOutput& out) {
        out.vertexCount = vLen;
        out.triCount = fLen;
        out.vertices.resize(static_cast<size_t>(vLen) * 3u);
        for (size_t i = 0; i < out.vertices.size(); ++i) {
            out.vertices[i] = static_cast<f32>(p[i]);
        }
        out.indices.assign(ix.begin(), ix.begin() + static_cast<size_t>(fLen) * 3u);
        out.sourceFaces.assign(sources.begin(), sources.begin() + fLen);
        if (hasUV) {
            out.uv.resize(static_cast<size_t>(fLen) * 6u);
            for (size_t i = 0; i < out.uv.size(); ++i) {
                out.uv[i] = static_cast<f32>(uv[i]);
            }
        } else {
            out.uv.clear();
        }
    }
};

} // namespace

bool softSelectionWeights(const f32* posPtr, u32 vertCount,
                          const u32* idxPtr, u32 idxCount,
                          const u32* seedsPtr, u32 seedCount,
                          f64 radius, const f64* mat16Ptr,
                          std::vector<f32>& outWeights,
                          std::string& outError) {
    if (!std::isfinite(radius) || !(radius > 0.0) || seedCount == 0u || vertCount == 0u) {
        outError = "Soft Selection needs a positive radius and selected vertices";
        return false;
    }
    for (u32 i = 0; i < seedCount; ++i) {
        if (seedsPtr[i] >= vertCount) {
            outError = "Soft Selection needs a positive radius and selected vertices";
            return false;
        }
    }
    const u32 triCount = idxCount / 3u;
    for (u32 i = 0; i < triCount * 3u; ++i) {
        if (idxPtr[i] >= vertCount) {
            outError = "Soft Selection mesh index out of bounds";
            return false;
        }
    }

    const PolygonGraph graph(vertCount, [&](auto emit) {
        for (size_t i = 0; i < triCount * 3u; i += 3u) {
            const u32 a = idxPtr[i], b = idxPtr[i + 1u], c = idxPtr[i + 2u];
            emit(a, b); emit(b, c); emit(c, a);
        }
    }, true);
    geodesicWeights(graph, [&](u32 id) {
        const auto* p = posPtr + static_cast<size_t>(id) * 3u;
        return Vec3d{p[0], p[1], p[2]};
    }, {seedsPtr, seedCount}, radius, mat16Ptr, outWeights);
    return true;
}

bool deleteComponents(const f32* posPtr, u32 vertCount,
                      const u32* idxPtr, u32 idxCount,
                      const f32* uvPtr, u32 uvFloatCount,
                      u32 mode, const u32* removeIdsPtr, u32 removeCount,
                      PolyEditOutput& out,
                      std::string& outError) {
    out = {};
    const u32 triCount = idxCount / 3u;
    const bool hasUv = (uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u);

    for (u32 i = 0; i < idxCount; ++i) {
        if (idxPtr[i] >= vertCount) {
            outError = "Mesh delete index out of bounds";
            return false;
        }
    }
    const EditMode editMode = mode == 2u ? EditMode::Polygon : mode == 1u ? EditMode::Edge : EditMode::Vertex;
    std::vector<EdgeKey> edges;
    if (editMode == EditMode::Edge) {
        edges.reserve(removeCount);
        for (u32 i = 0; i < removeCount; ++i)
            edges.push_back({removeIdsPtr[i * 2u], removeIdsPtr[i * 2u + 1u]});
    }
    const auto removed = componentRemovalMask({idxPtr, idxCount}, nullptr, vertCount, editMode,
                                              {removeIdsPtr, removeCount}, edges);
    const u32 keepCount = triCount - static_cast<u32>(std::count(removed.begin(), removed.end(), u8{1}));
    out.sourceFaces.resize(keepCount);
    if (keepCount == triCount) {
        for (u32 f = 0; f < triCount; ++f) out.sourceFaces[f] = static_cast<i32>(f);
        out.vertexCount = vertCount;
        out.triCount = triCount;
        out.unchanged = true;
        return true;
    }

    std::vector<u8> used(vertCount);
    for (size_t f = 0; f < triCount; ++f)
        if (!removed[f]) for (size_t j = 0; j < 3; ++j) used[idxPtr[f * 3 + j]] = 1;
    std::vector<u32> remap(vertCount, 0u);
    u32 newVertCount = 0u;
    for (u32 i = 0; i < vertCount; ++i) {
        if (used[i]) remap[i] = newVertCount++;
    }
    out.vertices.resize(static_cast<size_t>(newVertCount) * 3u);
    out.indices.resize(static_cast<size_t>(keepCount) * 3u);
    if (hasUv) out.uv.resize(static_cast<size_t>(keepCount) * 6u);

    for (u32 i = 0; i < vertCount; ++i) {
        if (used[i]) {
            const size_t dst = static_cast<size_t>(remap[i]) * 3u;
            const size_t src = static_cast<size_t>(i) * 3u;
            out.vertices[dst]     = posPtr[src];
            out.vertices[dst + 1] = posPtr[src + 1];
            out.vertices[dst + 2] = posPtr[src + 2];
        }
    }
    u32 j = 0u;
    for (u32 f = 0; f < triCount; ++f) {
        if (!removed[f]) {
            out.sourceFaces[j] = static_cast<i32>(f);
            out.indices[j * 3u + 0u] = remap[idxPtr[f * 3u + 0u]];
            out.indices[j * 3u + 1u] = remap[idxPtr[f * 3u + 1u]];
            out.indices[j * 3u + 2u] = remap[idxPtr[f * 3u + 2u]];
            if (hasUv) {
                std::memcpy(&out.uv[static_cast<size_t>(j) * 6u], &uvPtr[static_cast<size_t>(f) * 6u], 6u * sizeof(f32));
            }
            ++j;
        }
    }
    out.vertexCount = newVertCount;
    out.triCount = keepCount;
    return true;
}

bool availability(const f32* posPtr, u32 vertCount,
                  const u32* idxPtr, u32 idxCount,
                  bool& outCloseHole, bool& outBridge,
                  std::string& outError) {
    (void)posPtr;
    const u32 fLen = idxCount / 3u;
    for (u32 i = 0; i < fLen * 3u; ++i) {
        if (idxPtr[i] >= vertCount) {
            outError = "Polygon mesh index out of bounds";
            return false;
        }
    }
    PolyEdgeTable edges;
    edges.build(idxPtr, fLen);
    const std::vector<PolyEdgeEntry> boundary = edges.boundaryEdges();
    const std::vector<std::vector<u32>> loops = buildBoundaryLoops(boundary);
    outCloseHole = !loops.empty();
    outBridge = boundary.size() >= 2u;
    return true;
}

bool findSimpleBoundaryLoopUnvalidated(const f32* posPtr, u32 vertCount,
                                       const u32* idxPtr, u32 idxCount,
                                       EdgeKey boundaryEdge,
                                       std::vector<u32>& outLoop) {
    (void)posPtr;
    outLoop.clear();
    const u32 fLen = idxCount / 3u;
    for (u32 i = 0; i < fLen * 3u; ++i) {
        if (idxPtr[i] >= vertCount) return false;
    }
    PolyEdgeTable edges;
    edges.build(idxPtr, fLen);
    const std::vector<PolyEdgeEntry> boundary = edges.boundaryEdges();
    const std::vector<std::vector<u32>> loops = buildBoundaryLoops(boundary);
    const std::vector<u32>* ids = findBoundaryAt(loops, 1u, boundaryEdge.a, boundaryEdge.b);
    if (!ids) return false;
    outLoop = *ids;
    return true;
}

bool loopOrBoundary(const f32* posPtr, u32 vertCount,
                    const u32* idxPtr, u32 idxCount,
                    bool isLoop, u32 targetKind, u32 targetA, u32 targetB,
                    LoopOrBoundaryOutput& out,
                    std::string& outError) {
    out = {};
    PolyWorkspace ws;
    if (!ws.initReadOnly(posPtr, vertCount, idxPtr, idxCount, outError)) return false;
    PolyEdgeTable edges;
    edges.build(ws.ix.data(), ws.fLen);

    if (!isLoop) {
        const std::vector<PolyEdgeEntry> boundary = edges.boundaryEdges();
        const std::vector<std::vector<u32>> loops = buildBoundaryLoops(boundary);
        const std::vector<u32>* ids = findBoundaryAt(loops, targetKind, targetA, targetB);
        if (ids) {
            std::vector<std::array<u32, 3>> cap;
            std::string capErr;
            if (ws.holeCap(edges, *ids, cap, capErr)) {
                out.vertices = *ids;
                out.found = true;
                out.closed = true;
            }
        }
        return true;
    }

    if (targetKind != 1u) {
        outError = "Choose a mesh edge";
        return false;
    }
    const PolyEdgeEntry* seed = edges.get(packEdgeU64(targetA, targetB));
    if (!seed) {
        outError = "Choose a mesh edge";
        return false;
    }

    const PolygonGraph graph(ws.vLen, logicalEdges(edges.entries));
    auto [ids, closed] = walkEdgeLoop(graph, {seed->a, seed->b}, [&](u32 i) { return ws.point(i); });
    out.vertices = std::move(ids);
    out.found = true;
    out.closed = closed;
    return true;
}

bool addPoint(const f32* posPtr, u32 vertCount,
              const u32* idxPtr, u32 idxCount,
              const f32* uvPtr, u32 uvFloatCount,
              bool isEdge, u32 targetA, u32 targetB,
              f64 param0, f64 param1, f64 param2,
              PolyEditOutput& out,
              std::string& outError) {
    out = {};
    PolyWorkspace ws;
    if (!ws.initEditable(posPtr, vertCount, idxPtr, idxCount, uvPtr, uvFloatCount, outError)) return false;

    const u64 targetEdge = isEdge ? packEdgeU64(targetA, targetB) : kInvalidEdgeU64;
    i64 edgeA = -1, edgeB = -1;
    u32 newV = 0u;

    if (isEdge) {
        if (targetEdge != kInvalidEdgeU64) {
            for (u32 f = 0; f < ws.fLen; ++f) {
                const u32 a0 = ws.ix[f * 3u], a1 = ws.ix[f * 3u + 1u], a2 = ws.ix[f * 3u + 2u];
                if (packEdgeU64(a0, a1) == targetEdge) { edgeA = a0; edgeB = a1; break; }
                if (packEdgeU64(a1, a2) == targetEdge) { edgeA = a1; edgeB = a2; break; }
                if (packEdgeU64(a2, a0) == targetEdge) { edgeA = a2; edgeB = a0; break; }
            }
        }
        if (edgeA < 0) {
            outError = "Unknown mesh edge";
            return false;
        }
        const f64 t = param0;
        if (!(t > 0.0 && t < 1.0)) {
            outError = "Edge point must lie strictly inside the edge";
            return false;
        }
        const size_t lo = static_cast<size_t>((edgeA < edgeB) ? edgeA : edgeB) * 3u;
        const size_t hi = static_cast<size_t>((edgeA < edgeB) ? edgeB : edgeA) * 3u;
        newV = ws.addCoord(
            ws.p[lo]     + (ws.p[hi]     - ws.p[lo])     * t,
            ws.p[lo + 1] + (ws.p[hi + 1] - ws.p[lo + 1]) * t,
            ws.p[lo + 2] + (ws.p[hi + 2] - ws.p[lo + 2]) * t
        );
    } else {
        if (targetA >= ws.fLen) {
            outError = "Choose a triangle";
            return false;
        }
        const f64 w[3] = {param0, param1, param2};
        if (!std::isfinite(w[0]) || !std::isfinite(w[1]) || !std::isfinite(w[2]) ||
            !(w[0] > 0.0 && w[1] > 0.0 && w[2] > 0.0) ||
            std::abs(w[0] + w[1] + w[2] - 1.0) > 1e-8) {
            outError = "Point must lie inside the triangle";
            return false;
        }
        const size_t f3 = static_cast<size_t>(targetA) * 3u;
        const size_t i0 = static_cast<size_t>(ws.ix[f3]) * 3u;
        const size_t i1 = static_cast<size_t>(ws.ix[f3 + 1u]) * 3u;
        const size_t i2 = static_cast<size_t>(ws.ix[f3 + 2u]) * 3u;
        newV = ws.addCoord(
            w[0] * ws.p[i0]     + w[1] * ws.p[i1]     + w[2] * ws.p[i2],
            w[0] * ws.p[i0 + 1] + w[1] * ws.p[i1 + 1] + w[2] * ws.p[i2 + 1],
            w[0] * ws.p[i0 + 2] + w[1] * ws.p[i1 + 2] + w[2] * ws.p[i2 + 2]
        );
    }

    const u32 oldFLen = ws.fLen;
    const std::vector<u32> before = std::move(ws.ix);
    const std::vector<i32> oldSources = std::move(ws.sources);
    const std::vector<f64> oldUV = std::move(ws.uv);
    ws.ix.clear();
    ws.ix.reserve(static_cast<size_t>(oldFLen + 4u) * 3u);
    ws.sources.clear();
    ws.sources.reserve(oldFLen + 4u);
    if (ws.hasUV) {
        ws.uv.clear();
        ws.uv.reserve(static_cast<size_t>(oldFLen + 4u) * 6u);
    }
    ws.fLen = 0u;

    const f64 dt = param0;
    for (u32 f = 0; f < oldFLen; ++f) {
        const size_t f3 = static_cast<size_t>(f) * 3u;
        const u32 t0 = before[f3], t1 = before[f3 + 1u], t2 = before[f3 + 2u];
        const i32 source = oldSources[f];
        const size_t f6 = static_cast<size_t>(f) * 6u;
        int k = -1;
        if (edgeA >= 0) {
            if (packEdgeU64(t0, t1) == targetEdge) k = 0;
            else if (packEdgeU64(t1, t2) == targetEdge) k = 1;
            else if (packEdgeU64(t2, t0) == targetEdge) k = 2;
        }
        if (k >= 0) {
            const u32 tri[3] = {t0, t1, t2};
            const u32 a = tri[k], b = tri[(k + 1) % 3], c = tri[(k + 2) % 3];
            const f64 t = (a < b) ? dt : (1.0 - dt);
            if (ws.hasUV) {
                const size_t k2 = static_cast<size_t>(k) * 2u;
                const size_t n2 = static_cast<size_t>((k + 1) % 3) * 2u;
                const size_t c2 = static_cast<size_t>((k + 2) % 3) * 2u;
                const f64 uu = oldUV[f6 + k2] * (1.0 - t) + oldUV[f6 + n2] * t;
                const f64 vv = oldUV[f6 + k2 + 1u] * (1.0 - t) + oldUV[f6 + n2 + 1u] * t;
                const f64 uv0[6] = {oldUV[f6 + k2], oldUV[f6 + k2 + 1u], uu, vv, oldUV[f6 + c2], oldUV[f6 + c2 + 1u]};
                const f64 uv1[6] = {uu, vv, oldUV[f6 + n2], oldUV[f6 + n2 + 1u], oldUV[f6 + c2], oldUV[f6 + c2 + 1u]};
                ws.append({a, newV, c}, source, uv0);
                ws.append({newV, b, c}, source, uv1);
            } else {
                ws.append({a, newV, c}, source, nullptr);
                ws.append({newV, b, c}, source, nullptr);
            }
        } else if (edgeA < 0 && f == targetA) {
            const u32 tri[3] = {t0, t1, t2};
            const f64 w[3] = {param0, param1, param2};
            if (ws.hasUV) {
                const f64 uu = w[0] * oldUV[f6] + w[1] * oldUV[f6 + 2u] + w[2] * oldUV[f6 + 4u];
                const f64 vv = w[0] * oldUV[f6 + 1u] + w[1] * oldUV[f6 + 3u] + w[2] * oldUV[f6 + 5u];
                for (int i = 0; i < 3; ++i) {
                    const int j = (i + 1) % 3;
                    const f64 cUV[6] = {
                        oldUV[f6 + static_cast<size_t>(i) * 2u],
                        oldUV[f6 + static_cast<size_t>(i) * 2u + 1u],
                        oldUV[f6 + static_cast<size_t>(j) * 2u],
                        oldUV[f6 + static_cast<size_t>(j) * 2u + 1u],
                        uu, vv
                    };
                    ws.append({tri[i], tri[j], newV}, source, cUV);
                }
            } else {
                ws.append({t0, t1, newV}, source, nullptr);
                ws.append({t1, t2, newV}, source, nullptr);
                ws.append({t2, t0, newV}, source, nullptr);
            }
        } else {
            ws.append({t0, t1, t2}, source, ws.hasUV ? &oldUV[f6] : nullptr);
        }
    }

    ws.finalize(out);
    out.hasCreatedVertex = true;
    out.createdVertex = static_cast<i32>(newV);
    return true;
}

bool closeHole(const f32* posPtr, u32 vertCount,
               const u32* idxPtr, u32 idxCount,
               const f32* uvPtr, u32 uvFloatCount,
               u32 flags, u32 targetA, u32 targetB,
               const u32* selEdgesPtr, u32 selEdgePairCount,
               const u32* selVertsPtr, u32 selVertCount,
               const u32* selFacesPtr, u32 selFaceCount,
               PolyEditOutput& out,
               std::string& outError) {
    out = {};
    PolyWorkspace ws;
    if (!ws.initEditable(posPtr, vertCount, idxPtr, idxCount, uvPtr, uvFloatCount, outError)) return false;

    PolyEdgeTable edges;
    edges.build(ws.ix.data(), ws.fLen);
    const std::vector<PolyEdgeEntry> allBoundary = edges.boundaryEdges();
    const std::vector<std::vector<u32>> loops = buildBoundaryLoops(allBoundary);

    const bool interactive    = (flags & 1u) != 0u;
    const bool hasEdge        = (flags & 2u) != 0u;
    const bool hasInvalidEdge = (flags & 4u) != 0u;
    const bool hasVertex      = (flags & 8u) != 0u;

    std::vector<const std::vector<u32>*> targets;
    if (hasEdge || hasInvalidEdge || hasVertex) {
        const u32 targetKind = hasInvalidEdge ? 3u : (hasEdge ? 1u : 2u);
        if (const auto* one = findBoundaryAt(loops, targetKind, targetA, targetB)) {
            targets.push_back(one);
        }
    } else if (selEdgePairCount > 0u && selEdgesPtr != nullptr) {
        FlatEdgeSet set;
        set.init(selEdgePairCount);
        for (u32 i = 0; i < selEdgePairCount; ++i) {
            const u64 k = packEdgeU64(selEdgesPtr[i * 2u], selEdgesPtr[i * 2u + 1u]);
            if (k != kInvalidEdgeU64) set.insert(k);
        }
        for (const auto& ids : loops) {
            for (size_t i = 0; i < ids.size(); ++i) {
                if (set.contains(packEdgeU64(ids[i], ids[(i + 1u) % ids.size()]))) {
                    targets.push_back(&ids);
                    break;
                }
            }
        }
    } else if (selVertCount > 0u && selVertsPtr != nullptr) {
        std::unordered_set<u32> set(selVertsPtr, selVertsPtr + selVertCount);
        for (const auto& ids : loops) {
            for (u32 v : ids) {
                if (set.contains(v)) {
                    targets.push_back(&ids);
                    break;
                }
            }
        }
    } else if (selFaceCount > 0u && selFacesPtr != nullptr) {
        std::unordered_set<i32> set;
        set.reserve(selFaceCount);
        for (u32 i = 0; i < selFaceCount; ++i) set.insert(static_cast<i32>(selFacesPtr[i]));
        for (const auto& ids : loops) {
            for (size_t i = 0; i < ids.size(); ++i) {
                const PolyEdgeEntry* e = edges.get(packEdgeU64(ids[i], ids[(i + 1u) % ids.size()]));
                if (e && set.contains(e->f0)) {
                    targets.push_back(&ids);
                    break;
                }
            }
        }
    } else if (loops.size() == 1u) {
        targets.push_back(&loops[0]);
    }

    std::unordered_set<i32> preferredFaces;
    const bool hasPreferredFaces = (selFaceCount > 0u && selFacesPtr != nullptr);
    if (hasPreferredFaces) {
        preferredFaces.reserve(selFaceCount);
        for (u32 i = 0; i < selFaceCount; ++i) preferredFaces.insert(static_cast<i32>(selFacesPtr[i]));
    }

    const u64 defaultEdgeKey = (hasEdge && !hasInvalidEdge) ? packEdgeU64(targetA, targetB) : kInvalidEdgeU64;
    bool closedAny = false;

    for (const std::vector<u32>* loopPtr : targets) {
        const std::vector<u32>& loop = *loopPtr;
        std::vector<std::array<u32, 3>> cap;
        std::string capErr;
        if (!ws.holeCap(edges, loop, cap, capErr)) {
            if (interactive) continue;
            outError = std::move(capErr);
            return false;
        }
        std::unordered_map<u64, i32> edgeFace;
        edgeFace.reserve(loop.size() * 2u);
        std::unordered_map<u32, std::array<f64, 2>> vertUV;
        if (ws.hasUV) vertUV.reserve(loop.size() * 2u);

        i32 defaultSource = -1;
        if (defaultEdgeKey != kInvalidEdgeU64) {
            if (const PolyEdgeEntry* de = edges.get(defaultEdgeKey)) defaultSource = de->f0;
        }
        for (size_t i = 0; i < loop.size(); ++i) {
            const u32 u = loop[i], v = loop[(i + 1u) % loop.size()];
            const u64 id = packEdgeU64(u, v);
            const PolyEdgeEntry* e = edges.get(id);
            const i32 f = e ? e->f0 : -1;
            if (f >= 0) {
                edgeFace[id] = f;
                if (defaultSource < 0 || (hasPreferredFaces && preferredFaces.contains(f) && !preferredFaces.contains(defaultSource))) {
                    defaultSource = f;
                }
            }
            if (ws.hasUV && f >= 0) {
                const size_t f3 = static_cast<size_t>(f) * 3u;
                const size_t f6 = static_cast<size_t>(f) * 6u;
                for (size_t k = 0; k < 3u; ++k) {
                    const u32 vv = ws.ix[f3 + k];
                    if (!vertUV.contains(vv)) {
                        vertUV.emplace(vv, std::array<f64, 2>{ws.uv[f6 + k * 2u], ws.uv[f6 + k * 2u + 1u]});
                    }
                }
            }
        }

        for (const auto& tri : cap) {
            i32 src = defaultSource;
            for (int k = 0; k < 3; ++k) {
                const auto it = edgeFace.find(packEdgeU64(tri[k], tri[(k + 1) % 3]));
                if (it != edgeFace.end()) {
                    const i32 f = it->second;
                    if (!hasPreferredFaces || preferredFaces.contains(f) || src < 0) src = f;
                    if (hasPreferredFaces && preferredFaces.contains(f)) break;
                }
            }
            if (ws.hasUV) {
                f64 cUV[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
                for (int k = 0; k < 3; ++k) {
                    const auto it = vertUV.find(tri[k]);
                    if (it != vertUV.end()) {
                        cUV[k * 2]     = it->second[0];
                        cUV[k * 2 + 1] = it->second[1];
                    }
                }
                ws.append(tri, src, cUV);
            } else {
                ws.append(tri, src, nullptr);
            }
        }
        closedAny = true;
    }

    if (!closedAny) {
        if (interactive) {
            out.vertexCount = ws.vLen;
            out.triCount = ws.fLen;
            out.interactiveNoOp = true;
            return true;
        }
        outError = "Choose one closed boundary";
        return false;
    }

    ws.finalize(out);
    return true;
}

bool bridge(const f32* posPtr, u32 vertCount,
            const u32* idxPtr, u32 idxCount,
            const f32* uvPtr, u32 uvFloatCount,
            const u32* edgesPtr, u32 edgePairCount, bool hasExplicitEdges,
            PolyEditOutput& out,
            std::string& outError) {
    out = {};
    PolyWorkspace ws;
    if (!ws.initEditable(posPtr, vertCount, idxPtr, idxCount, uvPtr, uvFloatCount, outError)) return false;

    PolyEdgeTable edges;
    edges.build(ws.ix.data(), ws.fLen);

    std::vector<PolyEdgeEntry> chosen;
    if (hasExplicitEdges && edgePairCount > 0u) {
        chosen.reserve(edgePairCount);
        for (u32 i = 0; i < edgePairCount; ++i) {
            const PolyEdgeEntry* e = edges.get(packEdgeU64(edgesPtr[i * 2u], edgesPtr[i * 2u + 1u]));
            if (!e || e->count != 1u) {
                outError = "Choose boundary edges";
                return false;
            }
            chosen.push_back(*e);
        }
    } else {
        chosen = edges.boundaryEdges();
    }

    if (chosen.size() == 2u) {
        const PolyEdgeEntry& a = chosen[0];
        const PolyEdgeEntry& b = chosen[1];
        if (packEdgeU64(a.a, a.b) == packEdgeU64(b.a, b.b) || a.count != 1u || b.count != 1u) {
            outError = "Choose two different boundary edges";
            return false;
        }
        auto dirKey = [](u32 u, u32 v) -> u64 { return (static_cast<u64>(u) << 32) | static_cast<u64>(v); };
        auto tryRing = [&](const std::array<u32, 4>& ring, bool strictWinding,
                           std::vector<std::array<u32, 3>>& outTris) -> bool {
            static constexpr int kLayouts[2][2][3] = {
                {{0, 1, 2}, {0, 2, 3}},
                {{0, 1, 3}, {1, 2, 3}}
            };
            for (int li = 0; li < 2; ++li) {
                std::vector<std::array<u32, 3>> tris;
                std::unordered_set<u64> directed;
                for (int ti = 0; ti < 2; ++ti) {
                    const u32 v0 = ring[kLayouts[li][ti][0]];
                    const u32 v1 = ring[kLayouts[li][ti][1]];
                    const u32 v2 = ring[kLayouts[li][ti][2]];
                    if (v0 == v1 || v1 == v2 || v2 == v0) continue;
                    tris.push_back({v0, v1, v2});
                    directed.insert(dirKey(v0, v1));
                    directed.insert(dirKey(v1, v2));
                    directed.insert(dirKey(v2, v0));
                }
                if (tris.empty()) continue;

                if (strictWinding) {
                    if (!directed.contains(dirKey(a.b, a.a)) || !directed.contains(dirKey(b.b, b.a))) continue;
                    bool bad = false;
                    for (const auto& t : tris) {
                        for (int k = 0; k < 3; ++k) {
                            const u32 v = t[k], w = t[(k + 1) % 3];
                            if (const PolyEdgeEntry* edge = edges.get(packEdgeU64(v, w))) {
                                if (edge->count > 1u || edge->a == v) { bad = true; break; }
                            }
                        }
                        if (bad) break;
                    }
                    if (bad) continue;
                } else {
                    if (!directed.contains(dirKey(a.b, a.a))) continue;
                    if (!directed.contains(dirKey(b.b, b.a)) && !directed.contains(dirKey(b.a, b.b))) continue;
                    bool bad = false;
                    for (const auto& t : tris) {
                        for (int k = 0; k < 3; ++k) {
                            const u32 v = t[k], w = t[(k + 1) % 3];
                            if (const PolyEdgeEntry* edge = edges.get(packEdgeU64(v, w))) {
                                if (edge->count > 1u) { bad = true; break; }
                            }
                        }
                        if (bad) break;
                    }
                    if (bad) continue;
                }

                std::vector<std::array<Vec3d, 3>> faces(tris.size());
                for (size_t i = 0; i < tris.size(); ++i) {
                    faces[i] = {ws.point(tris[i][0]), ws.point(tris[i][1]), ws.point(tris[i][2])};
                }
                bool allFit = true;
                for (size_t i = 0; i < faces.size(); ++i) {
                    const std::array<Vec3d, 3>* other = (i + 1u < faces.size()) ? &faces[i + 1u] : nullptr;
                    if (!ws.fits(faces[i], other)) { allFit = false; break; }
                }
                if (allFit) {
                    outTris = std::move(tris);
                    return true;
                }
            }
            return false;
        };

        std::unordered_set<u32> distinctSet{a.a, a.b, b.a, b.b};
        std::vector<std::array<u32, 3>> cohTris, altTris, chosenTris;
        const bool hasCoh = tryRing({a.b, a.a, b.b, b.a}, true, cohTris);
        if (distinctSet.size() == 4u) {
            const Vec3d pa = ws.point(a.a), pb = ws.point(a.b);
            const Vec3d qa = ws.point(b.a), qb = ws.point(b.b);
            const f64 dCoh = std::hypot(pa.x - qb.x, pa.y - qb.y, pa.z - qb.z) +
                             std::hypot(pb.x - qa.x, pb.y - qa.y, pb.z - qa.z);
            const f64 dAlt = std::hypot(pa.x - qa.x, pa.y - qa.y, pa.z - qa.z) +
                             std::hypot(pb.x - qb.x, pb.y - qb.y, pb.z - qb.z);
            if (hasCoh && dCoh <= dAlt * 1.05) {
                chosenTris = std::move(cohTris);
            } else {
                const bool hasAlt = tryRing({a.b, a.a, b.a, b.b}, false, altTris);
                if (hasAlt && (!hasCoh || dAlt < dCoh)) chosenTris = std::move(altTris);
                else if (hasCoh) chosenTris = std::move(cohTris);
            }
        } else {
            if (hasCoh) chosenTris = std::move(cohTris);
            else if (tryRing({a.b, a.a, b.a, b.b}, false, altTris)) chosenTris = std::move(altTris);
        }
        if (chosenTris.empty()) {
            outError = "Bridge needs two boundary edges with room for a new face";
            return false;
        }
        const i32 src = chosen[0].f0;
        for (const auto& tri : chosenTris) ws.append(tri, src, nullptr);
    } else {
        std::unordered_map<u32, std::vector<size_t>> inc;
        inc.reserve(chosen.size() * 2u);
        for (size_t i = 0; i < chosen.size(); ++i) {
            inc[chosen[i].a].push_back(i);
            inc[chosen[i].b].push_back(i);
        }
        for (const auto& [v, list] : inc) {
            (void)v;
            if (list.size() > 2u) {
                outError = "Choose unbranched boundary chains";
                return false;
            }
        }
        std::vector<u8> used(chosen.size(), 0u);
        size_t rem = chosen.size();
        struct ChainPart { std::vector<u32> ids; bool closed = false; };
        std::vector<ChainPart> parts;
        while (rem > 0u) {
            size_t first = chosen.size();
            for (size_t i = 0; i < chosen.size(); ++i) {
                if (!used[i] && (inc[chosen[i].a].size() == 1u || inc[chosen[i].b].size() == 1u)) {
                    first = i;
                    break;
                }
            }
            if (first == chosen.size()) {
                for (size_t i = 0; i < chosen.size(); ++i) {
                    if (!used[i]) { first = i; break; }
                }
            }
            const PolyEdgeEntry& e = chosen[first];
            const u32 start = (inc[e.a].size() == 1u) ? e.a : ((inc[e.b].size() == 1u) ? e.b : e.a);
            ChainPart part;
            part.ids.push_back(start);
            u32 cur = start;
            while (true) {
                size_t nextId = chosen.size();
                for (size_t id : inc[cur]) {
                    if (!used[id]) { nextId = id; break; }
                }
                if (nextId == chosen.size()) break;
                used[nextId] = 1u;
                --rem;
                const PolyEdgeEntry& q = chosen[nextId];
                cur = (q.a == cur) ? q.b : q.a;
                if (cur == start) break;
                part.ids.push_back(cur);
            }
            part.closed = (cur == start);
            parts.push_back(std::move(part));
        }

        bool sharedVert = false;
        if (parts.size() == 2u) {
            std::unordered_set<u32> bSet(parts[1].ids.begin(), parts[1].ids.end());
            for (u32 v : parts[0].ids) {
                if (bSet.contains(v)) { sharedVert = true; break; }
            }
        }
        if (parts.size() != 2u || parts[0].closed != parts[1].closed ||
            parts[0].ids.size() != parts[1].ids.size() || sharedVert) {
            outError = "Bridge needs two separate boundary chains with equal vertex counts";
            return false;
        }

        std::vector<u32> A = parts[0].ids;
        const std::vector<u32>& B = parts[1].ids;
        const size_t n = A.size();
        if (const PolyEdgeEntry* ea = edges.get(packEdgeU64(A[0], A[1])); ea && ea->a == A[0]) {
            std::reverse(A.begin(), A.end());
        }

        std::vector<u32> best;
        f64 score = std::numeric_limits<f64>::infinity();
        const size_t maxShift = parts[0].closed ? n : 1u;
        for (int strictPass = 0; strictPass < 2; ++strictPass) {
            const bool strict = (strictPass == 0);
            for (int revPass = 0; revPass < 2; ++revPass) {
                std::vector<u32> q = B;
                if (revPass == 1) std::reverse(q.begin(), q.end());
                for (size_t shift = 0; shift < maxShift; ++shift) {
                    const u32 c0 = q[shift % n], c1 = q[(shift + 1u) % n];
                    const PolyEdgeEntry* edge = edges.get(packEdgeU64(c0, c1));
                    if (!edge) continue;
                    if (strict && edge->a != c0) continue;
                    f64 cost = 0.0;
                    for (size_t i = 0; i < n; ++i) {
                        const size_t a3 = static_cast<size_t>(A[i]) * 3u;
                        const size_t b3 = static_cast<size_t>(q[(i + shift) % n]) * 3u;
                        const f64 dx = ws.p[a3] - ws.p[b3];
                        const f64 dy = ws.p[a3 + 1u] - ws.p[b3 + 1u];
                        const f64 dz = ws.p[a3 + 2u] - ws.p[b3 + 2u];
                        cost += dx * dx + dy * dy + dz * dz;
                    }
                    if (cost < score) {
                        score = cost;
                        best.resize(n);
                        for (size_t i = 0; i < n; ++i) best[i] = q[(i + shift) % n];
                    }
                }
            }
            if (!best.empty()) break;
        }
        if (best.empty()) {
            outError = "Boundary directions do not form an oriented bridge";
            return false;
        }
        const i32 src = chosen[0].f0;
        const size_t count = parts[0].closed ? n : (n - 1u);
        for (size_t i = 0; i < count; ++i) {
            const size_t j = (i + 1u) % n;
            ws.append({A[i], A[j], best[j]}, src, nullptr);
            ws.append({A[i], best[j], best[i]}, src, nullptr);
        }
    }

    ws.finalize(out);
    return true;
}

bool lineCut(const f32* posPtr, u32 vertCount,
             const u32* idxPtr, u32 idxCount,
             const f32* uvPtr, u32 uvFloatCount,
             const ProjectionParams* proj,
             const f64* screenPtr, u32 screenFloatCount,
             const f64* linePtr, u32 linePointCount,
             bool hasVisibleLines, const VisibleLineRun* visRunsPtr, u32 visRunCount,
             const u32* cutFacesPtr, u32 cutFaceCount,
             const u32* cutEdgesPtr, u32 cutEdgePairCount,
             PolyEditOutput& out,
             std::string& outError) {
    out = {};
    PolyWorkspace ws;
    if (!ws.initEditable(posPtr, vertCount, idxPtr, idxCount, uvPtr, uvFloatCount, outError)) return false;

    std::vector<f64> screen;
    if (proj) {
        screen.resize(static_cast<size_t>(vertCount) * 3u);
        const f64* m = proj->matrix;
        const f64* r = proj->rect;
        const f64* o = proj->offset;
        for (size_t i = 0, n = static_cast<size_t>(vertCount) * 3u; i < n; i += 3u) {
            const f64 x = static_cast<f64>(posPtr[i]);
            const f64 y = static_cast<f64>(posPtr[i + 1u]);
            const f64 z = static_cast<f64>(posPtr[i + 2u]);
            const f64 X = m[0] * x + m[3] * y + m[6] * z + m[9];
            const f64 Y = m[1] * x + m[4] * y + m[7] * z + m[10];
            const f64 Z = m[2] * x + m[5] * y + m[8] * z + m[11];
            const f64 depth = 3.2 - Z - o[2];
            const f64 pixels = r[3] * 0.5 * (proj->orthographic ? proj->zoom : (proj->focal / depth));
            screen[i]      = r[0] + r[2] * 0.5 + (X + o[0]) * pixels;
            screen[i + 1u] = r[1] + r[3] * 0.5 - (Y + o[1]) * pixels;
            screen[i + 2u] = proj->orthographic ? 1.0 : depth;
        }
    } else if (screenPtr && screenFloatCount == vertCount * 3u) {
        screen.assign(screenPtr, screenPtr + screenFloatCount);
    }

    if (screen.size() != static_cast<size_t>(ws.vLen) * 3u || !linePtr || linePointCount < 2u) {
        outError = "Line Cut needs projected vertices and a line";
        return false;
    }
    screen.reserve(screen.size() + 96u);
    auto pushScreen = [&](f64 x, f64 y, f64 w) {
        screen.push_back(x);
        screen.push_back(y);
        screen.push_back(w);
    };

    const bool hasCutFaces = (cutFaceCount > 0u && cutFacesPtr != nullptr);
    std::unordered_set<i32> cutFaces;
    if (hasCutFaces) {
        cutFaces.reserve(cutFaceCount);
        for (u32 i = 0; i < cutFaceCount; ++i) cutFaces.insert(static_cast<i32>(cutFacesPtr[i]));
    }

    const bool hasCutEdges = (cutEdgePairCount > 0u && cutEdgesPtr != nullptr);
    FlatEdgeSet cutEdges;
    if (hasCutEdges) {
        cutEdges.init(cutEdgePairCount * 4u);
        for (u32 i = 0; i < cutEdgePairCount; ++i) {
            cutEdges.insert(packEdgeU64(cutEdgesPtr[i * 2u], cutEdgesPtr[i * 2u + 1u]));
        }
    }

    auto turn2 = [](Vec2d a, Vec2d b, Vec2d c) -> f64 {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };

    struct SegWork {
        Vec2d S{};
        Vec2d T{};
        std::unordered_map<i32, std::vector<std::array<f64, 2>>> ranges;
    };
    const u32 segCount = linePointCount - 1u;
    std::vector<SegWork> work(segCount);
    for (u32 i = 0; i < segCount; ++i) {
        work[i].S = {linePtr[i * 2u], linePtr[i * 2u + 1u]};
        work[i].T = {linePtr[(i + 1u) * 2u], linePtr[(i + 1u) * 2u + 1u]};
    }

    if (hasVisibleLines && visRunsPtr != nullptr) {
        for (u32 ri = 0; ri < visRunCount; ++ri) {
            const VisibleLineRun& run = visRunsPtr[ri];
            if (run.segment < 1u || run.segment > segCount || run.face >= ws.fLen) continue;
            const size_t rf3 = static_cast<size_t>(run.face) * 3u;
            const size_t v0 = static_cast<size_t>(idxPtr[rf3]) * 3u;
            const size_t v1 = static_cast<size_t>(idxPtr[rf3 + 1u]) * 3u;
            const size_t v2 = static_cast<size_t>(idxPtr[rf3 + 2u]) * 3u;
            const Vec2d P0{screen[v0], screen[v0 + 1u]};
            const Vec2d P1{screen[v1], screen[v1 + 1u]};
            const Vec2d P2{screen[v2], screen[v2 + 1u]};
            const f64 D = turn2(P0, P1, P2);
            if (std::abs(D) < 1e-12) continue;
            auto weights = [&](Vec2d pt) -> std::array<f64, 3> {
                const f64 b = turn2(P0, pt, P2) / D;
                const f64 c = turn2(P0, P1, pt) / D;
                return {1.0 - b - c, b, c};
            };
            const auto a = weights({run.ax, run.ay});
            const auto b = weights({run.bx, run.by});
            f64 lo = 0.0, hi = 1.0;
            for (int k = 0; k < 3; ++k) {
                const f64 delta = b[k] - a[k];
                if (std::abs(delta) < 1e-14) {
                    if (a[k] < -1e-10) hi = -1.0;
                    continue;
                }
                const f64 t = -a[k] / delta;
                if (delta > 0.0) lo = std::max(lo, t);
                else hi = std::min(hi, t);
            }
            if (lo > hi) continue;
            const f64 start = (std::abs(run.start - lo) <= run.step * 2.0) ? lo : std::max(lo, run.start);
            const f64 end   = (std::abs(run.end   - hi) <= run.step * 2.0) ? hi : std::min(hi, run.end);
            if (end - start <= 1e-10) continue;
            work[run.segment - 1u].ranges[static_cast<i32>(run.face)].push_back({start, end});
        }
    }

    auto cutCandidateSeg = [&](const u32* indices, size_t at, Vec2d A, Vec2d B) -> bool {
        const size_t a = static_cast<size_t>(indices[at]) * 3u;
        const size_t b = static_cast<size_t>(indices[at + 1u]) * 3u;
        const size_t c = static_cast<size_t>(indices[at + 2u]) * 3u;
        const f64 x0 = std::min({screen[a], screen[b], screen[c]});
        const f64 x1 = std::max({screen[a], screen[b], screen[c]});
        const f64 y0 = std::min({screen[a + 1u], screen[b + 1u], screen[c + 1u]});
        const f64 y1 = std::max({screen[a + 1u], screen[b + 1u], screen[c + 1u]});
        return std::max(A.x, B.x) + 0.001 >= x0 && std::min(A.x, B.x) - 0.001 <= x1 &&
               std::max(A.y, B.y) + 0.001 >= y0 && std::min(A.y, B.y) - 0.001 <= y1;
    };

    struct CutSplit { u32 v = 0; f64 t = 0.0; };
    struct EdgeCutInfo { u32 a = 0; std::vector<CutSplit> splits; };
    struct CutEdgeEntry {
        u64              id = 0;
        u32              a  = 0;
        u32              b  = 0;
        std::vector<u32> faces;
    };

    for (const SegWork& seg : work) {
        if (hasVisibleLines && seg.ranges.empty()) continue;
        const Vec2d S = seg.S, T = seg.T;
        const f64 dx = T.x - S.x, dy = T.y - S.y, l2 = dx * dx + dy * dy;
        if (l2 < 1e-20) continue;
        const f64 endpointEps = 1e-3 / std::sqrt(l2);
        auto screenPoint = [&](u32 v) -> Vec2d {
            const size_t o = static_cast<size_t>(v) * 3u;
            return {screen[o], screen[o + 1u]};
        };
        auto parameter = [&](Vec2d pt) -> f64 {
            return ((pt.x - S.x) * dx + (pt.y - S.y) * dy) / l2;
        };
        auto visible = [&](i32 source, f64 t) -> bool {
            if (hasCutFaces && !cutFaces.contains(source)) return false;
            if (!hasVisibleLines) return true;
            const auto it = seg.ranges.find(source);
            if (it == seg.ranges.end()) return false;
            for (const auto& ab : it->second) {
                if (t >= ab[0] - endpointEps && t <= ab[1] + endpointEps) return true;
            }
            return false;
        };

        // Pass 1: Subdivide each source face once for all visibility interval endpoints
        {
            const u32 oldFLen = ws.fLen;
            const std::vector<u32> before = std::move(ws.ix);
            const std::vector<i32> oldSources = std::move(ws.sources);
            const std::vector<f64> oldUV = std::move(ws.uv);
            ws.ix.clear(); ws.ix.reserve(static_cast<size_t>(oldFLen + 16u) * 3u);
            ws.sources.clear(); ws.sources.reserve(oldFLen + 16u);
            if (ws.hasUV) { ws.uv.clear(); ws.uv.reserve(static_cast<size_t>(oldFLen + 16u) * 6u); }
            ws.fLen = 0u;

            struct Cell {
                std::array<u32, 3> tri{};
                std::array<f64, 6> U{};
            };
            static const std::vector<std::array<f64, 2>> kUnitInterval{{0.0, 1.0}};

            for (u32 f = 0; f < oldFLen; ++f) {
                const size_t f3 = static_cast<size_t>(f) * 3u;
                const size_t f6 = static_cast<size_t>(f) * 6u;
                if (!cutCandidateSeg(before.data(), f3, S, T)) {
                    ws.append({before[f3], before[f3 + 1u], before[f3 + 2u]},
                              oldSources[f], ws.hasUV ? &oldUV[f6] : nullptr);
                    continue;
                }
                const i32 source = oldSources[f];
                const std::vector<std::array<f64, 2>>* intervals = nullptr;
                if (hasVisibleLines) {
                    const auto it = seg.ranges.find(source);
                    if (it != seg.ranges.end()) intervals = &it->second;
                } else {
                    intervals = &kUnitInterval;
                }

                std::vector<f64> endpoints;
                if (!hasCutEdges && (!hasCutFaces || cutFaces.contains(source)) && intervals != nullptr) {
                    for (const auto& iv : *intervals) {
                        for (int k = 0; k < 2; ++k) {
                            if (std::find(endpoints.begin(), endpoints.end(), iv[k]) == endpoints.end()) {
                                endpoints.push_back(iv[k]);
                            }
                        }
                    }
                }

                std::vector<Cell> cells(1u);
                cells[0].tri = {before[f3], before[f3 + 1u], before[f3 + 2u]};
                if (ws.hasUV) {
                    for (size_t k = 0; k < 6u; ++k) cells[0].U[k] = oldUV[f6 + k];
                }

                for (f64 t : endpoints) {
                    const Vec2d endpoint{S.x + dx * t, S.y + dy * t};
                    for (size_t j = 0; j < cells.size(); ++j) {
                        const auto tri = cells[j].tri;
                        const auto cellU = cells[j].U;
                        const Vec2d P0 = screenPoint(tri[0]), P1 = screenPoint(tri[1]), P2 = screenPoint(tri[2]);
                        const f64 den = turn2(P0, P1, P2);
                        const f64 w0s = screen[static_cast<size_t>(tri[0]) * 3u + 2u];
                        const f64 w1s = screen[static_cast<size_t>(tri[1]) * 3u + 2u];
                        const f64 w2s = screen[static_cast<size_t>(tri[2]) * 3u + 2u];
                        if (std::abs(den) < 1e-12 || w0s <= 0.0 || w1s <= 0.0 || w2s <= 0.0) continue;
                        const f64 b = turn2(P0, endpoint, P2) / den;
                        const f64 c = turn2(P0, P1, endpoint) / den;
                        const f64 a = 1.0 - b - c;
                        if (std::min({a, b, c}) <= 1e-7) continue;
                        f64 q0 = a / w0s, q1 = b / w1s, q2 = c / w2s;
                        const f64 sum = q0 + q1 + q2;
                        q0 /= sum; q1 /= sum; q2 /= sum;
                        const size_t t0 = static_cast<size_t>(tri[0]) * 3u;
                        const size_t t1 = static_cast<size_t>(tri[1]) * 3u;
                        const size_t t2 = static_cast<size_t>(tri[2]) * 3u;
                        const u32 vertex = ws.addCoord(
                            q0 * ws.p[t0]     + q1 * ws.p[t1]     + q2 * ws.p[t2],
                            q0 * ws.p[t0 + 1] + q1 * ws.p[t1 + 1] + q2 * ws.p[t2 + 1],
                            q0 * ws.p[t0 + 2] + q1 * ws.p[t1 + 2] + q2 * ws.p[t2 + 2]
                        );
                        f64 uu = 0.0, vv = 0.0;
                        if (ws.hasUV) {
                            uu = q0 * cellU[0] + q1 * cellU[2] + q2 * cellU[4];
                            vv = q0 * cellU[1] + q1 * cellU[3] + q2 * cellU[5];
                        }
                        pushScreen(endpoint.x, endpoint.y, 1.0 / sum);
                        Cell sub[3];
                        for (int k = 0; k < 3; ++k) {
                            const int nk = (k + 1) % 3;
                            sub[k].tri = {tri[k], tri[nk], vertex};
                            if (ws.hasUV) {
                                sub[k].U = {cellU[k * 2], cellU[k * 2 + 1], cellU[nk * 2], cellU[nk * 2 + 1], uu, vv};
                            }
                        }
                        cells[j] = sub[0];
                        cells.insert(cells.begin() + static_cast<std::ptrdiff_t>(j + 1u), {sub[1], sub[2]});
                        break;
                    }
                }
                for (const Cell& c : cells) {
                    ws.append(c.tri, source, ws.hasUV ? c.U.data() : nullptr);
                }
            }
        }

        // Pass 2: Build candidate topology & compute edge split parameters
        std::vector<CutEdgeEntry> cutEdgeList;
        {
            std::unordered_map<u64, size_t> edgeIndex;
            for (u32 f = 0; f < ws.fLen; ++f) {
                const size_t f3 = static_cast<size_t>(f) * 3u;
                if (!cutCandidateSeg(ws.ix.data(), f3, S, T)) continue;
                for (int k = 0; k < 3; ++k) {
                    const u32 a = ws.ix[f3 + static_cast<size_t>(k)];
                    const u32 b = ws.ix[f3 + static_cast<size_t>((k + 1) % 3)];
                    const u64 id = packEdgeU64(a, b);
                    auto [it, inserted] = edgeIndex.emplace(id, cutEdgeList.size());
                    if (inserted) {
                        cutEdgeList.push_back({id, a, b, {f}});
                    } else {
                        cutEdgeList[it->second].faces.push_back(f);
                    }
                }
            }
        }

        std::unordered_map<u64, EdgeCutInfo> cuts;
        for (const CutEdgeEntry& e : cutEdgeList) {
            if (hasCutEdges && !cutEdges.contains(e.id)) continue;
            const Vec2d a = screenPoint(e.a), b = screenPoint(e.b);
            const f64 ex = b.x - a.x, ey = b.y - a.y, den = dx * ey - dy * ex;
            const f64 wa = screen[static_cast<size_t>(e.a) * 3u + 2u];
            const f64 wb = screen[static_cast<size_t>(e.b) * 3u + 2u];
            if (wa <= 0.0 || wb <= 0.0) continue;

            std::vector<f64> parameters;
            if (std::abs(den) > 1e-12) {
                const f64 x = a.x - S.x, y = a.y - S.y, t = (x * ey - y * ex) / den;
                if (t >= -endpointEps && t <= 1.0 + endpointEps) {
                    bool anyVis = false;
                    for (u32 face : e.faces) {
                        if (visible(ws.sources[face], t)) { anyVis = true; break; }
                    }
                    if (anyVis) parameters.push_back((x * dy - y * dx) / den);
                }
            } else if (std::abs(turn2(S, T, a)) < 1e-7) {
                const f64 ta = parameter(a), tb = parameter(b);
                if (std::abs(tb - ta) > 1e-12) {
                    for (u32 face : e.faces) {
                        const i32 source = ws.sources[face];
                        if (hasCutFaces && !cutFaces.contains(source)) continue;
                        if (hasVisibleLines) {
                            const auto it = seg.ranges.find(source);
                            if (it != seg.ranges.end()) {
                                for (const auto& iv : it->second) {
                                    parameters.push_back((iv[0] - ta) / (tb - ta));
                                    parameters.push_back((iv[1] - ta) / (tb - ta));
                                }
                            }
                        } else {
                            parameters.push_back((0.0 - ta) / (tb - ta));
                            parameters.push_back((1.0 - ta) / (tb - ta));
                        }
                    }
                }
            }

            std::sort(parameters.begin(), parameters.end());
            std::vector<CutSplit> splits;
            f64 previous = -1.0;
            for (f64 u : parameters) {
                if (u <= 1e-7 || u >= 1.0 - 1e-7 || u - previous < 1e-7) continue;
                previous = u;
                const f64 local = (u * wa) / ((1.0 - u) * wb + u * wa);
                const size_t ea3 = static_cast<size_t>(e.a) * 3u;
                const size_t eb3 = static_cast<size_t>(e.b) * 3u;
                const u32 v = ws.addCoord(
                    ws.p[ea3]     + (ws.p[eb3]     - ws.p[ea3])     * local,
                    ws.p[ea3 + 1] + (ws.p[eb3 + 1] - ws.p[ea3 + 1]) * local,
                    ws.p[ea3 + 2] + (ws.p[eb3 + 2] - ws.p[ea3 + 2]) * local
                );
                pushScreen(a.x + ex * u, a.y + ey * u, wa + (wb - wa) * local);
                splits.push_back({v, local});
            }
            if (!splits.empty()) {
                if (hasCutEdges) {
                    cutEdges.erase(e.id);
                    u32 last = e.a;
                    for (const CutSplit& sp : splits) {
                        cutEdges.insert(packEdgeU64(last, sp.v));
                        last = sp.v;
                    }
                    cutEdges.insert(packEdgeU64(last, e.b));
                }
                cuts.emplace(e.id, EdgeCutInfo{e.a, std::move(splits)});
            }
        }

        if (cuts.empty()) continue;

        // Pass 3: Retriangulate faces with split edges
        const u32 splitFLen = ws.fLen;
        const std::vector<u32> splitIx = std::move(ws.ix);
        const std::vector<i32> splitSources = std::move(ws.sources);
        const std::vector<f64> splitUV = std::move(ws.uv);
        ws.ix.clear(); ws.ix.reserve(static_cast<size_t>(splitFLen + cuts.size() * 2u) * 3u);
        ws.sources.clear(); ws.sources.reserve(splitFLen + cuts.size() * 2u);
        if (ws.hasUV) { ws.uv.clear(); ws.uv.reserve(static_cast<size_t>(splitFLen + cuts.size() * 2u) * 6u); }
        ws.fLen = 0u;

        for (u32 f = 0; f < splitFLen; ++f) {
            const size_t f3 = static_cast<size_t>(f) * 3u;
            const size_t f6 = static_cast<size_t>(f) * 6u;
            if (!cutCandidateSeg(splitIx.data(), f3, S, T)) {
                ws.append({splitIx[f3], splitIx[f3 + 1u], splitIx[f3 + 2u]},
                          splitSources[f], ws.hasUV ? &splitUV[f6] : nullptr);
                continue;
            }
            const std::array<u32, 3> tri{splitIx[f3], splitIx[f3 + 1u], splitIx[f3 + 2u]};
            const i32 source = splitSources[f];
            const auto it0 = cuts.find(packEdgeU64(tri[0], tri[1]));
            const auto it1 = cuts.find(packEdgeU64(tri[1], tri[2]));
            const auto it2 = cuts.find(packEdgeU64(tri[2], tri[0]));
            const EdgeCutInfo* incident[3] = {
                (it0 != cuts.end()) ? &it0->second : nullptr,
                (it1 != cuts.end()) ? &it1->second : nullptr,
                (it2 != cuts.end()) ? &it2->second : nullptr
            };
            if (!incident[0] && !incident[1] && !incident[2]) {
                ws.append(tri, source, ws.hasUV ? &splitUV[f6] : nullptr);
                continue;
            }

            std::vector<u32> poly;
            std::vector<u32> marks;
            std::unordered_map<u32, std::array<f64, 2>> corner;
            bool alongSide = false;
            for (int i = 0; i < 3; ++i) {
                const u32 v = tri[i];
                const int j = (i + 1) % 3;
                const bool on = std::abs(turn2(S, T, screenPoint(v))) < 1e-7;
                poly.push_back(v);
                if (ws.hasUV) {
                    corner[v] = {splitUV[f6 + static_cast<size_t>(i) * 2u], splitUV[f6 + static_cast<size_t>(i) * 2u + 1u]};
                }
                if (on) {
                    marks.push_back(v);
                    if (std::abs(turn2(S, T, screenPoint(tri[j]))) < 1e-7) alongSide = true;
                }
                const EdgeCutInfo* edge = incident[i];
                if (!edge) continue;
                const bool forward = (edge->a == v);
                const size_t spCount = edge->splits.size();
                for (size_t si = 0; si < spCount; ++si) {
                    const CutSplit& cut = edge->splits[forward ? si : (spCount - 1u - si)];
                    poly.push_back(cut.v);
                    marks.push_back(cut.v);
                    if (ws.hasUV) {
                        const f64 t = forward ? cut.t : (1.0 - cut.t);
                        const f64 ui = splitUV[f6 + static_cast<size_t>(i) * 2u];
                        const f64 vi = splitUV[f6 + static_cast<size_t>(i) * 2u + 1u];
                        const f64 uj = splitUV[f6 + static_cast<size_t>(j) * 2u];
                        const f64 vj = splitUV[f6 + static_cast<size_t>(j) * 2u + 1u];
                        corner[cut.v] = {ui * (1.0 - t) + uj * t, vi * (1.0 - t) + vj * t};
                    }
                }
            }

            std::vector<std::vector<u32>> polys;
            if (!alongSide && marks.size() == 2u &&
                visible(source, (parameter(screenPoint(marks[0])) + parameter(screenPoint(marks[1]))) * 0.5)) {
                size_t idxA = 0u, idxB = 0u;
                for (size_t pi = 0; pi < poly.size(); ++pi) {
                    if (poly[pi] == marks[0]) { idxA = pi; break; }
                }
                for (size_t pi = 0; pi < poly.size(); ++pi) {
                    if (poly[pi] == marks[1]) { idxB = pi; break; }
                }
                const size_t lo = std::min(idxA, idxB), hi = std::max(idxA, idxB);
                std::vector<u32> p0(poly.begin() + static_cast<std::ptrdiff_t>(lo),
                                    poly.begin() + static_cast<std::ptrdiff_t>(hi + 1u));
                std::vector<u32> p1(poly.begin() + static_cast<std::ptrdiff_t>(hi), poly.end());
                p1.insert(p1.end(), poly.begin(), poly.begin() + static_cast<std::ptrdiff_t>(lo + 1u));
                if (p0.size() >= 3u) polys.push_back(std::move(p0));
                if (p1.size() >= 3u) polys.push_back(std::move(p1));
            } else {
                polys.push_back(std::move(poly));
            }

            for (const auto& rawLoop : polys) {
                std::vector<u32> loop;
                loop.reserve(rawLoop.size());
                for (u32 v : rawLoop) {
                    if (loop.empty() || loop.back() != v) loop.push_back(v);
                }
                while (loop.size() > 1u && loop.back() == loop[0]) loop.pop_back();
                if (loop.size() < 3u) continue;
                std::vector<std::array<u32, 3>> faces;
                if (loop.size() == 3u) {
                    faces.push_back({loop[0], loop[1], loop[2]});
                } else {
                    std::string triErr;
                    if (!ws.triangulate(loop, faces, triErr)) {
                        faces.clear();
                        for (size_t k = 1u; k + 1u < loop.size(); ++k) {
                            faces.push_back({loop[0], loop[k], loop[k + 1u]});
                        }
                    }
                }
                for (const auto& face : faces) {
                    if (ws.hasUV) {
                        f64 cUV[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
                        for (int k = 0; k < 3; ++k) {
                            const auto it = corner.find(face[k]);
                            if (it != corner.end()) {
                                cUV[k * 2]     = it->second[0];
                                cUV[k * 2 + 1] = it->second[1];
                            }
                        }
                        ws.append(face, source, cUV);
                    } else {
                        ws.append(face, source, nullptr);
                    }
                }
            }
        }
    }

    ws.finalize(out);
    return true;
}

} // namespace web_poly

bool selectEdgeLoopDetailed(const CanonicalMesh& mesh,
                            const LogicalMeshTopology& topo,
                            EdgeKey seedEdge,
                            web_poly::LoopOrBoundaryOutput& out,
                            std::string* outError) {
    out = {};
    const PackedLogicalMesh packed = packCanonicalForWebPoly(mesh, topo, false);
    std::string err;
    if (!web_poly::loopOrBoundary(packed.pos.data(), packed.vertCount,
                                  packed.idx.data(), static_cast<u32>(packed.idx.size()),
                                  true, 1u, seedEdge.a, seedEdge.b, out, err)) {
        if (outError) *outError = std::move(err);
        return false;
    }
    return true;
}

} // namespace frame::mesh_edit

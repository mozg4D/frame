#include "geometry/mesh_edit.hpp"

#include "geometry/cad_generators.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

u32 deleteSelectedComponents(CanonicalMesh& mesh, ComponentSelection& sel, EditMode mode) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triCount == 0) return 0;

    LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    std::vector<u8> killTri(triCount, 0u);

    if (mode == EditMode::Polygon) {
        for (u32 f : sel.faces) {
            if (f < triCount) killTri[f] = 1u;
        }
    } else if (mode == EditMode::Edge) {
        std::unordered_set<EdgeKey, EdgeKeyHash> selEdges(sel.edges.begin(), sel.edges.end());
        for (size_t t = 0; t < triCount; ++t) {
            const u32 l0 = topo.vertToLogical[mesh.indices[t * 3 + 0]];
            const u32 l1 = topo.vertToLogical[mesh.indices[t * 3 + 1]];
            const u32 l2 = topo.vertToLogical[mesh.indices[t * 3 + 2]];
            if (selEdges.contains(EdgeKey::make(l0, l1)) ||
                selEdges.contains(EdgeKey::make(l1, l2)) ||
                selEdges.contains(EdgeKey::make(l2, l0))) {
                killTri[t] = 1u;
            }
        }
    } else if (mode == EditMode::Vertex) {
        std::unordered_set<u32> selVerts(sel.vertices.begin(), sel.vertices.end());
        for (size_t t = 0; t < triCount; ++t) {
            const u32 l0 = topo.vertToLogical[mesh.indices[t * 3 + 0]];
            const u32 l1 = topo.vertToLogical[mesh.indices[t * 3 + 1]];
            const u32 l2 = topo.vertToLogical[mesh.indices[t * 3 + 2]];
            if (selVerts.contains(l0) || selVerts.contains(l1) || selVerts.contains(l2)) {
                killTri[t] = 1u;
            }
        }
    }

    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);
    std::vector<u32> newIdx;
    std::vector<u16> newMats;
    std::vector<u8>  newEdges;
    newIdx.reserve(mesh.indices.size());
    if (hasTriMats) newMats.reserve(triCount);
    if (hasTriEdge) newEdges.reserve(triCount);

    u32 deleted = 0;
    for (size_t t = 0; t < triCount; ++t) {
        if (killTri[t]) { ++deleted; continue; }
        newIdx.push_back(mesh.indices[t * 3 + 0]);
        newIdx.push_back(mesh.indices[t * 3 + 1]);
        newIdx.push_back(mesh.indices[t * 3 + 2]);
        if (hasTriMats) newMats.push_back(mesh.triMaterialIds[t]);
        if (hasTriEdge) newEdges.push_back(mesh.triEdgeFlags[t]);
    }
    if (deleted == 0) return 0;

    mesh.indices = std::move(newIdx);
    if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
    if (hasTriEdge) mesh.triEdgeFlags   = std::move(newEdges);

    compactOrphanVertices(mesh);
    if (!mesh.indices.empty()) {
        recomputeCreaseNormalsPreservingUvs(mesh);
    } else {
        mesh.positions.clear();
        mesh.normals.clear();
        mesh.uvs.clear();
        mesh.vertexEdgeFlags.clear();
        mesh.vertexSoftWeights.clear();
        mesh.triCellIds.clear();
        mesh.triCurvatureMask.clear();
        mesh.recomputeBounds();
    }
    sel.clear();
    return deleted;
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
// Advanced Frame Core Polygon Tools
// =============================================================================

namespace {

// Exact Float64 2D ear-clipping matching canonical index.html:43033 (scale-invariant, immune to collinear drop/reorder)
bool triangulateLoopExact(const std::vector<Vec3f>& logicalPositions,
                          const std::vector<u32>& loop,
                          std::vector<std::array<u32, 3>>& outTris) {
    outTris.clear();
    if (loop.size() < 3) return false;
    const Vec3d origin{logicalPositions[loop[0]].x, logicalPositions[loop[0]].y, logicalPositions[loop[0]].z};
    std::vector<Vec3d> local(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) {
        const Vec3f& p = logicalPositions[loop[i]];
        local[i] = {static_cast<f64>(p.x) - origin.x,
                    static_cast<f64>(p.y) - origin.y,
                    static_cast<f64>(p.z) - origin.z};
    }
    Vec3d normal{0.0, 0.0, 0.0};
    for (size_t i = 0; i < local.size(); ++i) {
        normal = normal + cross(local[i], local[(i + 1) % local.size()]);
    }
    const f64 ax[3] = {std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
    int axis = 0;
    if (ax[1] > ax[axis]) axis = 1;
    if (ax[2] > ax[axis]) axis = 2;
    const f64 nAxis = (axis == 0) ? normal.x : ((axis == 1) ? normal.y : normal.z);
    if (nAxis == 0.0) return false;
    const f64 sign = (nAxis > 0.0) ? 1.0 : -1.0;
    const int u = (axis + 1) % 3;
    const int v = (axis + 2) % 3;
    auto comp = [](const Vec3d& p, int k) -> f64 { return k == 0 ? p.x : (k == 1 ? p.y : p.z); };
    auto turn = [&](size_t i, size_t j, size_t k) -> int {
        const Vec3d& a = local[i];
        const Vec3d& b = local[j];
        const Vec3d& c = local[k];
        const f64 left  = (comp(b, u) - comp(a, u)) * (comp(c, v) - comp(a, v));
        const f64 right = (comp(b, v) - comp(a, v)) * (comp(c, u) - comp(a, u));
        if (std::abs(left - right) <= 8.0 * std::numeric_limits<f64>::epsilon() * (std::abs(left) + std::abs(right))) {
            return 0;
        }
        return ((left - right) * sign > 0.0) ? 1 : -1;
    };

    std::vector<size_t> remaining(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) remaining[i] = i;
    outTris.reserve(loop.size() - 2);
    while (remaining.size() > 3) {
        int ear = -1;
        const size_t remN = remaining.size();
        for (size_t i = 0; i < remN; ++i) {
            const size_t a = remaining[(i + remN - 1) % remN];
            const size_t b = remaining[i];
            const size_t c = remaining[(i + 1) % remN];
            if (turn(a, b, c) <= 0) continue;
            bool blocked = false;
            for (size_t k : remaining) {
                if (k == a || k == b || k == c) continue;
                if (turn(a, b, k) >= 0 && turn(b, c, k) >= 0 && turn(c, a, k) >= 0) {
                    blocked = true;
                    break;
                }
            }
            if (!blocked) { ear = static_cast<int>(i); break; }
        }
        if (ear < 0) return false;
        const size_t idxA = remaining[(static_cast<size_t>(ear) + remN - 1) % remN];
        const size_t idxB = remaining[static_cast<size_t>(ear)];
        const size_t idxC = remaining[(static_cast<size_t>(ear) + 1) % remN];
        outTris.push_back({loop[idxA], loop[idxB], loop[idxC]});
        remaining.erase(remaining.begin() + ear);
    }
    outTris.push_back({loop[remaining[0]], loop[remaining[1]], loop[remaining[2]]});
    return true;
}

// Exact Float64 coplanar positive-area triangle overlap rejection matching index.html:43096 `fits()`
bool triFitsMesh(const CanonicalMesh& mesh,
                 const std::array<Vec3d, 3>& face,
                 const std::array<Vec3d, 3>* other = nullptr,
                 std::span<const u32> candidateTris = {}) {
    const Vec3d normal = cross(face[1] - face[0], face[2] - face[0]);
    const f64 mag = length(normal);
    if (mag == 0.0) return false;
    const f64 ax[3] = {std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
    int axis = 0;
    if (ax[1] > ax[axis]) axis = 1;
    if (ax[2] > ax[axis]) axis = 2;
    const int u = (axis + 1) % 3;
    const int v = (axis + 2) % 3;
    auto comp = [](const Vec3d& p, int k) -> f64 { return k == 0 ? p.x : (k == 1 ? p.y : p.z); };
    const f64 eps = std::numeric_limits<f64>::epsilon();

    const Vec3d fMin{
        std::min({face[0].x, face[1].x, face[2].x}),
        std::min({face[0].y, face[1].y, face[2].y}),
        std::min({face[0].z, face[1].z, face[2].z})
    };
    const Vec3d fMax{
        std::max({face[0].x, face[1].x, face[2].x}),
        std::max({face[0].y, face[1].y, face[2].y}),
        std::max({face[0].z, face[1].z, face[2].z})
    };

    auto overlaps = [&](const std::array<Vec3d, 3>& test) -> bool {
        for (const Vec3d& q : test) {
            const Vec3d delta = q - face[0];
            if (std::abs(dot(delta, normal)) > 64.0 * eps * mag * length(delta)) return false;
        }
        auto side = [&](const Vec3d& a, const Vec3d& b, const Vec3d& c) -> int {
            const f64 left  = (comp(b, u) - comp(a, u)) * (comp(c, v) - comp(a, v));
            const f64 right = (comp(b, v) - comp(a, v)) * (comp(c, u) - comp(a, u));
            if (std::abs(left - right) <= 32.0 * eps * (std::abs(left) + std::abs(right))) return 0;
            return (left > right) ? 1 : -1;
        };
        auto separated = [&](const std::array<Vec3d, 3>& tri, const std::array<Vec3d, 3>& against) -> bool {
            const int s = side(tri[0], tri[1], tri[2]);
            if (s == 0) return true;
            for (int k = 0; k < 3; ++k) {
                bool allOut = true;
                for (int q = 0; q < 3; ++q) {
                    if (side(tri[k], tri[(k + 1) % 3], against[q]) * s > 0) {
                        allOut = false;
                        break;
                    }
                }
                if (allOut) return true;
            }
            return false;
        };
        return !separated(face, test) && !separated(test, face);
    };

    if (other && overlaps(*other)) return false;

    const size_t totalTris = mesh.indices.size() / 3;
    const bool useList = !candidateTris.empty();
    const size_t count = useList ? candidateTris.size() : totalTris;
    for (size_t idx = 0; idx < count; ++idx) {
        const size_t t = useList ? candidateTris[idx] : idx;
        if (t >= totalTris) continue;
        const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
        const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
        const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
        if (std::max({static_cast<f64>(a.x), static_cast<f64>(b.x), static_cast<f64>(c.x)}) < fMin.x ||
            std::min({static_cast<f64>(a.x), static_cast<f64>(b.x), static_cast<f64>(c.x)}) > fMax.x ||
            std::max({static_cast<f64>(a.y), static_cast<f64>(b.y), static_cast<f64>(c.y)}) < fMin.y ||
            std::min({static_cast<f64>(a.y), static_cast<f64>(b.y), static_cast<f64>(c.y)}) > fMax.y ||
            std::max({static_cast<f64>(a.z), static_cast<f64>(b.z), static_cast<f64>(c.z)}) < fMin.z ||
            std::min({static_cast<f64>(a.z), static_cast<f64>(b.z), static_cast<f64>(c.z)}) > fMax.z) {
            continue;
        }
        const std::array<Vec3d, 3> existing{{
            {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}
        }};
        if (overlaps(existing)) return false;
    }
    return true;
}

bool buildAndValidateHoleCap(const CanonicalMesh& mesh,
                             const LogicalMeshTopology& topo,
                             const std::vector<u32>& orientedLoop,
                             std::vector<std::array<u32, 3>>& outCap) {
    if (!triangulateLoopExact(topo.logicalPositions, orientedLoop, outCap) || outCap.empty()) {
        return false;
    }
    std::vector<u32> candidates;
    if (outCap.size() > 1) {
        Vec3d bMin{1e30, 1e30, 1e30}, bMax{-1e30, -1e30, -1e30};
        for (u32 lv : orientedLoop) {
            const Vec3f& p = topo.logicalPositions[lv];
            bMin.x = std::min(bMin.x, static_cast<f64>(p.x)); bMax.x = std::max(bMax.x, static_cast<f64>(p.x));
            bMin.y = std::min(bMin.y, static_cast<f64>(p.y)); bMax.y = std::max(bMax.y, static_cast<f64>(p.y));
            bMin.z = std::min(bMin.z, static_cast<f64>(p.z)); bMax.z = std::max(bMax.z, static_cast<f64>(p.z));
        }
        const size_t totalTris = mesh.indices.size() / 3;
        for (size_t t = 0; t < totalTris; ++t) {
            const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
            const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
            const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
            if (std::max({static_cast<f64>(a.x), static_cast<f64>(b.x), static_cast<f64>(c.x)}) >= bMin.x &&
                std::min({static_cast<f64>(a.x), static_cast<f64>(b.x), static_cast<f64>(c.x)}) <= bMax.x &&
                std::max({static_cast<f64>(a.y), static_cast<f64>(b.y), static_cast<f64>(c.y)}) >= bMin.y &&
                std::min({static_cast<f64>(a.y), static_cast<f64>(b.y), static_cast<f64>(c.y)}) <= bMax.y &&
                std::max({static_cast<f64>(a.z), static_cast<f64>(b.z), static_cast<f64>(c.z)}) >= bMin.z &&
                std::min({static_cast<f64>(a.z), static_cast<f64>(b.z), static_cast<f64>(c.z)}) <= bMax.z) {
                candidates.push_back(static_cast<u32>(t));
            }
        }
    }
    for (const auto& tri : outCap) {
        const Vec3f& p0 = topo.logicalPositions[tri[0]];
        const Vec3f& p1 = topo.logicalPositions[tri[1]];
        const Vec3f& p2 = topo.logicalPositions[tri[2]];
        const std::array<Vec3d, 3> face{{{p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}}};
        if (!triFitsMesh(mesh, face, nullptr, candidates)) return false;
    }
    return true;
}

u32 findAliasForLogicalInTri(const CanonicalMesh& mesh,
                             const LogicalMeshTopology& topo,
                             u32 triIdx,
                             u32 lv) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triIdx < triCount) {
        for (int c = 0; c < 3; ++c) {
            const u32 vi = mesh.indices[triIdx * 3 + c];
            if (vi < topo.vertToLogical.size() && topo.vertToLogical[vi] == lv) return vi;
        }
    }
    return (lv < topo.logicalToAliases.size() && !topo.logicalToAliases[lv].empty())
               ? topo.logicalToAliases[lv][0]
               : 0u;
}

} // namespace

bool findSimpleBoundaryLoop(const CanonicalMesh& mesh,
                            const LogicalMeshTopology& topo,
                            EdgeKey boundaryEdge,
                            std::vector<u32>& outLoop,
                            bool validateCap) {
    outLoop.clear();
    const size_t triCount = mesh.indices.size() / 3;
    if (triCount == 0) return false;

    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeTriCount;
    struct DirEdge { u32 from, to; u32 tri; };
    std::vector<DirEdge> allHalfEdges;
    edgeTriCount.reserve(triCount * 2);
    allHalfEdges.reserve(triCount * 3);
    for (size_t t = 0; t < triCount; ++t) {
        const u32 lv[3] = {
            topo.vertToLogical[mesh.indices[t * 3 + 0]],
            topo.vertToLogical[mesh.indices[t * 3 + 1]],
            topo.vertToLogical[mesh.indices[t * 3 + 2]]
        };
        for (int e = 0; e < 3; ++e) {
            const u32 u = lv[e], v = lv[(e + 1) % 3];
            if (u == v) continue;
            ++edgeTriCount[EdgeKey::make(u, v)];
            allHalfEdges.push_back({u, v, static_cast<u32>(t)});
        }
    }

    auto seedIt = edgeTriCount.find(boundaryEdge);
    if (seedIt == edgeTriCount.end() || seedIt->second != 1u) return false;

    std::unordered_map<u32, std::vector<u32>> undirAdj;
    std::unordered_map<u32, std::vector<u32>> revOut;
    u32 startU = kInvalidU32, startV = kInvalidU32;
    for (const auto& he : allHalfEdges) {
        const EdgeKey ek = EdgeKey::make(he.from, he.to);
        if (edgeTriCount[ek] == 1u) {
            undirAdj[he.from].push_back(he.to);
            undirAdj[he.to].push_back(he.from);
            // Reversed boundary half-edge gives consistent outward winding for cap
            revOut[he.to].push_back(he.from);
            if (ek == boundaryEdge) { startU = he.to; startV = he.from; }
        }
    }
    if (startU == kInvalidU32) return false;

    // Verify the connected boundary component containing boundaryEdge is a simple unbranched loop (degree == 2 everywhere!)
    std::unordered_set<u32> compVerts{startU};
    std::vector<u32> bfs{startU};
    for (size_t h = 0; h < bfs.size(); ++h) {
        const u32 v = bfs[h];
        const auto itA = undirAdj.find(v);
        if (itA == undirAdj.end() || itA->second.size() != 2u) return false;
        const auto itO = revOut.find(v);
        if (itO == revOut.end() || itO->second.size() != 1u) return false;
        for (u32 nb : itA->second) {
            if (compVerts.insert(nb).second) bfs.push_back(nb);
        }
    }

    // Walk the single closed cycle
    std::vector<u32> loop;
    loop.reserve(compVerts.size());
    u32 cur = startU;
    do {
        loop.push_back(cur);
        const auto itO = revOut.find(cur);
        if (itO == revOut.end() || itO->second.size() != 1u) return false;
        cur = itO->second[0];
        if (loop.size() > compVerts.size() + 1) return false;
    } while (cur != startU);

    if (loop.size() < 3 || loop.size() != compVerts.size()) return false;

    // Reject already-covered caps when requested (hover preview & closeHole; availability checks pure simple loops like HTML)
    if (validateCap) {
        std::vector<std::array<u32, 3>> capTest;
        if (!buildAndValidateHoleCap(mesh, topo, loop, capTest)) return false;
    }

    outLoop = std::move(loop);
    return true;
}

bool hasBoundaryHole(const CanonicalMesh& mesh) {
    if (mesh.indices.size() < 3) return false;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    std::unordered_set<u32> checkedVerts;
    std::vector<u32> loop;
    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
        if (topo.edgeIncidentTris[ei].size() != 1u) continue;
        const EdgeKey ek = topo.uniqueEdges[ei];
        if (checkedVerts.contains(ek.a) && checkedVerts.contains(ek.b)) continue;
        if (findSimpleBoundaryLoop(mesh, topo, ek, loop, false)) return true;
        checkedVerts.insert(ek.a);
        checkedVerts.insert(ek.b);
    }
    return false;
}

u32 closeBoundaryHole(CanonicalMesh& mesh, EdgeKey boundaryEdge) {
    if (mesh.indices.size() < 3) return 0;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const size_t triCount = mesh.indices.size() / 3;

    std::vector<u32> loop;
    if (!findSimpleBoundaryLoop(mesh, topo, boundaryEdge, loop)) return 0;

    std::vector<std::array<u32, 3>> capTris;
    if (!buildAndValidateHoleCap(mesh, topo, loop, capTris) || capTris.empty()) return 0;

    // Map each boundary edge to its incident face for material & UV inheritance
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeIncidentTri;
    edgeIncidentTri.reserve(topo.uniqueEdges.size());
    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
        if (!topo.edgeIncidentTris[ei].empty()) {
            edgeIncidentTri.emplace(topo.uniqueEdges[ei], topo.edgeIncidentTris[ei][0]);
        }
    }

    const u32 addedTris   = static_cast<u32>(capTris.size());
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);

    // Inherit dominant material slot from boundary faces surrounding the hole (prefer seed edge on ties)
    u16 defaultCapMat = 0u;
    std::unordered_map<EdgeKey, u16, EdgeKeyHash> boundaryEdgeMat;
    if (hasTriMats) {
        std::unordered_map<u16, u32> matCounts;
        u32 bestCount = 0u;
        if (auto sit = edgeIncidentTri.find(boundaryEdge); sit != edgeIncidentTri.end() && sit->second < mesh.triMaterialIds.size()) {
            defaultCapMat = mesh.triMaterialIds[sit->second];
        }
        for (size_t i = 0; i < loop.size(); ++i) {
            const EdgeKey ek = EdgeKey::make(loop[i], loop[(i + 1) % loop.size()]);
            if (auto it = edgeIncidentTri.find(ek); it != edgeIncidentTri.end() && it->second < mesh.triMaterialIds.size()) {
                const u16 m = mesh.triMaterialIds[it->second];
                boundaryEdgeMat[ek] = m;
                const u32 c = ++matCounts[m];
                if (c > bestCount) { bestCount = c; defaultCapMat = m; }
            }
        }
    }

    // Resolve each loop vertex's alias from an adjacent boundary face so UVs follow boundary corners!
    std::unordered_map<u32, u32> loopAlias;
    loopAlias.reserve(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) {
        const u32 lv = loop[i];
        const EdgeKey ekNext = EdgeKey::make(lv, loop[(i + 1) % loop.size()]);
        u32 srcTri = kInvalidU32;
        if (auto it = edgeIncidentTri.find(ekNext); it != edgeIncidentTri.end()) srcTri = it->second;
        loopAlias[lv] = findAliasForLogicalInTri(mesh, topo, srcTri, lv);
    }

    for (const auto& tri : capTris) {
        mesh.indices.push_back(loopAlias[tri[0]]);
        mesh.indices.push_back(loopAlias[tri[1]]);
        mesh.indices.push_back(loopAlias[tri[2]]);
        if (hasTriMats) {
            u16 capMat = defaultCapMat;
            const EdgeKey triEdges[3] = {
                EdgeKey::make(tri[0], tri[1]),
                EdgeKey::make(tri[1], tri[2]),
                EdgeKey::make(tri[2], tri[0])
            };
            for (const EdgeKey& ek : triEdges) {
                if (auto it = boundaryEdgeMat.find(ek); it != boundaryEdgeMat.end()) { capMat = it->second; break; }
            }
            mesh.triMaterialIds.push_back(capMat);
        }
        if (hasTriEdge) {
            mesh.triEdgeFlags.push_back(0u);
        }
    }

    recomputeCreaseNormalsPreservingUvs(mesh);
    return addedTris;
}

u32 bridgeEdges(CanonicalMesh& mesh, EdgeKey edgeA, EdgeKey edgeB) {
    if (mesh.indices.size() < 3 || edgeA == edgeB) return 0;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    if (edgeA.a >= topo.logicalVertexCount() || edgeA.b >= topo.logicalVertexCount() ||
        edgeB.a >= topo.logicalVertexCount() || edgeB.b >= topo.logicalVertexCount()) {
        return 0;
    }

    // Require BOTH edges to be true boundary edges (exactly 1 incident face each!)
    const auto itA = std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), edgeA);
    const auto itB = std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), edgeB);
    if (itA == topo.uniqueEdges.end() || itB == topo.uniqueEdges.end()) return 0;
    const auto& incA = topo.edgeIncidentTris[static_cast<size_t>(itA - topo.uniqueEdges.begin())];
    const auto& incB = topo.edgeIncidentTris[static_cast<size_t>(itB - topo.uniqueEdges.begin())];
    if (incA.size() != 1u || incB.size() != 1u) return 0;

    // Build existing edge incidence & directed half-edges for exact canonical HTML validation
    const size_t triCount = mesh.indices.size() / 3;
    struct EdgeInfo { u32 a = 0, b = 0; u32 count = 0; };
    std::unordered_map<EdgeKey, EdgeInfo, EdgeKeyHash> edgeMap;
    edgeMap.reserve(topo.uniqueEdges.size());
    for (size_t t = 0; t < triCount; ++t) {
        const u32 ls[3] = {
            topo.vertToLogical[mesh.indices[t * 3 + 0]],
            topo.vertToLogical[mesh.indices[t * 3 + 1]],
            topo.vertToLogical[mesh.indices[t * 3 + 2]]
        };
        for (int e = 0; e < 3; ++e) {
            const u32 u = ls[e], v = ls[(e + 1) % 3];
            const EdgeKey ek = EdgeKey::make(u, v);
            auto& info = edgeMap[ek];
            if (info.count == 0) { info.a = u; info.b = v; }
            ++info.count;
        }
    }

    auto findHalfEdge = [&](u32 triIdx, EdgeKey ek, u32& outU, u32& outV) -> bool {
        const u32 ls[3] = {
            topo.vertToLogical[mesh.indices[triIdx * 3 + 0]],
            topo.vertToLogical[mesh.indices[triIdx * 3 + 1]],
            topo.vertToLogical[mesh.indices[triIdx * 3 + 2]]
        };
        for (int e = 0; e < 3; ++e) {
            if (EdgeKey::make(ls[e], ls[(e + 1) % 3]) == ek) {
                outU = ls[e];
                outV = ls[(e + 1) % 3];
                return true;
            }
        }
        return false;
    };

    u32 aU = edgeA.a, aV = edgeA.b;
    u32 bU = edgeB.a, bV = edgeB.b;
    if (!findHalfEdge(incA[0], edgeA, aU, aV) || !findHalfEdge(incB[0], edgeB, bU, bV)) return 0;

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
                if (!directed.contains(dirKey(aV, aU)) || !directed.contains(dirKey(bV, bU))) continue;
                bool badEdge = false;
                for (const auto& t : tris) {
                    for (int k = 0; k < 3; ++k) {
                        const u32 u = t[k], v = t[(k + 1) % 3];
                        if (auto it = edgeMap.find(EdgeKey::make(u, v)); it != edgeMap.end()) {
                            if (it->second.count > 1u || it->second.a == u) { badEdge = true; break; }
                        }
                    }
                    if (badEdge) break;
                }
                if (badEdge) continue;
            } else {
                if (!directed.contains(dirKey(aV, aU))) continue;
                if (!directed.contains(dirKey(bV, bU)) && !directed.contains(dirKey(bU, bV))) continue;
                bool badEdge = false;
                for (const auto& t : tris) {
                    for (int k = 0; k < 3; ++k) {
                        const u32 u = t[k], v = t[(k + 1) % 3];
                        if (auto it = edgeMap.find(EdgeKey::make(u, v)); it != edgeMap.end()) {
                            if (it->second.count > 1u) { badEdge = true; break; }
                        }
                    }
                    if (badEdge) break;
                }
                if (badEdge) continue;
            }

            std::vector<std::array<Vec3d, 3>> faces(tris.size());
            for (size_t i = 0; i < tris.size(); ++i) {
                for (int k = 0; k < 3; ++k) {
                    const Vec3f& p = topo.logicalPositions[tris[i][k]];
                    faces[i][k] = {p.x, p.y, p.z};
                }
            }
            bool allFit = true;
            for (size_t i = 0; i < faces.size(); ++i) {
                const std::array<Vec3d, 3>* other = (i + 1 < faces.size()) ? &faces[i + 1] : nullptr;
                if (!triFitsMesh(mesh, faces[i], other)) { allFit = false; break; }
            }
            if (allFit) {
                outTris = std::move(tris);
                return true;
            }
        }
        return false;
    };

    std::unordered_set<u32> distinctVerts{aU, aV, bU, bV};
    std::vector<std::array<u32, 3>> chosenTris;
    std::vector<std::array<u32, 3>> cohTris, altTris;
    const bool hasCoh = tryRing({aV, aU, bV, bU}, true, cohTris);
    if (distinctVerts.size() == 4) {
        const Vec3f pa = topo.logicalPositions[aU], pb = topo.logicalPositions[aV];
        const Vec3f qa = topo.logicalPositions[bU], qb = topo.logicalPositions[bV];
        const f32 dCoh = length(pa - qb) + length(pb - qa);
        const f32 dAlt = length(pa - qa) + length(pb - qb);
        if (hasCoh && dCoh <= dAlt * 1.05f) {
            chosenTris = std::move(cohTris);
        } else {
            const bool hasAlt = tryRing({aV, aU, bU, bV}, false, altTris);
            if (hasAlt && (!hasCoh || dAlt < dCoh)) chosenTris = std::move(altTris);
            else if (hasCoh) chosenTris = std::move(cohTris);
        }
    } else {
        if (hasCoh) chosenTris = std::move(cohTris);
        else if (tryRing({aV, aU, bU, bV}, false, altTris)) chosenTris = std::move(altTris);
    }

    if (chosenTris.empty()) return 0;

    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);
    const u16 bridgeMat   = (hasTriMats && incA[0] < mesh.triMaterialIds.size()) ? mesh.triMaterialIds[incA[0]] : 0u;

    auto aliasForVert = [&](u32 lv) -> u32 {
        if (lv == aU || lv == aV) return findAliasForLogicalInTri(mesh, topo, incA[0], lv);
        if (lv == bU || lv == bV) return findAliasForLogicalInTri(mesh, topo, incB[0], lv);
        return topo.logicalToAliases[lv][0];
    };

    for (const auto& tri : chosenTris) {
        mesh.indices.push_back(aliasForVert(tri[0]));
        mesh.indices.push_back(aliasForVert(tri[1]));
        mesh.indices.push_back(aliasForVert(tri[2]));
        if (hasTriMats) mesh.triMaterialIds.push_back(bridgeMat);
        if (hasTriEdge) mesh.triEdgeFlags.push_back(0u);
    }

    recomputeCreaseNormalsPreservingUvs(mesh);
    return static_cast<u32>(chosenTris.size());
}

u32 bridgeEdgeChains(CanonicalMesh& mesh, std::span<const EdgeKey> selectedEdges) {
    if (selectedEdges.size() < 2) return 0;
    if (selectedEdges.size() == 2) return bridgeEdges(mesh, selectedEdges[0], selectedEdges[1]);

    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    std::vector<EdgeKey> boundary;
    boundary.reserve(selectedEdges.size());
    for (const EdgeKey& ek : selectedEdges) {
        const auto it = std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek);
        if (it == topo.uniqueEdges.end()) return 0;
        if (topo.edgeIncidentTris[static_cast<size_t>(it - topo.uniqueEdges.begin())].size() != 1u) return 0;
        boundary.push_back(ek);
    }

    std::unordered_map<u32, std::vector<size_t>> inc;
    for (size_t i = 0; i < boundary.size(); ++i) {
        inc[boundary[i].a].push_back(i);
        inc[boundary[i].b].push_back(i);
    }
    for (const auto& [v, list] : inc) {
        (void)v;
        if (list.size() > 2u) return 0; // branched chain
    }

    std::unordered_set<size_t> unused;
    for (size_t i = 0; i < boundary.size(); ++i) unused.insert(i);
    struct Chain { std::vector<u32> verts; bool closed = false; };
    std::vector<Chain> chains;
    while (!unused.empty()) {
        size_t first = *unused.begin();
        for (size_t i : unused) {
            if (inc[boundary[i].a].size() == 1u || inc[boundary[i].b].size() == 1u) { first = i; break; }
        }
        const EdgeKey& fe = boundary[first];
        const u32 start = (inc[fe.a].size() == 1u) ? fe.a : fe.b;
        Chain ch;
        ch.verts.push_back(start);
        u32 cur = start;
        while (true) {
            size_t nextEdge = kInvalidU32;
            for (size_t idx : inc[cur]) {
                if (unused.contains(idx)) { nextEdge = idx; break; }
            }
            if (nextEdge == kInvalidU32) break;
            unused.erase(nextEdge);
            cur = (boundary[nextEdge].a == cur) ? boundary[nextEdge].b : boundary[nextEdge].a;
            if (cur == start) { ch.closed = true; break; }
            ch.verts.push_back(cur);
        }
        chains.push_back(std::move(ch));
    }

    if (chains.size() != 2 || chains[0].verts.size() != chains[1].verts.size() || chains[0].closed != chains[1].closed) {
        return 0;
    }
    auto& a = chains[0].verts;
    auto& b = chains[1].verts;
    const size_t n = a.size();
    if (n < 2) return 0;

    // Pick untwisted correspondence direction between the two chains
    f32 dFwd = 0.0f, dRev = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        dFwd += length(topo.logicalPositions[a[i]] - topo.logicalPositions[b[i]]);
        dRev += length(topo.logicalPositions[a[i]] - topo.logicalPositions[b[n - 1 - i]]);
    }
    if (dRev < dFwd) std::reverse(b.begin(), b.end());

    // Capture segment endpoints as world-invariant local positions so iterative bridgeEdges stays exact
    const size_t segCount = chains[0].closed ? n : (n - 1);
    std::vector<std::array<Vec3f, 4>> segPts;
    segPts.reserve(segCount);
    for (size_t i = 0; i < segCount; ++i) {
        const size_t j = (i + 1) % n;
        segPts.push_back({
            topo.logicalPositions[a[i]], topo.logicalPositions[a[j]],
            topo.logicalPositions[b[i]], topo.logicalPositions[b[j]]
        });
    }

    CanonicalMesh backup = mesh;
    u32 totalAdded = 0;
    for (const auto& pts : segPts) {
        const LogicalMeshTopology curTopo = LogicalMeshTopology::build(mesh);
        auto findLog = [&](Vec3f p) -> u32 {
            u32 best = 0; f32 bd = std::numeric_limits<f32>::max();
            for (u32 i = 0; i < curTopo.logicalVertexCount(); ++i) {
                const f32 dd = dot(curTopo.logicalPositions[i] - p, curTopo.logicalPositions[i] - p);
                if (dd < bd) { bd = dd; best = i; }
            }
            return best;
        };
        const EdgeKey eA = EdgeKey::make(findLog(pts[0]), findLog(pts[1]));
        const EdgeKey eB = EdgeKey::make(findLog(pts[2]), findLog(pts[3]));
        const u32 added = bridgeEdges(mesh, eA, eB);
        if (added == 0) {
            mesh = std::move(backup);
            return 0;
        }
        totalAdded += added;
    }
    return totalAdded;
}

std::vector<EdgeKey> selectEdgeLoop(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, EdgeKey seedEdge) {
    std::vector<EdgeKey> loop;
    const u32 nVerts = topo.logicalVertexCount();
    if (seedEdge.a >= nVerts || seedEdge.b >= nVerts || seedEdge.a == seedEdge.b) return loop;
    if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), seedEdge) == topo.uniqueEdges.end()) return loop;

    // Build vertex -> neighbor logical vertex adjacency
    std::vector<std::vector<u32>> adj(nVerts);
    for (const auto& e : topo.uniqueEdges) {
        adj[e.a].push_back(e.b);
        adj[e.b].push_back(e.a);
    }

    // Exact canonical HTML algorithm (index.html:43158):
    // dot(dir(cur->prev), dir(cur->cand)) <= -cos(PI/8), tie-broken by cost = cos + 1 + 0.35*|ln(l/ref)|
    const f64 refLen = std::max(static_cast<f64>(length(topo.logicalPositions[seedEdge.b] - topo.logicalPositions[seedEdge.a])), 1e-12);
    const f64 maxCos = -std::cos(kPiD / 8.0);

    auto walk = [&](u32 start, u32 next) -> std::pair<std::vector<u32>, bool> {
        std::vector<u32> out{start};
        std::unordered_set<u32> seen{start};
        u32 prev = start, cur = next;
        while (!seen.contains(cur)) {
            out.push_back(cur);
            seen.insert(cur);
            const Vec3f pPrev = topo.logicalPositions[prev];
            const Vec3f pCur  = topo.logicalPositions[cur];
            const Vec3d dir{pPrev.x - pCur.x, pPrev.y - pCur.y, pPrev.z - pCur.z};
            const f64 len = length(dir);
            u32 bestV = kInvalidU32;
            f64 bestCost = std::numeric_limits<f64>::max();
            for (u32 nb : adj[cur]) {
                if (nb == prev) continue;
                const Vec3f pNb = topo.logicalPositions[nb];
                const Vec3d v{pNb.x - pCur.x, pNb.y - pCur.y, pNb.z - pCur.z};
                const f64 l = length(v);
                const f64 denom = (len * l > 0.0) ? (len * l) : 1.0;
                const f64 cosVal = dot(dir, v) / denom;
                if (cosVal > maxCos) continue;
                const f64 cost = cosVal + 1.0 + 0.35 * std::abs(std::log((l > 0.0 ? l : 1.0) / refLen));
                if (cost < bestCost - 1e-12 || (std::abs(cost - bestCost) <= 1e-12 && nb < bestV)) {
                    bestCost = cost;
                    bestV = nb;
                }
            }
            if (bestV == kInvalidU32) break;
            prev = cur;
            cur  = bestV;
        }
        return {std::move(out), cur == start};
    };

    auto [fwd, closed] = walk(seedEdge.a, seedEdge.b);
    std::vector<u32> ids = std::move(fwd);
    if (!closed) {
        auto [bwd, bClosed] = walk(seedEdge.b, seedEdge.a);
        (void)bClosed;
        if (bwd.size() > 2) {
            std::vector<u32> combined;
            combined.reserve(bwd.size() - 2 + ids.size());
            for (size_t i = bwd.size(); i-- > 2;) combined.push_back(bwd[i]);
            combined.insert(combined.end(), ids.begin(), ids.end());
            ids = std::move(combined);
        }
    }

    for (size_t i = 1; i < ids.size(); ++i) {
        insertUniqueSorted(loop, EdgeKey::make(ids[i - 1], ids[i]));
    }
    if (closed && ids.size() >= 3) {
        insertUniqueSorted(loop, EdgeKey::make(ids.back(), ids.front()));
    }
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

    std::vector<std::vector<std::pair<u32, f32>>> adj(nv);
    for (const auto& e : topo.uniqueEdges) {
        const Vec3f d = topo.logicalPositions[e.b] - topo.logicalPositions[e.a];
        f32 len = 0.0f;
        if (ownerWorld) {
            const Vec3d wd = ownerWorld->transformVector({d.x, d.y, d.z});
            len = static_cast<f32>(length(wd));
        } else {
            len = length(d);
        }
        adj[e.a].push_back({e.b, len});
        adj[e.b].push_back({e.a, len});
    }

    std::vector<f32> dist(nv, std::numeric_limits<f32>::max());
    using QItem = std::pair<f32, u32>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    for (u32 v : seedLogicalVerts) {
        if (v < nv) { dist[v] = 0.0f; pq.push({0.0f, v}); }
    }
    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > dist[u] || d > radius) continue;
        for (const auto& [nb, w] : adj[u]) {
            const f32 nd = d + w;
            if (nd < dist[nb] && nd <= radius) {
                dist[nb] = nd;
                pq.push({nd, nb});
            }
        }
    }

    for (u32 v = 0; v < nv; ++v) {
        if (dist[v] <= radius) {
            const f32 t = std::clamp(dist[v] / radius, 0.0f, 1.0f);
            weights[v] = 0.5f * (1.0f + std::cos(t * kPiF));
        }
    }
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

bool insertVertexOnTriangleOrEdge(CanonicalMesh& mesh,
                                  u32 triIdx,
                                  Vec3f hitLocal,
                                  bool snapToEdge,
                                  u32& outNewLogicalVert) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triIdx >= triCount) return false;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);
    const bool hasUv      = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());

    const u32 i0 = mesh.indices[triIdx * 3 + 0];
    const u32 i1 = mesh.indices[triIdx * 3 + 1];
    const u32 i2 = mesh.indices[triIdx * 3 + 2];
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
        const u32 uLv = lv[bestEdge];
        const u32 vLv = lv[(bestEdge + 1) % 3];
        const bool swapped = (uLv > vLv);
        const u32 lowLv  = swapped ? vLv : uLv;
        const u32 highLv = swapped ? uLv : vLv;
        const f32 paramT = swapped ? (1.0f - bestEdgeT) : bestEdgeT;
        return insertVertexOnEdge(mesh, lowLv, highLv, paramT, outNewLogicalVert);
    }

    // Interior 1->3 triangle split
    const u32 newV = static_cast<u32>(mesh.positions.size());
    mesh.positions.push_back(hitLocal);
    if (hasUv) {
        const Vec3f v0 = p[1] - p[0], v1 = p[2] - p[0], v2 = hitLocal - p[0];
        const f32 d00 = dot(v0, v0), d01 = dot(v0, v1), d11 = dot(v1, v1);
        const f32 d20 = dot(v2, v0), d21 = dot(v2, v1);
        const f32 denom = d00 * d11 - d01 * d01;
        f32 w0 = 1.0f / 3.0f, w1 = 1.0f / 3.0f, w2 = 1.0f / 3.0f;
        if (std::abs(denom) > 1e-12f) {
            w1 = (d11 * d20 - d01 * d21) / denom;
            w2 = (d00 * d21 - d01 * d20) / denom;
            w0 = 1.0f - w1 - w2;
        }
        mesh.uvs.push_back(mesh.uvs[i0] * w0 + mesh.uvs[i1] * w1 + mesh.uvs[i2] * w2);
    }
    const u16 mSlot = hasTriMats ? mesh.triMaterialIds[triIdx] : 0u;
    const u8  eFlag = hasTriEdge ? mesh.triEdgeFlags[triIdx] : 0u;
    mesh.indices[triIdx * 3 + 2] = newV; // (i0, i1, newV)
    mesh.indices.push_back(i1); mesh.indices.push_back(i2); mesh.indices.push_back(newV);
    mesh.indices.push_back(i2); mesh.indices.push_back(i0); mesh.indices.push_back(newV);
    if (hasTriMats) { mesh.triMaterialIds.push_back(mSlot); mesh.triMaterialIds.push_back(mSlot); }
    if (hasTriEdge) {
        mesh.triEdgeFlags[triIdx] = static_cast<u8>(eFlag & 1u);
        mesh.triEdgeFlags.push_back(static_cast<u8>((eFlag & 2u) ? 1u : 0u));
        mesh.triEdgeFlags.push_back(static_cast<u8>((eFlag & 4u) ? 1u : 0u));
    }

    recomputeCreaseNormalsPreservingUvs(mesh);
    const LogicalMeshTopology afterTopo = LogicalMeshTopology::build(mesh);
    f32 bestD = std::numeric_limits<f32>::max();
    outNewLogicalVert = 0;
    for (u32 i = 0; i < afterTopo.logicalVertexCount(); ++i) {
        const f32 d = length(afterTopo.logicalPositions[i] - hitLocal);
        if (d < bestD) { bestD = d; outNewLogicalVert = i; }
    }
    return true;
}

bool insertVertexOnEdge(CanonicalMesh& mesh,
                        u32 lvA,
                        u32 lvB,
                        f32 t,
                        u32& outNewLogicalVert) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triCount == 0 || lvA == lvB || !std::isfinite(t) || t <= 1e-6f || t >= 1.0f - 1e-6f) return false;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    if (lvA >= topo.logicalVertexCount() || lvB >= topo.logicalVertexCount()) return false;

    const EdgeKey targetEk = EdgeKey::make(lvA, lvB);
    bool foundEdge = false;
    for (const EdgeKey& ek : topo.uniqueEdges) {
        if (ek == targetEk) { foundEdge = true; break; }
    }
    if (!foundEdge) return false;

    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);
    const bool hasUv      = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());
    const Vec3f pA = topo.logicalPositions[lvA];
    const Vec3f pB = topo.logicalPositions[lvB];
    const Vec3f newPt = pA + (pB - pA) * t;

    std::vector<u32> newIndices;
    std::vector<u16> newMats;
    std::vector<u8>  newEdges;
    newIndices.reserve(mesh.indices.size() + 12);
    if (hasTriMats) newMats.reserve(triCount + 4);
    if (hasTriEdge) newEdges.reserve(triCount + 4);

    u32 sharedNewV = kInvalidU32;
    for (size_t ti = 0; ti < triCount; ++ti) {
        const u32 ci[3] = {mesh.indices[ti * 3 + 0], mesh.indices[ti * 3 + 1], mesh.indices[ti * 3 + 2]};
        const u32 cl[3] = {topo.vertToLogical[ci[0]], topo.vertToLogical[ci[1]], topo.vertToLogical[ci[2]]};
        int matchE = -1;
        for (int e = 0; e < 3; ++e) {
            if (EdgeKey::make(cl[e], cl[(e + 1) % 3]) == targetEk) { matchE = e; break; }
        }
        const u16 mSlot = hasTriMats ? mesh.triMaterialIds[ti] : 0u;
        const u8  eFlag = hasTriEdge ? mesh.triEdgeFlags[ti] : 0u;
        if (matchE >= 0) {
            const u32 va = ci[matchE], vb = ci[(matchE + 1) % 3], vc = ci[(matchE + 2) % 3];
            const f32 localT = (cl[matchE] == lvA) ? t : (1.0f - t);
            u32 newV = sharedNewV;
            if (hasUv || newV == kInvalidU32) {
                newV = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(newPt);
                if (hasUv) {
                    const Vec2f uvA = mesh.uvs[va];
                    const Vec2f uvB = mesh.uvs[vb];
                    mesh.uvs.push_back({uvA.x + (uvB.x - uvA.x) * localT, uvA.y + (uvB.y - uvA.y) * localT});
                }
                if (!hasUv) sharedNewV = newV;
            }
            newIndices.push_back(va);   newIndices.push_back(newV); newIndices.push_back(vc);
            newIndices.push_back(newV); newIndices.push_back(vb);   newIndices.push_back(vc);
            if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
            if (hasTriEdge) {
                const bool fAB = (eFlag & (1u << matchE)) != 0u;
                const bool fBC = (eFlag & (1u << ((matchE + 1) % 3))) != 0u;
                const bool fCA = (eFlag & (1u << ((matchE + 2) % 3))) != 0u;
                newEdges.push_back(static_cast<u8>((fAB ? 1u : 0u) | (fCA ? 4u : 0u)));
                newEdges.push_back(static_cast<u8>((fAB ? 1u : 0u) | (fBC ? 2u : 0u)));
            }
        } else {
            newIndices.push_back(ci[0]); newIndices.push_back(ci[1]); newIndices.push_back(ci[2]);
            if (hasTriMats) newMats.push_back(mSlot);
            if (hasTriEdge) newEdges.push_back(eFlag);
        }
    }

    mesh.indices = std::move(newIndices);
    if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
    if (hasTriEdge) mesh.triEdgeFlags   = std::move(newEdges);
    recomputeCreaseNormalsPreservingUvs(mesh);

    const LogicalMeshTopology afterTopo = LogicalMeshTopology::build(mesh);
    f32 bestD = std::numeric_limits<f32>::max();
    outNewLogicalVert = 0;
    for (u32 i = 0; i < afterTopo.logicalVertexCount(); ++i) {
        const f32 d = length(afterTopo.logicalPositions[i] - newPt);
        if (d < bestD) { bestD = d; outNewLogicalVert = i; }
    }
    return true;
}

u32 meshLineCutPlanes(CanonicalMesh& mesh,
                      std::span<const CutPlaneSegment> segments,
                      bool visibleOnly,
                      std::span<const u32> allowedFaces,
                      std::span<const EdgeKey> allowedEdges) {
    if (mesh.indices.size() < 3 || segments.empty()) return 0;
    const u32 beforeTris = static_cast<u32>(mesh.indices.size() / 3);
    const bool hasUv = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());

    std::unordered_set<u32> allowedSet;
    const bool restrictFaces = !allowedFaces.empty();
    if (restrictFaces) {
        allowedSet.reserve(allowedFaces.size());
        for (u32 fi : allowedFaces) allowedSet.insert(fi);
    }

    std::unordered_set<EdgeKey, EdgeKeyHash> allowedEdgeSet;
    const bool restrictEdges = !allowedEdges.empty();
    if (restrictEdges) {
        allowedEdgeSet.reserve(allowedEdges.size());
        for (const EdgeKey& ek : allowedEdges) allowedEdgeSet.insert(ek);
    }

    for (const CutPlaneSegment& seg : segments) {
        const Vec3f planeN = normalize(seg.planeNormal);
        if (length(planeN) < 1e-6f) continue;

        const size_t triCount = mesh.indices.size() / 3;
        const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
        const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);
        const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);

        struct TriBox { Vec3f mn, mx; };
        std::vector<TriBox> triBoxes;
        if (visibleOnly) {
            triBoxes.resize(triCount);
            for (size_t k = 0; k < triCount; ++k) {
                const Vec3f& a = mesh.positions[mesh.indices[k * 3 + 0]];
                const Vec3f& b = mesh.positions[mesh.indices[k * 3 + 1]];
                const Vec3f& c = mesh.positions[mesh.indices[k * 3 + 2]];
                triBoxes[k].mn = {std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}), std::min({a.z, b.z, c.z})};
                triBoxes[k].mx = {std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}), std::max({a.z, b.z, c.z})};
            }
        }

        auto isPointOccluded = [&](Vec3f pt, size_t selfTri) -> bool {
            Vec3f rayDir = seg.perspective ? (seg.eyeLocal - pt) : (seg.viewDirLocal * (-1.0f));
            const f32 maxDist = seg.perspective ? length(rayDir) : 1e30f;
            if (maxDist < 1e-6f) return false;
            if (seg.perspective) rayDir = rayDir * (1.0f / maxDist);
            else rayDir = normalize(rayDir);
            for (size_t k = 0; k < triCount; ++k) {
                if (k == selfTri) continue;
                const TriBox& tb = triBoxes[k];
                f32 tMin = 1e-4f, tMax = maxDist - 1e-4f;
                const f32 o[3] = {pt.x, pt.y, pt.z};
                const f32 d[3] = {rayDir.x, rayDir.y, rayDir.z};
                const f32 b0[3] = {tb.mn.x, tb.mn.y, tb.mn.z};
                const f32 b1[3] = {tb.mx.x, tb.mx.y, tb.mx.z};
                bool boxHit = true;
                for (int ax = 0; ax < 3; ++ax) {
                    if (std::abs(d[ax]) < 1e-9f) {
                        if (o[ax] < b0[ax] || o[ax] > b1[ax]) { boxHit = false; break; }
                    } else {
                        const f32 inv = 1.0f / d[ax];
                        f32 ta = (b0[ax] - o[ax]) * inv;
                        f32 tbv = (b1[ax] - o[ax]) * inv;
                        if (ta > tbv) std::swap(ta, tbv);
                        tMin = std::max(tMin, ta);
                        tMax = std::min(tMax, tbv);
                        if (tMax < tMin) { boxHit = false; break; }
                    }
                }
                if (!boxHit) continue;
                const Vec3f& a = mesh.positions[mesh.indices[k * 3 + 0]];
                const Vec3f& b = mesh.positions[mesh.indices[k * 3 + 1]];
                const Vec3f& c = mesh.positions[mesh.indices[k * 3 + 2]];
                const Vec3f e1 = b - a, e2 = c - a;
                const Vec3f h = cross(rayDir, e2);
                const f32 det = dot(e1, h);
                if (std::abs(det) < 1e-10f) continue;
                const f32 invDet = 1.0f / det;
                const Vec3f s = pt - a;
                const f32 u = dot(s, h) * invDet;
                if (u < -1e-5f || u > 1.0f + 1e-5f) continue;
                const Vec3f q = cross(s, e1);
                const f32 v = dot(rayDir, q) * invDet;
                if (v < -1e-5f || u + v > 1.0f + 1e-5f) continue;
                const f32 tHit = dot(e2, q) * invDet;
                if (tHit > 1e-4f && tHit < maxDist - 1e-4f) return true;
            }
            return false;
        };

        auto segmentOverlapsClip = [&](Vec3f a, Vec3f b) -> bool {
            f32 uMin = 0.0f, uMax = 1.0f;
            auto clipPlane = [&](Vec3f orig, Vec3f nrm) -> bool {
                const f32 da = dot(a - orig, nrm);
                const f32 db = dot(b - orig, nrm);
                const f32 eps = 1e-4f;
                if (da < -eps && db < -eps) return false;
                if (da >= -eps && db >= -eps) return true;
                const f32 u = da / (da - db);
                if (da < -eps) uMin = std::max(uMin, u);
                else           uMax = std::min(uMax, u);
                return uMin <= uMax + 1e-5f;
            };
            if (!clipPlane(seg.startOrigin, seg.startNormal)) return false;
            if (!clipPlane(seg.endOrigin, seg.endNormal)) return false;
            return uMin <= uMax + 1e-5f;
        };

        struct SplitEdgeRecord {
            Vec3f pos{};
            f32   tFromAtoB = 0.5f; // parameter along canonical EdgeKey (ek.a -> ek.b)
            u32   sharedVert = kInvalidU32;
        };
        std::unordered_map<EdgeKey, SplitEdgeRecord, EdgeKeyHash> splitEdges;

        auto registerAndCreateEdgeVert = [&](u32 ia, u32 ib, Vec3f cutPt, f32 frac) -> u32 {
            const u32 la = topo.vertToLogical[ia];
            const u32 lb = topo.vertToLogical[ib];
            const EdgeKey ek = EdgeKey::make(la, lb);
            const f32 tCanon = (la == ek.a) ? frac : (1.0f - frac);
            auto& rec = splitEdges[ek];
            if (rec.sharedVert == kInvalidU32) {
                rec.pos = cutPt;
                rec.tFromAtoB = tCanon;
            }
            if (!hasUv) {
                if (rec.sharedVert != kInvalidU32) return rec.sharedVert;
                const u32 v = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(rec.pos);
                rec.sharedVert = v;
                return v;
            }
            const u32 v = static_cast<u32>(mesh.positions.size());
            mesh.positions.push_back(rec.pos);
            const f32 localFrac = (la == ek.a) ? rec.tFromAtoB : (1.0f - rec.tFromAtoB);
            mesh.uvs.push_back(mesh.uvs[ia] + (mesh.uvs[ib] - mesh.uvs[ia]) * localFrac);
            if (rec.sharedVert == kInvalidU32) rec.sharedVert = v;
            return v;
        };

        auto isPointStrictlyInsideTri = [&](const Vec3f& pt, const Vec3f p[3], Vec3f& outBary) -> bool {
            const Vec3f e1 = p[1] - p[0], e2 = p[2] - p[0];
            const Vec3f fn = cross(e1, e2);
            const f32 fnLen = length(fn);
            if (fnLen < 1e-10f) return false;
            const f32 planeDist = std::abs(dot(pt - p[0], fn)) / fnLen;
            const f32 triScale  = std::sqrt(fnLen);
            if (planeDist > std::max(triScale * 1e-3f, 1e-4f)) return false;
            const Vec3f v2 = pt - p[0];
            const f32 d00 = dot(e1, e1), d01 = dot(e1, e2), d11 = dot(e2, e2);
            const f32 d20 = dot(v2, e1), d21 = dot(v2, e2);
            const f32 denom = d00 * d11 - d01 * d01;
            if (std::abs(denom) < 1e-12f) return false;
            const f32 w1 = (d11 * d20 - d01 * d21) / denom;
            const f32 w2 = (d00 * d21 - d01 * d20) / denom;
            const f32 w0 = 1.0f - w1 - w2;
            if (w0 > 1e-3f && w1 > 1e-3f && w2 > 1e-3f) {
                outBary = {w0, w1, w2};
                return true;
            }
            return false;
        };

        std::vector<u32> newIndices;
        std::vector<u16> newMats;
        std::vector<u8>  newEdges;
        std::vector<size_t> unsplitTris;
        newIndices.reserve(mesh.indices.size() * 2);
        if (hasTriMats) newMats.reserve(triCount * 2);
        if (hasTriEdge) newEdges.reserve(triCount * 2);
        unsplitTris.reserve(triCount);

        // Pass 1: Cut eligible (visible & selected) triangles intersected by the plane segment
        for (size_t t = 0; t < triCount; ++t) {
            const u32 idx[3] = {mesh.indices[t * 3 + 0], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
            const Vec3f p[3] = {mesh.positions[idx[0]], mesh.positions[idx[1]], mesh.positions[idx[2]]};
            const u16 mSlot  = hasTriMats ? mesh.triMaterialIds[t] : 0u;
            const u8  eFlag  = hasTriEdge ? mesh.triEdgeFlags[t] : 0u;

            if (restrictFaces && !allowedSet.contains(static_cast<u32>(t))) {
                unsplitTris.push_back(t);
                continue;
            }
            if (restrictEdges) {
                const u32 l0 = topo.vertToLogical[idx[0]];
                const u32 l1 = topo.vertToLogical[idx[1]];
                const u32 l2 = topo.vertToLogical[idx[2]];
                if (!allowedEdgeSet.contains(EdgeKey::make(l0, l1)) &&
                    !allowedEdgeSet.contains(EdgeKey::make(l1, l2)) &&
                    !allowedEdgeSet.contains(EdgeKey::make(l2, l0))) {
                    unsplitTris.push_back(t);
                    continue;
                }
            }

            if (visibleOnly) {
                const Vec3f fn = cross(p[1] - p[0], p[2] - p[0]);
                const Vec3f cen = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
                const Vec3f vd = seg.perspective ? normalize(cen - seg.eyeLocal) : seg.viewDirLocal;
                if (dot(fn, vd) >= 0.0f) {
                    unsplitTris.push_back(t);
                    continue;
                }
            }

            const Vec3f lp[3] = {
                topo.logicalPositions[topo.vertToLogical[idx[0]]],
                topo.logicalPositions[topo.vertToLogical[idx[1]]],
                topo.logicalPositions[topo.vertToLogical[idx[2]]]
            };
            const f32 sd[3] = {
                dot(lp[0] - seg.planeOrigin, planeN),
                dot(lp[1] - seg.planeOrigin, planeN),
                dot(lp[2] - seg.planeOrigin, planeN)
            };
            const f32 eps = std::max(calcPosWeldEps(mesh) * 2.5f, 1e-5f);
            int posC = 0, negC = 0, zeroIdx = -1;
            for (int k = 0; k < 3; ++k) {
                if (sd[k] > eps) ++posC;
                else if (sd[k] < -eps) ++negC;
                else zeroIdx = k;
            }
            if (posC == 0 || negC == 0) {
                // Check if finite stroke starts or ends strictly inside this triangle (1->3 interior endpoint split)
                Vec3f bary{};
                const Vec3f* interiorPt = nullptr;
                if (seg.hasStartPt && isPointStrictlyInsideTri(seg.startPtLocal, p, bary) &&
                    (!visibleOnly || !isPointOccluded(seg.startPtLocal, t))) {
                    interiorPt = &seg.startPtLocal;
                } else if (seg.hasEndPt && isPointStrictlyInsideTri(seg.endPtLocal, p, bary) &&
                           (!visibleOnly || !isPointOccluded(seg.endPtLocal, t))) {
                    interiorPt = &seg.endPtLocal;
                }
                if (interiorPt && !restrictEdges) {
                    const u32 nv = static_cast<u32>(mesh.positions.size());
                    mesh.positions.push_back(*interiorPt);
                    if (hasUv) {
                        mesh.uvs.push_back(mesh.uvs[idx[0]] * bary.x + mesh.uvs[idx[1]] * bary.y + mesh.uvs[idx[2]] * bary.z);
                    }
                    newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(nv);
                    newIndices.push_back(idx[1]); newIndices.push_back(idx[2]); newIndices.push_back(nv);
                    newIndices.push_back(idx[2]); newIndices.push_back(idx[0]); newIndices.push_back(nv);
                    if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); newMats.push_back(mSlot); }
                    if (hasTriEdge) {
                        newEdges.push_back(static_cast<u8>(eFlag & 1u));
                        newEdges.push_back(static_cast<u8>((eFlag & 2u) ? 1u : 0u));
                        newEdges.push_back(static_cast<u8>((eFlag & 4u) ? 1u : 0u));
                    }
                } else {
                    unsplitTris.push_back(t);
                }
                continue;
            }

            if (posC == 1 && negC == 1 && zeroIdx >= 0) {
                const int iB = (zeroIdx + 1) % 3, iC = (zeroIdx + 2) % 3;
                const f32 tCut = sd[iB] / (sd[iB] - sd[iC]);
                const Vec3f cutP = p[iB] + (p[iC] - p[iB]) * tCut;
                const EdgeKey oppEk = EdgeKey::make(topo.vertToLogical[idx[iB]], topo.vertToLogical[idx[iC]]);
                if ((restrictEdges && !allowedEdgeSet.contains(oppEk)) ||
                    !segmentOverlapsClip(p[zeroIdx], cutP) ||
                    (visibleOnly && isPointOccluded((p[zeroIdx] + cutP) * 0.5f, t))) {
                    unsplitTris.push_back(t);
                    continue;
                }
                const u32 vm = registerAndCreateEdgeVert(idx[iB], idx[iC], cutP, tCut);
                newIndices.push_back(idx[zeroIdx]); newIndices.push_back(idx[iB]); newIndices.push_back(vm);
                newIndices.push_back(idx[zeroIdx]); newIndices.push_back(vm);      newIndices.push_back(idx[iC]);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
                if (hasTriEdge) { newEdges.push_back(0u); newEdges.push_back(0u); }
                continue;
            }

            // Standard 1-vs-2 split -> 3 triangles (or 2 if edge-restricted to only one crossed edge)
            int lone = 0;
            if (posC == 1) { for (int k = 0; k < 3; ++k) if (sd[k] > eps) lone = k; }
            else           { for (int k = 0; k < 3; ++k) if (sd[k] < -eps) lone = k; }
            const int iB = (lone + 1) % 3, iC = (lone + 2) % 3;
            const f32 t1 = sd[lone] / (sd[lone] - sd[iB]);
            const f32 t2 = sd[lone] / (sd[lone] - sd[iC]);
            const Vec3f cutP1 = p[lone] + (p[iB] - p[lone]) * t1;
            const Vec3f cutP2 = p[lone] + (p[iC] - p[lone]) * t2;

            if (!segmentOverlapsClip(cutP1, cutP2) ||
                (visibleOnly && isPointOccluded((cutP1 + cutP2) * 0.5f, t))) {
                unsplitTris.push_back(t);
                continue;
            }

            const EdgeKey ek1 = EdgeKey::make(topo.vertToLogical[idx[lone]], topo.vertToLogical[idx[iB]]);
            const EdgeKey ek2 = EdgeKey::make(topo.vertToLogical[idx[lone]], topo.vertToLogical[idx[iC]]);
            const bool allow1 = !restrictEdges || allowedEdgeSet.contains(ek1);
            const bool allow2 = !restrictEdges || allowedEdgeSet.contains(ek2);
            if (!allow1 && !allow2) {
                unsplitTris.push_back(t);
                continue;
            }
            if (allow1 && allow2) {
                const u32 v1 = registerAndCreateEdgeVert(idx[lone], idx[iB], cutP1, t1);
                const u32 v2 = registerAndCreateEdgeVert(idx[lone], idx[iC], cutP2, t2);
                newIndices.push_back(idx[lone]); newIndices.push_back(v1);       newIndices.push_back(v2);
                newIndices.push_back(v1);        newIndices.push_back(idx[iB]);  newIndices.push_back(idx[iC]);
                newIndices.push_back(v1);        newIndices.push_back(idx[iC]);  newIndices.push_back(v2);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); newMats.push_back(mSlot); }
                if (hasTriEdge) { newEdges.push_back(0u); newEdges.push_back(0u); newEdges.push_back(0u); }
            } else if (allow1) {
                const u32 v1 = registerAndCreateEdgeVert(idx[lone], idx[iB], cutP1, t1);
                newIndices.push_back(idx[lone]); newIndices.push_back(v1);      newIndices.push_back(idx[iC]);
                newIndices.push_back(v1);        newIndices.push_back(idx[iB]); newIndices.push_back(idx[iC]);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
                if (hasTriEdge) { newEdges.push_back(0u); newEdges.push_back(0u); }
            } else {
                const u32 v2 = registerAndCreateEdgeVert(idx[lone], idx[iC], cutP2, t2);
                newIndices.push_back(idx[lone]); newIndices.push_back(idx[iB]); newIndices.push_back(v2);
                newIndices.push_back(idx[iB]);   newIndices.push_back(idx[iC]); newIndices.push_back(v2);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
                if (hasTriEdge) { newEdges.push_back(0u); newEdges.push_back(0u); }
            }
        }

        // Pass 2 (AGENTS.md:132): Propagate shared edge splits into hidden/unselected neighbors to prevent T-junctions!
        for (size_t t : unsplitTris) {
            const u32 idx[3] = {mesh.indices[t * 3 + 0], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
            const u32 l[3]   = {topo.vertToLogical[idx[0]], topo.vertToLogical[idx[1]], topo.vertToLogical[idx[2]]};
            const u16 mSlot  = hasTriMats ? mesh.triMaterialIds[t] : 0u;
            const u8  eFlag  = hasTriEdge ? mesh.triEdgeFlags[t] : 0u;

            u32 splitVert[3] = {kInvalidU32, kInvalidU32, kInvalidU32};
            int splitCount = 0;
            if (!splitEdges.empty()) {
                for (int e = 0; e < 3; ++e) {
                    const u32 la = l[e], lb = l[(e + 1) % 3];
                    const EdgeKey ek = EdgeKey::make(la, lb);
                    if (auto it = splitEdges.find(ek); it != splitEdges.end()) {
                        const f32 localFrac = (la == ek.a) ? it->second.tFromAtoB : (1.0f - it->second.tFromAtoB);
                        splitVert[e] = registerAndCreateEdgeVert(idx[e], idx[(e + 1) % 3], it->second.pos, localFrac);
                        ++splitCount;
                    }
                }
            }

            if (splitCount == 0) {
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                if (hasTriEdge) newEdges.push_back(eFlag);
            } else if (splitCount == 1) {
                const int se = (splitVert[0] != kInvalidU32) ? 0 : ((splitVert[1] != kInvalidU32) ? 1 : 2);
                const u32 va = idx[se], vb = idx[(se + 1) % 3], vc = idx[(se + 2) % 3];
                const u32 vm = splitVert[se];
                newIndices.push_back(va); newIndices.push_back(vm); newIndices.push_back(vc);
                newIndices.push_back(vm); newIndices.push_back(vb); newIndices.push_back(vc);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
                if (hasTriEdge) { newEdges.push_back(0u); newEdges.push_back(0u); }
            } else if (splitCount == 2) {
                // Find the unsplit edge; the vertex opposite it is `lone`
                const int unsplitE = (splitVert[0] == kInvalidU32) ? 0 : ((splitVert[1] == kInvalidU32) ? 1 : 2);
                const int lone = (unsplitE + 2) % 3;
                const int iB   = (lone + 1) % 3;
                const int iC   = (lone + 2) % 3;
                const u32 v1   = splitVert[lone];           // on edge (lone -> iB)
                const u32 v2   = splitVert[(lone + 2) % 3]; // on edge (iC -> lone)
                newIndices.push_back(idx[lone]); newIndices.push_back(v1);       newIndices.push_back(v2);
                newIndices.push_back(v1);        newIndices.push_back(idx[iB]);  newIndices.push_back(idx[iC]);
                newIndices.push_back(v1);        newIndices.push_back(idx[iC]);  newIndices.push_back(v2);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); newMats.push_back(mSlot); }
                if (hasTriEdge) { newEdges.push_back(0u); newEdges.push_back(0u); newEdges.push_back(0u); }
            } else {
                // All 3 edges split -> 4 sub-triangles
                const u32 m01 = splitVert[0], m12 = splitVert[1], m20 = splitVert[2];
                newIndices.push_back(idx[0]); newIndices.push_back(m01);    newIndices.push_back(m20);
                newIndices.push_back(m01);    newIndices.push_back(idx[1]); newIndices.push_back(m12);
                newIndices.push_back(m20);    newIndices.push_back(m12);    newIndices.push_back(idx[2]);
                newIndices.push_back(m01);    newIndices.push_back(m12);    newIndices.push_back(m20);
                if (hasTriMats) {
                    newMats.push_back(mSlot); newMats.push_back(mSlot);
                    newMats.push_back(mSlot); newMats.push_back(mSlot);
                }
                if (hasTriEdge) {
                    newEdges.push_back(0u); newEdges.push_back(0u);
                    newEdges.push_back(0u); newEdges.push_back(0u);
                }
            }
        }

        mesh.indices = std::move(newIndices);
        if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
        if (hasTriEdge) mesh.triEdgeFlags   = std::move(newEdges);
    }

    const u32 afterTris = static_cast<u32>(mesh.indices.size() / 3);
    if (afterTris > beforeTris) {
        recomputeCreaseNormalsPreservingUvs(mesh);
    }
    return afterTris - beforeTris;
}

u32 meshLineCut(CanonicalMesh& mesh,
                std::span<const Vec3f> localPolyline,
                Vec3f viewDirLocal,
                bool visibleOnly) {
    if (mesh.indices.size() < 3 || localPolyline.size() < 2) return 0;
    const Vec3f vd = normalize(viewDirLocal);
    if (length(vd) < 1e-6f) return 0;

    std::vector<CutPlaneSegment> segs;
    segs.reserve(localPolyline.size() - 1);
    for (size_t i = 0; i + 1 < localPolyline.size(); ++i) {
        const Vec3f sA = localPolyline[i];
        const Vec3f sB = localPolyline[i + 1];
        const Vec3f sDir = sB - sA;
        const f32 sLen = length(sDir);
        if (sLen < 1e-6f) continue;
        const Vec3f planeN = normalize(cross(sDir, vd));
        if (length(planeN) < 1e-6f) continue;
        const Vec3f segAxis = sDir * (1.0f / sLen);
        CutPlaneSegment seg{};
        seg.planeOrigin  = sA;
        seg.planeNormal  = planeN;
        seg.startOrigin  = sA;
        seg.startNormal  = segAxis;
        seg.endOrigin    = sB;
        seg.endNormal    = segAxis * (-1.0f);
        seg.viewDirLocal = vd;
        seg.perspective  = false;
        seg.hasStartPt   = true;
        seg.startPtLocal = sA;
        seg.hasEndPt     = true;
        seg.endPtLocal   = sB;
        segs.push_back(seg);
    }
    return meshLineCutPlanes(mesh, segs, visibleOnly);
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

} // namespace frame::mesh_edit

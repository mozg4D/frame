#include "geometry/mesh_edit.hpp"

#include "geometry/cad_generators.hpp"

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

u32 deleteSelectedComponents(CanonicalMesh& mesh, ComponentSelection& sel, EditMode mode) {
    const size_t triCount = mesh.indices.size() / 3;
    if (!triCount || mode == EditMode::Object) return 0;
    const auto removed = [&] {
        if (mode == EditMode::Polygon)
            return componentRemovalMask(mesh.indices, nullptr, 0, mode, sel.faces, {});
        const auto topo = LogicalMeshTopology::build(mesh);
        return componentRemovalMask(mesh.indices, &topo.vertToLogical, topo.logicalVertexCount(),
                                    mode, sel.vertices, sel.edges);
    }();
    const auto deleted = static_cast<u32>(std::count(removed.begin(), removed.end(), u8{1}));
    if (!deleted) return 0;

    // Compact in original face order, including all optional face channels.
    auto compact = [&](auto& values, size_t stride = 1u) {
        if (values.size() != triCount * stride) { values.clear(); return; }
        size_t write = 0;
        for (size_t t = 0; t < triCount; ++t) {
            if (removed[t]) continue;
            for (size_t c = 0; c < stride; ++c) values[write++] = values[t * stride + c];
        }
        values.resize(write);
    };
    compact(mesh.indices, 3);
    compact(mesh.triMaterialIds);
    compact(mesh.triEdgeFlags);
    compact(mesh.triCellIds);
    compact(mesh.triCurvatureMask);
    mesh.vertexSoftWeights.clear();
    compactOrphanVertices(mesh);
    if (!mesh.indices.empty()) recomputeCreaseNormalsPreservingUvs(mesh);
    else mesh.recomputeBounds();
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
    u32 startU = kInvalidU32;
    for (const auto& he : allHalfEdges) {
        const EdgeKey ek = EdgeKey::make(he.from, he.to);
        if (edgeTriCount[ek] == 1u) {
            undirAdj[he.from].push_back(he.to);
            undirAdj[he.to].push_back(he.from);
            // Reversed boundary half-edge gives consistent outward winding for cap
            revOut[he.to].push_back(he.from);
            if (ek == boundaryEdge) startU = he.to;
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
    struct DirBoundaryEdge {
        u32 a = 0;
        u32 b = 0;
        u32 f0 = kInvalidU32;
    };
    std::unordered_map<EdgeKey, DirBoundaryEdge, EdgeKeyHash> dirEdges;
    dirEdges.reserve(selectedEdges.size());
    std::vector<DirBoundaryEdge> boundary;
    boundary.reserve(selectedEdges.size());
    for (const EdgeKey& ek : selectedEdges) {
        const auto it = std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek);
        if (it == topo.uniqueEdges.end()) return 0;
        const auto& tris = topo.edgeIncidentTris[static_cast<size_t>(it - topo.uniqueEdges.begin())];
        if (tris.size() != 1u) return 0;
        const u32 f0 = tris[0];
        const u32 ls[3] = {
            topo.vertToLogical[mesh.indices[f0 * 3 + 0]],
            topo.vertToLogical[mesh.indices[f0 * 3 + 1]],
            topo.vertToLogical[mesh.indices[f0 * 3 + 2]]
        };
        u32 da = ek.a, db = ek.b;
        for (int e = 0; e < 3; ++e) {
            if (EdgeKey::make(ls[e], ls[(e + 1) % 3]) == ek) {
                da = ls[e];
                db = ls[(e + 1) % 3];
                break;
            }
        }
        DirBoundaryEdge de{da, db, f0};
        dirEdges[ek] = de;
        boundary.push_back(de);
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

    std::vector<u8> used(boundary.size(), 0u);
    size_t remaining = boundary.size();
    struct Chain { std::vector<u32> verts; bool closed = false; };
    std::vector<Chain> chains;
    while (remaining > 0u) {
        size_t first = boundary.size();
        for (size_t i = 0; i < boundary.size(); ++i) {
            if (!used[i] && (inc[boundary[i].a].size() == 1u || inc[boundary[i].b].size() == 1u)) {
                first = i;
                break;
            }
        }
        if (first == boundary.size()) {
            for (size_t i = 0; i < boundary.size(); ++i) {
                if (!used[i]) { first = i; break; }
            }
        }
        const DirBoundaryEdge& fe = boundary[first];
        const u32 start = (inc[fe.a].size() == 1u) ? fe.a : ((inc[fe.b].size() == 1u) ? fe.b : fe.a);
        Chain ch;
        ch.verts.push_back(start);
        u32 cur = start;
        while (true) {
            size_t nextEdge = boundary.size();
            for (size_t idx : inc[cur]) {
                if (!used[idx]) { nextEdge = idx; break; }
            }
            if (nextEdge == boundary.size()) break;
            used[nextEdge] = 1u;
            --remaining;
            cur = (boundary[nextEdge].a == cur) ? boundary[nextEdge].b : boundary[nextEdge].a;
            if (cur == start) { ch.closed = true; break; }
            ch.verts.push_back(cur);
        }
        chains.push_back(std::move(ch));
    }

    if (chains.size() != 2 || chains[0].verts.size() != chains[1].verts.size() || chains[0].closed != chains[1].closed) {
        return 0;
    }
    std::unordered_set<u32> bSet(chains[1].verts.begin(), chains[1].verts.end());
    for (u32 v : chains[0].verts) {
        if (bSet.contains(v)) return 0;
    }
    auto A = chains[0].verts;
    const auto& B = chains[1].verts;
    const size_t n = A.size();
    if (n < 2) return 0;

    if (auto itA = dirEdges.find(EdgeKey::make(A[0], A[1])); itA != dirEdges.end() && itA->second.a == A[0]) {
        std::reverse(A.begin(), A.end());
    }

    std::vector<u32> bestB;
    f64 bestScore = std::numeric_limits<f64>::infinity();
    const size_t maxShift = chains[0].closed ? n : 1u;
    for (int strictPass = 0; strictPass < 2; ++strictPass) {
        const bool strict = (strictPass == 0);
        for (int revPass = 0; revPass < 2; ++revPass) {
            std::vector<u32> q = B;
            if (revPass == 1) std::reverse(q.begin(), q.end());
            for (size_t shift = 0; shift < maxShift; ++shift) {
                const u32 c0 = q[shift % n];
                const u32 c1 = q[(shift + 1u) % n];
                const auto itE = dirEdges.find(EdgeKey::make(c0, c1));
                if (itE == dirEdges.end()) continue;
                if (strict && itE->second.a != c0) continue;
                f64 cost = 0.0;
                for (size_t i = 0; i < n; ++i) {
                    const Vec3f pa = topo.logicalPositions[A[i]];
                    const Vec3f pb = topo.logicalPositions[q[(i + shift) % n]];
                    const f64 dx = static_cast<f64>(pa.x) - static_cast<f64>(pb.x);
                    const f64 dy = static_cast<f64>(pa.y) - static_cast<f64>(pb.y);
                    const f64 dz = static_cast<f64>(pa.z) - static_cast<f64>(pb.z);
                    cost += dx * dx + dy * dy + dz * dz;
                }
                if (cost < bestScore) {
                    bestScore = cost;
                    bestB.resize(n);
                    for (size_t i = 0; i < n; ++i) bestB[i] = q[(i + shift) % n];
                }
            }
        }
        if (!bestB.empty()) break;
    }
    if (bestB.empty()) return 0;

    std::unordered_map<u32, u32> vertAlias;
    vertAlias.reserve(n * 2u);
    for (const auto& de : boundary) {
        if (!vertAlias.contains(de.a)) vertAlias[de.a] = findAliasForLogicalInTri(mesh, topo, de.f0, de.a);
        if (!vertAlias.contains(de.b)) vertAlias[de.b] = findAliasForLogicalInTri(mesh, topo, de.f0, de.b);
    }
    auto aliasFor = [&](u32 lv) -> u32 {
        if (auto it = vertAlias.find(lv); it != vertAlias.end()) return it->second;
        return topo.logicalToAliases[lv][0];
    };

    const size_t triCountBefore = mesh.indices.size() / 3u;
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCountBefore);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCountBefore);
    const u32 srcTri = boundary[0].f0;
    const u16 bridgeMat = (hasTriMats && srcTri < mesh.triMaterialIds.size()) ? mesh.triMaterialIds[srcTri] : 0u;

    const size_t segCount = chains[0].closed ? n : (n - 1u);
    u32 totalAdded = 0u;
    for (size_t i = 0; i < segCount; ++i) {
        const size_t j = (i + 1u) % n;
        const u32 ai = aliasFor(A[i]), aj = aliasFor(A[j]);
        const u32 bi = aliasFor(bestB[i]), bj = aliasFor(bestB[j]);
        mesh.indices.push_back(ai); mesh.indices.push_back(aj); mesh.indices.push_back(bj);
        mesh.indices.push_back(ai); mesh.indices.push_back(bj); mesh.indices.push_back(bi);
        if (hasTriMats) { mesh.triMaterialIds.push_back(bridgeMat); mesh.triMaterialIds.push_back(bridgeMat); }
        if (hasTriEdge) { mesh.triEdgeFlags.push_back(0u); mesh.triEdgeFlags.push_back(0u); }
        totalAdded += 2u;
    }
    recomputeCreaseNormalsPreservingUvs(mesh);
    return totalAdded;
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

} // namespace frame::mesh_edit

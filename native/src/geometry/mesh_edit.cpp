#include "geometry/mesh_edit.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace frame::mesh_edit {

namespace {

f32 calcPosWeldEps(const CanonicalMesh& mesh) {
    const f32 r = std::max(mesh.sphere.r, 1e-3f);
    return std::max(r * 1e-5f, 1e-6f);
}

u64 quantizePosKey(Vec3f p, f32 invGrid) {
    const i64 qx = static_cast<i64>(std::llround(static_cast<f64>(p.x) * static_cast<f64>(invGrid)));
    const i64 qy = static_cast<i64>(std::llround(static_cast<f64>(p.y) * static_cast<f64>(invGrid)));
    const i64 qz = static_cast<i64>(std::llround(static_cast<f64>(p.z) * static_cast<f64>(invGrid)));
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
    const f32 invGrid = 1.0f / eps;

    std::unordered_map<u64, std::vector<u32>> buckets;
    buckets.reserve(vc);

    for (size_t v = 0; v < vc; ++v) {
        const Vec3f& p = mesh.positions[v];
        const u64 key = quantizePosKey(p, invGrid);
        u32 foundLog = kInvalidU32;
        if (auto it = buckets.find(key); it != buckets.end()) {
            for (u32 lid : it->second) {
                const Vec3f d = topo.logicalPositions[lid] - p;
                if (dot(d, d) <= eps * eps * 4.0f) {
                    foundLog = lid;
                    break;
                }
            }
        }
        if (foundLog == kInvalidU32) {
            foundLog = static_cast<u32>(topo.logicalPositions.size());
            topo.logicalPositions.push_back(p);
            topo.logicalToAliases.emplace_back();
            buckets[key].push_back(foundLog);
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
    Vec3d sum{0.0, 0.0, 0.0};
    for (u32 lv : verts) {
        const Vec3f p = topo.logicalPositions[lv];
        box.expand(p);
        sum = sum + Vec3d{p.x, p.y, p.z};
    }
    const Vec3d avgLocal = sum * (1.0 / static_cast<f64>(verts.size()));
    outPivotWorld = ownerWorld.transformPoint(avgLocal);
    if (outLocalBounds) *outLocalBounds = box;
    return true;
}

void recomputeCreaseNormalsPreservingUvs(CanonicalMesh& mesh) {
    const size_t triCount = mesh.indices.size() / 3;
    std::vector<Vec2f> cornerUvs;
    if (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size() && triCount > 0) {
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

u32 autoWeldSingleVertex(CanonicalMesh& mesh, u32 movedLogicalVert, f32 weldToleranceLocal) {
    LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    if (movedLogicalVert >= topo.logicalPositions.size()) return kInvalidU32;

    const f32 tol = (weldToleranceLocal > 0.0f)
                        ? weldToleranceLocal
                        : std::max(mesh.sphere.r * 0.015f, 1e-4f);
    const f32 tolSq = tol * tol;
    const Vec3f movedPos = topo.logicalPositions[movedLogicalVert];

    u32 targetLog = kInvalidU32;
    f32 bestDistSq = tolSq;
    for (u32 lv = 0; lv < topo.logicalPositions.size(); ++lv) {
        if (lv == movedLogicalVert) continue;
        const Vec3f d = topo.logicalPositions[lv] - movedPos;
        const f32 d2 = dot(d, d);
        if (d2 <= bestDistSq) {
            bestDistSq = d2;
            targetLog = lv;
        }
    }

    const f32 areaEpsSq = std::max(mesh.sphere.r * mesh.sphere.r * 1e-12f, 1e-14f);
    Vec3f stationaryPos = movedPos;
    if (targetLog != kInvalidU32) {
        // Snap all aliases of movedLogicalVert to the STATIONARY target vertex position (Frame contract!)
        stationaryPos = topo.logicalPositions[targetLog];
        for (u32 alias : topo.logicalToAliases[movedLogicalVert]) {
            mesh.positions[alias] = stationaryPos;
        }
    } else {
        // Handle exact bitwise coincidence (e.g. after Vertex Snap S) where LogicalMeshTopology already merged the positions:
        // verify whether any degenerate zero-area triangles were created!
        bool hasDegenerate = false;
        const size_t tcCheck = mesh.indices.size() / 3;
        for (size_t t = 0; t < tcCheck; ++t) {
            const Vec3f& p0 = mesh.positions[mesh.indices[t * 3 + 0]];
            const Vec3f& p1 = mesh.positions[mesh.indices[t * 3 + 1]];
            const Vec3f& p2 = mesh.positions[mesh.indices[t * 3 + 2]];
            const Vec3f c = cross(p1 - p0, p2 - p0);
            if (dot(c, c) <= areaEpsSq) { hasDegenerate = true; break; }
        }
        if (!hasDegenerate) return kInvalidU32;
    }

    // Remove degenerate / zero-area triangles (including collapsed edges where moved == target)
    const size_t triCount = mesh.indices.size() / 3;
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);

    std::vector<u32> newIndices;
    std::vector<u16> newTriMats;
    std::vector<u8>  newTriEdges;
    newIndices.reserve(mesh.indices.size());
    if (hasTriMats) newTriMats.reserve(triCount);
    if (hasTriEdge) newTriEdges.reserve(triCount);

    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];
        const Vec3f c = cross(mesh.positions[i1] - mesh.positions[i0], mesh.positions[i2] - mesh.positions[i0]);
        if (dot(c, c) <= areaEpsSq) continue;
        newIndices.push_back(i0);
        newIndices.push_back(i1);
        newIndices.push_back(i2);
        if (hasTriMats) newTriMats.push_back(mesh.triMaterialIds[t]);
        if (hasTriEdge) newTriEdges.push_back(mesh.triEdgeFlags[t]);
    }

    mesh.indices = std::move(newIndices);
    if (hasTriMats) mesh.triMaterialIds = std::move(newTriMats);
    if (hasTriEdge) mesh.triEdgeFlags   = std::move(newTriEdges);

    compactOrphanVertices(mesh);
    recomputeCreaseNormalsPreservingUvs(mesh);

    // Resolve the surviving destination logical vertex matching stationaryPos
    LogicalMeshTopology postTopo = LogicalMeshTopology::build(mesh);
    u32 bestPost = kInvalidU32;
    f32 bestD = 1e30f;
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
        mesh.recomputeBounds();
    }
    sel.clear();
    return deleted;
}

u32 extrudeSelectedFaces(CanonicalMesh& mesh,
                         ComponentSelection& sel,
                         f32 distance,
                         const Vec3f* customOffsetLocal) {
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

    // First preserve original base vertex indices for perimeter walls, and allocate extruded vertex per logical vertex
    std::unordered_map<u32, u32> logToExtrudedVert;
    std::unordered_map<u32, u32> logToBaseVert;

    for (u32 f : validSelFaces) {
        for (int c = 0; c < 3; ++c) {
            const u32 origV = mesh.indices[f * 3 + c];
            const u32 lv    = topo.vertToLogical[origV];
            if (!logToBaseVert.contains(lv)) {
                logToBaseVert[lv] = origV;
            }
            if (!logToExtrudedVert.contains(lv)) {
                const u32 newV = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(topo.logicalPositions[lv] + offset);
                if (hasNrm) mesh.normals.push_back(mesh.normals[origV]);
                if (hasUvs) mesh.uvs.push_back(mesh.uvs[origV]);
                if (hasEf)  mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[origV]);
                logToExtrudedVert[lv] = newV;
            }
            // Re-point the selected cap face to the extruded vertices (leaves non-selected neighbor faces anchored at base!)
            mesh.indices[f * 3 + c] = logToExtrudedVert[lv];
        }
    }

    // 4. Emit perimeter wall quads (2 triangles per boundary half-edge, outward CCW winding!)
    u32 addedTris = 0;
    for (const auto& bh : perimeter) {
        const u32 baseA = logToBaseVert[bh.logA];
        const u32 baseB = logToBaseVert[bh.logB];
        const u32 topA  = logToExtrudedVert[bh.logA];
        const u32 topB  = logToExtrudedVert[bh.logB];

        // Since cap edge runs A -> B in CCW, side wall going outward is (baseA, baseB, topB) and (baseA, topB, topA)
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

    // Recompute 44° crease normals preserving UVs and triangle ordering!
    recomputeCreaseNormalsPreservingUvs(mesh);
    // Selection stays on the extruded cap faces (same triangle indices!)
    return addedTris;
}

u32 extrudeSelectedEdges(CanonicalMesh& mesh, ComponentSelection& sel, Vec3f offsetLocal) {
    if (mesh.positions.empty() || sel.edges.empty()) return 0;

    LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const bool hasUvs     = (mesh.uvs.size() == mesh.positions.size());
    const bool hasNrm     = (mesh.normals.size() == mesh.positions.size());
    const bool hasEf      = (mesh.vertexEdgeFlags.size() == mesh.positions.size());
    const size_t triCount = mesh.indices.size() / 3;
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasTriEdge = (mesh.triEdgeFlags.size() == triCount);

    std::unordered_map<u32, u32> logToNewVert;
    auto getNewVert = [&](u32 lv) -> u32 {
        if (auto it = logToNewVert.find(lv); it != logToNewVert.end()) return it->second;
        const u32 origV = topo.logicalToAliases[lv].front();
        const u32 nv = static_cast<u32>(mesh.positions.size());
        mesh.positions.push_back(topo.logicalPositions[lv] + offsetLocal);
        if (hasNrm) mesh.normals.push_back(mesh.normals[origV]);
        if (hasUvs) mesh.uvs.push_back(mesh.uvs[origV]);
        if (hasEf)  mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[origV]);
        logToNewVert[lv] = nv;
        return nv;
    };

    std::vector<std::pair<Vec3f, Vec3f>> newFrontierPos;
    u32 addedTris = 0;

    for (const EdgeKey& ek : sel.edges) {
        if (ek.a >= topo.logicalPositions.size() || ek.b >= topo.logicalPositions.size()) continue;
        const u32 bA = topo.logicalToAliases[ek.a].front();
        const u32 bB = topo.logicalToAliases[ek.b].front();
        const u32 tA = getNewVert(ek.a);
        const u32 tB = getNewVert(ek.b);

        mesh.indices.push_back(bA); mesh.indices.push_back(bB); mesh.indices.push_back(tB);
        mesh.indices.push_back(bA); mesh.indices.push_back(tB); mesh.indices.push_back(tA);
        if (hasTriMats) {
            mesh.triMaterialIds.push_back(0u);
            mesh.triMaterialIds.push_back(0u);
        }
        if (hasTriEdge) {
            mesh.triEdgeFlags.push_back(0u);
            mesh.triEdgeFlags.push_back(0u);
        }
        newFrontierPos.push_back({mesh.positions[tA], mesh.positions[tB]});
        addedTris += 2u;
    }

    if (addedTris > 0) {
        recomputeCreaseNormalsPreservingUvs(mesh);
        // Update edge selection to the newly extruded frontier edges
        LogicalMeshTopology postTopo = LogicalMeshTopology::build(mesh);
        sel.edges.clear();
        auto findLog = [&](Vec3f p) -> u32 {
            u32 best = 0; f32 bd = 1e30f;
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
    }
    return addedTris;
}

bool connectMeshes(std::span<const ConnectSource> sources, CanonicalMesh& outMesh) {
    outMesh = CanonicalMesh{};
    outMesh.name = "ConnectedMesh";

    bool anyValid = false;
    bool allHaveUv = true;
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

    for (const auto& src : sources) {
        if (!src.mesh || src.mesh->positions.empty() || src.mesh->indices.size() < 3) continue;
        anyValid = true;
        if (!src.mesh->hasAuthoredUv || src.mesh->uvs.size() != src.mesh->positions.size()) allHaveUv = false;
    }
    if (!anyValid) return false;

    std::vector<Vec2f> cornerUvs;
    bool useMultiMat = false;
    for (const auto& src : sources) {
        if (!src.mesh) continue;
        if (!src.mesh->materialPalette.empty() || src.baseMaterialId != kInvalidU32) useMultiMat = true;
    }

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
        const bool srcHasTriMats = (m.triMaterialIds.size() == triCount) && !m.materialPalette.empty();
        const u16 baseSlot = useMultiMat ? registerMatSlot(src.baseMaterialId) : 0u;

        for (size_t t = 0; t < triCount; ++t) {
            u32 i0 = vBase + m.indices[t * 3 + 0];
            u32 i1 = vBase + m.indices[t * 3 + 1];
            u32 i2 = vBase + m.indices[t * 3 + 2];
            if (flipWinding) std::swap(i1, i2);
            outMesh.indices.push_back(i0);
            outMesh.indices.push_back(i1);
            outMesh.indices.push_back(i2);

            if (allHaveUv) {
                const u32 c0 = m.indices[t * 3 + 0];
                const u32 c1 = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                const u32 c2 = m.indices[t * 3 + (flipWinding ? 1 : 2)];
                cornerUvs.push_back(m.uvs[c0]);
                cornerUvs.push_back(m.uvs[c1]);
                cornerUvs.push_back(m.uvs[c2]);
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
    }

    outMesh.hasAuthoredUv = allHaveUv && !cornerUvs.empty();
    outMesh.computeCreaseNormals(outMesh.hasAuthoredUv ? std::span<const Vec2f>(cornerUvs) : std::span<const Vec2f>{});
    outMesh.recomputeBounds();
    return true;
}

} // namespace frame::mesh_edit

#include "geometry/mesh_edit.hpp"

#include "geometry/cad_generators.hpp"

#include <algorithm>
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

u32 autoWeldSingleVertex(CanonicalMesh& mesh, u32 movedLogicalVert, f32 weldToleranceLocal) {
    LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    if (movedLogicalVert >= topo.logicalPositions.size()) return kInvalidU32;

    const Vec3f movedPos = topo.logicalPositions[movedLogicalVert];
    const f32 coordMag = std::max({std::abs(movedPos.x), std::abs(movedPos.y), std::abs(movedPos.z), 1.0f});
    // Coordinate-relative Float32 weld tolerance (matches Frame contract across mm..km coordinates)
    const f32 tol = (weldToleranceLocal > 0.0f)
                        ? weldToleranceLocal
                        : std::max({mesh.sphere.r * 0.015f, coordMag * 1e-4f, 1e-5f});
    const f32 tolSq = tol * tol;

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

    // First preserve original base vertex indices for perimeter walls, and allocate extruded vertex per original shading/UV alias
    std::unordered_map<u32, u32> origToExtrudedVert;
    std::unordered_map<u32, u32> logToExtrudedVert;
    std::unordered_map<u32, u32> logToBaseVert;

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
            } else {
                newV = itExt->second;
            }
            if (!logToExtrudedVert.contains(lv)) {
                logToExtrudedVert[lv] = newV;
            }
            // Re-point the selected cap face to the extruded alias vertex (preserves distinct cap UV seams!)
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
        // Derive consistent winding from the incident face half-edge (opposite direction so shared edge cancels!)
        u32 dirA = ek.a;
        u32 dirB = ek.b;
        const auto itEdge = std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek);
        if (itEdge != topo.uniqueEdges.end()) {
            const auto& inc = topo.edgeIncidentTris[static_cast<size_t>(itEdge - topo.uniqueEdges.begin())];
            if (!inc.empty()) {
                const u32 ti = inc[0];
                const u32 ls[3] = {
                    topo.vertToLogical[mesh.indices[ti * 3 + 0]],
                    topo.vertToLogical[mesh.indices[ti * 3 + 1]],
                    topo.vertToLogical[mesh.indices[ti * 3 + 2]]
                };
                for (int e = 0; e < 3; ++e) {
                    const u32 u = ls[e];
                    const u32 v = ls[(e + 1) % 3];
                    if (EdgeKey::make(u, v) == ek) {
                        // Incident face runs u -> v; emit extruded quad with base edge v -> u for coherent winding!
                        dirA = v;
                        dirB = u;
                        break;
                    }
                }
            }
        }
        const u32 bA = topo.logicalToAliases[dirA].front();
        const u32 bB = topo.logicalToAliases[dirB].front();
        const u32 tA = getNewVert(dirA);
        const u32 tB = getNewVert(dirB);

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

bool hasBoundaryHole(const CanonicalMesh& mesh) {
    if (mesh.indices.size() < 3) return false;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const size_t triCount = mesh.indices.size() / 3;
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeTriCount;
    edgeTriCount.reserve(triCount * 2);
    for (size_t t = 0; t < triCount; ++t) {
        const u32 lv[3] = {
            topo.vertToLogical[mesh.indices[t * 3 + 0]],
            topo.vertToLogical[mesh.indices[t * 3 + 1]],
            topo.vertToLogical[mesh.indices[t * 3 + 2]]
        };
        for (int e = 0; e < 3; ++e) {
            const u32 u = lv[e], v = lv[(e + 1) % 3];
            if (u != v) ++edgeTriCount[EdgeKey::make(u, v)];
        }
    }
    for (const auto& [ek, cnt] : edgeTriCount) {
        (void)ek;
        if (cnt == 1u) return true;
    }
    return false;
}

u32 closeBoundaryHole(CanonicalMesh& mesh, EdgeKey boundaryEdge) {
    if (mesh.indices.size() < 3) return 0;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    const size_t triCount = mesh.indices.size() / 3;

    // Collect directed half-edges on open boundary (edges with exactly 1 incident triangle!)
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeTriCount;
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeIncidentTri;
    struct DirEdge { u32 from, to; u32 tri; };
    std::vector<DirEdge> allHalfEdges;
    allHalfEdges.reserve(triCount * 3);
    for (size_t t = 0; t < triCount; ++t) {
        const u32 lv[3] = {
            topo.vertToLogical[mesh.indices[t * 3 + 0]],
            topo.vertToLogical[mesh.indices[t * 3 + 1]],
            topo.vertToLogical[mesh.indices[t * 3 + 2]]
        };
        for (int e = 0; e < 3; ++e) {
            const u32 u = lv[e], v = lv[(e + 1) % 3];
            const EdgeKey ek = EdgeKey::make(u, v);
            ++edgeTriCount[ek];
            edgeIncidentTri[ek] = static_cast<u32>(t);
            allHalfEdges.push_back({u, v, static_cast<u32>(t)});
        }
    }

    auto seedIt = edgeTriCount.find(boundaryEdge);
    if (seedIt == edgeTriCount.end() || seedIt->second != 1u) return 0;

    // Build boundary-next map (reversed relative to existing face so cap gets outward winding!)
    std::unordered_map<u32, std::vector<u32>> nextOf;
    u32 startU = kInvalidU32, startV = kInvalidU32;
    for (const auto& he : allHalfEdges) {
        const EdgeKey ek = EdgeKey::make(he.from, he.to);
        if (edgeTriCount[ek] == 1u) {
            // Reversed boundary edge: he.to -> he.from closes the hole with consistent outward orientation!
            nextOf[he.to].push_back(he.from);
            if (ek == boundaryEdge) { startU = he.to; startV = he.from; }
        }
    }
    if (startU == kInvalidU32) return 0;

    // Walk closed simple boundary loop
    std::vector<u32> loop{startU, startV};
    std::unordered_set<u32> visited{startU, startV};
    u32 cur = startV;
    while (loop.size() < 4096) {
        auto it = nextOf.find(cur);
        if (it == nextOf.end() || it->second.empty()) return 0;
        bool closed = false;
        u32 nextV = kInvalidU32;
        for (u32 cand : it->second) {
            if (cand == startU && loop.size() >= 3) { closed = true; break; }
            if (!visited.count(cand)) { nextV = cand; break; }
        }
        if (closed) break;
        if (nextV == kInvalidU32) return 0;
        loop.push_back(nextV);
        visited.insert(nextV);
        cur = nextV;
    }
    if (loop.size() < 3) return 0;

    // Best-fit plane via Newell normal -> 2D ear-clipping triangulation
    Vec3d nAcc{0, 0, 0};
    for (size_t i = 0; i < loop.size(); ++i) {
        const Vec3f& a = topo.logicalPositions[loop[i]];
        const Vec3f& b = topo.logicalPositions[loop[(i + 1) % loop.size()]];
        nAcc.x += static_cast<f64>(a.y - b.y) * static_cast<f64>(a.z + b.z);
        nAcc.y += static_cast<f64>(a.z - b.z) * static_cast<f64>(a.x + b.x);
        nAcc.z += static_cast<f64>(a.x - b.x) * static_cast<f64>(a.y + b.y);
    }
    const Vec3d capN = normalize(nAcc);
    if (length(capN) < 1e-9) return 0;
    const Vec3d axU = normalize(std::abs(capN.x) < 0.8 ? cross(capN, {1, 0, 0}) : cross(capN, {0, 1, 0}));
    const Vec3d axV = cross(capN, axU);
    const Vec3d orig{topo.logicalPositions[loop[0]].x, topo.logicalPositions[loop[0]].y, topo.logicalPositions[loop[0]].z};

    std::vector<Vec2d> poly2D(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) {
        const Vec3f& p = topo.logicalPositions[loop[i]];
        const Vec3d d{p.x - orig.x, p.y - orig.y, p.z - orig.z};
        poly2D[i] = {dot(d, axU), dot(d, axV)};
    }

    std::vector<Vec2d> outV;
    std::vector<u32> outT;
    if (!cad::triangulatePolygons2D({poly2D}, outV, outT) || outT.size() < 3) return 0;

    const u32 addedTris = static_cast<u32>(outT.size() / 3);
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasUv = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());

    // Inherit dominant material slot from boundary faces surrounding the hole (prefer seed edge on ties).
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

    std::vector<u32> aliasForLoop(loop.size());
    for (size_t i = 0; i < loop.size(); ++i) {
        const u32 lv = loop[i];
        aliasForLoop[i] = topo.logicalToAliases[lv][0];
    }

    // Verify winding of first cap triangle aligns with capN
    const Vec3f& pa = mesh.positions[aliasForLoop[outT[0]]];
    const Vec3f& pb = mesh.positions[aliasForLoop[outT[1]]];
    const Vec3f& pc = mesh.positions[aliasForLoop[outT[2]]];
    const Vec3f triN = cross(pb - pa, pc - pa);
    const bool flipCap = (triN.x * capN.x + triN.y * capN.y + triN.z * capN.z) < 0.0;

    for (size_t t = 0; t + 2 < outT.size(); t += 3) {
        const u32 l0 = loop[outT[t + 0]];
        const u32 l1 = loop[outT[t + (flipCap ? 2 : 1)]];
        const u32 l2 = loop[outT[t + (flipCap ? 1 : 2)]];
        const u32 i0 = aliasForLoop[outT[t + 0]];
        const u32 i1 = aliasForLoop[outT[t + (flipCap ? 2 : 1)]];
        const u32 i2 = aliasForLoop[outT[t + (flipCap ? 1 : 2)]];
        mesh.indices.push_back(i0);
        mesh.indices.push_back(i1);
        mesh.indices.push_back(i2);
        if (hasTriMats) {
            u16 capMat = defaultCapMat;
            const EdgeKey triEdges[3] = {EdgeKey::make(l0, l1), EdgeKey::make(l1, l2), EdgeKey::make(l2, l0)};
            for (const EdgeKey& ek : triEdges) {
                if (auto it = boundaryEdgeMat.find(ek); it != boundaryEdgeMat.end()) { capMat = it->second; break; }
            }
            mesh.triMaterialIds.push_back(capMat);
        }
    }
    (void)hasUv;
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

    const size_t triCount = mesh.indices.size() / 3;
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const u16 bridgeMat = (hasTriMats && incA[0] < mesh.triMaterialIds.size()) ? mesh.triMaterialIds[incA[0]] : 0u;

    // Adjoining boundary edges sharing 1 vertex -> emit 1 coherent triangle!
    const bool shareVert = (edgeA.a == edgeB.a || edgeA.a == edgeB.b || edgeA.b == edgeB.a || edgeA.b == edgeB.b);
    if (shareVert) {
        const u32 third = (bU == aU || bU == aV) ? bV : bU;
        if (third == aU || third == aV) return 0;
        const u32 va0 = topo.logicalToAliases[aV][0];
        const u32 va1 = topo.logicalToAliases[aU][0];
        const u32 vt  = topo.logicalToAliases[third][0];
        mesh.indices.push_back(va0); mesh.indices.push_back(va1); mesh.indices.push_back(vt);
        if (hasTriMats) mesh.triMaterialIds.push_back(bridgeMat);
        recomputeCreaseNormalsPreservingUvs(mesh);
        return 1u;
    }

    // Incident face A runs aU -> aV; bridge must run opposite: aV -> aU.
    // Incident face B runs bU -> bV; bridge must run opposite: bV -> bU.
    // So the coherent quad loop is (aV -> aU -> bV -> bU), connecting aU-bV and aV-bU!
    const Vec3f paU = topo.logicalPositions[aU], paV = topo.logicalPositions[aV];
    const Vec3f pbU = topo.logicalPositions[bU], pbV = topo.logicalPositions[bV];
    const f32 dCoherent = length(paU - pbV) + length(paV - pbU);
    const f32 dSwapped  = length(paU - pbU) + length(paV - pbV);

    const u32 va0 = topo.logicalToAliases[aV][0];
    const u32 va1 = topo.logicalToAliases[aU][0];
    u32 vb0 = topo.logicalToAliases[bV][0];
    u32 vb1 = topo.logicalToAliases[bU][0];
    if (dSwapped + 1e-5f < dCoherent * 0.95f) {
        // Fallback if the two input faces themselves have opposing orientation (avoid bow-tie twist)
        std::swap(vb0, vb1);
    }

    mesh.indices.push_back(va0); mesh.indices.push_back(va1); mesh.indices.push_back(vb0);
    mesh.indices.push_back(va0); mesh.indices.push_back(vb0); mesh.indices.push_back(vb1);
    if (hasTriMats) {
        mesh.triMaterialIds.push_back(bridgeMat);
        mesh.triMaterialIds.push_back(bridgeMat);
    }
    recomputeCreaseNormalsPreservingUvs(mesh);
    return 2u;
}

std::vector<EdgeKey> selectEdgeLoop(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, EdgeKey seedEdge) {
    std::vector<EdgeKey> loop{seedEdge};
    const u32 nVerts = topo.logicalVertexCount();
    if (seedEdge.a >= nVerts || seedEdge.b >= nVerts) return loop;

    // Build vertex -> incident edges adjacency
    std::vector<std::vector<u32>> vEdges(nVerts);
    for (u32 ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
        vEdges[topo.uniqueEdges[ei].a].push_back(ei);
        vEdges[topo.uniqueEdges[ei].b].push_back(ei);
    }

    std::unordered_set<EdgeKey, EdgeKeyHash> visited{seedEdge};
    auto walk = [&](u32 fromV, u32 curV) {
        for (u32 step = 0; step < 512; ++step) {
            const Vec3f dirIn = normalize(topo.logicalPositions[curV] - topo.logicalPositions[fromV]);
            f32 bestDot = 0.55f; // Require smooth continuation (< ~56 deg turn)
            EdgeKey bestEdge{};
            u32 bestNextV = kInvalidU32;
            for (u32 ei : vEdges[curV]) {
                const EdgeKey& cand = topo.uniqueEdges[ei];
                if (visited.count(cand)) continue;
                const u32 other = (cand.a == curV) ? cand.b : cand.a;
                const Vec3f dirOut = normalize(topo.logicalPositions[other] - topo.logicalPositions[curV]);
                const f32 dp = dot(dirIn, dirOut);
                if (dp > bestDot) {
                    bestDot = dp;
                    bestEdge = cand;
                    bestNextV = other;
                }
            }
            if (bestNextV == kInvalidU32) break;
            visited.insert(bestEdge);
            loop.push_back(bestEdge);
            fromV = curV;
            curV  = bestNextV;
        }
    };

    walk(seedEdge.a, seedEdge.b);
    walk(seedEdge.b, seedEdge.a);
    (void)mesh;
    return loop;
}

std::vector<u32> selectConnectedIsland(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, u32 seedTri) {
    std::vector<u32> out;
    const u32 triCount = static_cast<u32>(mesh.indices.size() / 3);
    if (seedTri >= triCount) return out;

    // Map EdgeKey -> index in topo.uniqueEdges
    std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeIdxMap;
    edgeIdxMap.reserve(topo.uniqueEdges.size());
    for (u32 i = 0; i < topo.uniqueEdges.size(); ++i) edgeIdxMap.emplace(topo.uniqueEdges[i], i);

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
        for (int e = 0; e < 3; ++e) {
            auto it = edgeIdxMap.find(EdgeKey::make(lv[e], lv[(e + 1) % 3]));
            if (it == edgeIdxMap.end()) continue;
            for (u32 nbTri : topo.edgeIncidentTris[it->second]) {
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
                                             f32 radius) {
    const u32 nv = topo.logicalVertexCount();
    std::vector<f32> weights(nv, 0.0f);
    if (nv == 0 || seedLogicalVerts.empty()) return weights;
    if (radius <= 1e-6f) {
        for (u32 v : seedLogicalVerts) if (v < nv) weights[v] = 1.0f;
        return weights;
    }

    std::vector<std::vector<std::pair<u32, f32>>> adj(nv);
    for (const auto& e : topo.uniqueEdges) {
        const f32 len = length(topo.logicalPositions[e.b] - topo.logicalPositions[e.a]);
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
            // Smooth C1 cosine falloff (1 at center -> 0 at radius)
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
    recomputeCreaseNormalsPreservingUvs(mesh);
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
    const bool hasUv      = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());

    const u32 i0 = mesh.indices[triIdx * 3 + 0];
    const u32 i1 = mesh.indices[triIdx * 3 + 1];
    const u32 i2 = mesh.indices[triIdx * 3 + 2];
    const Vec3f p[3] = {mesh.positions[i0], mesh.positions[i1], mesh.positions[i2]};
    const u32 lv[3]  = {topo.vertToLogical[i0], topo.vertToLogical[i1], topo.vertToLogical[i2]};

    // Check closest edge on triangle
    f32 bestEdgeDist = 1e30f;
    int bestEdge = 0;
    f32 bestEdgeT = 0.5f;
    Vec3f bestEdgePt = hitLocal;
    for (int e = 0; e < 3; ++e) {
        const Vec3f a = p[e], b = p[(e + 1) % 3];
        const Vec3f ab = b - a;
        const f32 ab2 = dot(ab, ab);
        const f32 t = ab2 > 1e-12f ? std::clamp(dot(hitLocal - a, ab) / ab2, 0.05f, 0.95f) : 0.5f;
        const Vec3f proj = a + ab * t;
        const f32 d = length(hitLocal - proj);
        if (d < bestEdgeDist) { bestEdgeDist = d; bestEdge = e; bestEdgeT = t; bestEdgePt = proj; }
    }

    const bool doEdgeSplit = snapToEdge;

    if (doEdgeSplit) {
        const EdgeKey targetEk = EdgeKey::make(lv[bestEdge], lv[(bestEdge + 1) % 3]);
        const u32 newV = static_cast<u32>(mesh.positions.size());
        mesh.positions.push_back(bestEdgePt);
        if (hasUv) {
            const Vec2f uvA = mesh.uvs[mesh.indices[triIdx * 3 + bestEdge]];
            const Vec2f uvB = mesh.uvs[mesh.indices[triIdx * 3 + ((bestEdge + 1) % 3)]];
            mesh.uvs.push_back({uvA.x + (uvB.x - uvA.x) * bestEdgeT, uvA.y + (uvB.y - uvA.y) * bestEdgeT});
        }
        std::vector<u32> newIndices;
        std::vector<u16> newMats;
        newIndices.reserve(mesh.indices.size() + 12);
        if (hasTriMats) newMats.reserve(triCount + 4);

        for (size_t t = 0; t < triCount; ++t) {
            const u32 ci[3] = {mesh.indices[t * 3 + 0], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
            const u32 cl[3] = {topo.vertToLogical[ci[0]], topo.vertToLogical[ci[1]], topo.vertToLogical[ci[2]]};
            int matchE = -1;
            for (int e = 0; e < 3; ++e) {
                if (EdgeKey::make(cl[e], cl[(e + 1) % 3]) == targetEk) { matchE = e; break; }
            }
            const u16 mSlot = hasTriMats ? mesh.triMaterialIds[t] : 0u;
            if (matchE >= 0) {
                const u32 va = ci[matchE], vb = ci[(matchE + 1) % 3], vc = ci[(matchE + 2) % 3];
                newIndices.push_back(va); newIndices.push_back(newV); newIndices.push_back(vc);
                newIndices.push_back(newV); newIndices.push_back(vb); newIndices.push_back(vc);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
            } else {
                newIndices.push_back(ci[0]); newIndices.push_back(ci[1]); newIndices.push_back(ci[2]);
                if (hasTriMats) newMats.push_back(mSlot);
            }
        }
        mesh.indices = std::move(newIndices);
        if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
    } else {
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
        mesh.indices[triIdx * 3 + 2] = newV; // (i0, i1, newV)
        mesh.indices.push_back(i1); mesh.indices.push_back(i2); mesh.indices.push_back(newV);
        mesh.indices.push_back(i2); mesh.indices.push_back(i0); mesh.indices.push_back(newV);
        if (hasTriMats) { mesh.triMaterialIds.push_back(mSlot); mesh.triMaterialIds.push_back(mSlot); }
    }

    recomputeCreaseNormalsPreservingUvs(mesh);
    const LogicalMeshTopology afterTopo = LogicalMeshTopology::build(mesh);
    // Find closest logical vertex to inserted point
    f32 bestD = 1e30f;
    outNewLogicalVert = 0;
    const Vec3f targetPt = doEdgeSplit ? bestEdgePt : hitLocal;
    for (u32 i = 0; i < afterTopo.logicalVertexCount(); ++i) {
        const f32 d = length(afterTopo.logicalPositions[i] - targetPt);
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
    if (triCount == 0 || lvA == lvB || !std::isfinite(t) || t <= 1e-5f || t >= 1.0f - 1e-5f) return false;
    const LogicalMeshTopology topo = LogicalMeshTopology::build(mesh);
    if (lvA >= topo.logicalVertexCount() || lvB >= topo.logicalVertexCount()) return false;

    const EdgeKey targetEk = EdgeKey::make(lvA, lvB);
    bool foundEdge = false;
    for (const EdgeKey& ek : topo.uniqueEdges) {
        if (ek == targetEk) { foundEdge = true; break; }
    }
    if (!foundEdge) return false;

    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
    const bool hasUv      = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());
    const Vec3f pA = topo.logicalPositions[lvA];
    const Vec3f pB = topo.logicalPositions[lvB];
    const Vec3f newPt = pA + (pB - pA) * t;

    std::vector<u32> newIndices;
    std::vector<u16> newMats;
    newIndices.reserve(mesh.indices.size() + 12);
    if (hasTriMats) newMats.reserve(triCount + 4);

    u32 sharedNewV = kInvalidU32;
    for (size_t ti = 0; ti < triCount; ++ti) {
        const u32 ci[3] = {mesh.indices[ti * 3 + 0], mesh.indices[ti * 3 + 1], mesh.indices[ti * 3 + 2]};
        const u32 cl[3] = {topo.vertToLogical[ci[0]], topo.vertToLogical[ci[1]], topo.vertToLogical[ci[2]]};
        int matchE = -1;
        for (int e = 0; e < 3; ++e) {
            if (EdgeKey::make(cl[e], cl[(e + 1) % 3]) == targetEk) { matchE = e; break; }
        }
        const u16 mSlot = hasTriMats ? mesh.triMaterialIds[ti] : 0u;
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
        } else {
            newIndices.push_back(ci[0]); newIndices.push_back(ci[1]); newIndices.push_back(ci[2]);
            if (hasTriMats) newMats.push_back(mSlot);
        }
    }

    mesh.indices = std::move(newIndices);
    if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
    recomputeCreaseNormalsPreservingUvs(mesh);

    const LogicalMeshTopology afterTopo = LogicalMeshTopology::build(mesh);
    f32 bestD = 1e30f;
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
                      std::span<const u32> allowedFaces) {
    if (mesh.indices.size() < 3 || segments.empty()) return 0;
    const u32 beforeTris = static_cast<u32>(mesh.indices.size() / 3);
    const bool hasUv = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());

    std::unordered_set<u32> allowedSet;
    const bool restrictFaces = !allowedFaces.empty();
    if (restrictFaces) {
        allowedSet.reserve(allowedFaces.size());
        for (u32 fi : allowedFaces) allowedSet.insert(fi);
    }

    for (const CutPlaneSegment& seg : segments) {
        const Vec3f planeN = normalize(seg.planeNormal);
        if (length(planeN) < 1e-6f) continue;

        const size_t triCount = mesh.indices.size() / 3;
        const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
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

        std::unordered_map<EdgeKey, u32, EdgeKeyHash> edgeCutVert;
        auto getOrCreateEdgeVert = [&](u32 ia, u32 ib, Vec3f cutPt, f32 frac) -> u32 {
            if (!hasUv) {
                const EdgeKey ek = EdgeKey::make(topo.vertToLogical[ia], topo.vertToLogical[ib]);
                if (auto it = edgeCutVert.find(ek); it != edgeCutVert.end()) return it->second;
                const u32 v = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(cutPt);
                edgeCutVert.emplace(ek, v);
                return v;
            }
            const u32 v = static_cast<u32>(mesh.positions.size());
            mesh.positions.push_back(cutPt);
            mesh.uvs.push_back(mesh.uvs[ia] + (mesh.uvs[ib] - mesh.uvs[ia]) * frac);
            return v;
        };

        std::vector<u32> newIndices;
        std::vector<u16> newMats;
        newIndices.reserve(mesh.indices.size() * 2);
        if (hasTriMats) newMats.reserve(triCount * 2);

        for (size_t t = 0; t < triCount; ++t) {
            const u32 idx[3] = {mesh.indices[t * 3 + 0], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
            const Vec3f p[3] = {mesh.positions[idx[0]], mesh.positions[idx[1]], mesh.positions[idx[2]]};
            const u16 mSlot  = hasTriMats ? mesh.triMaterialIds[t] : 0u;

            if (restrictFaces && !allowedSet.contains(static_cast<u32>(t))) {
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                continue;
            }

            if (visibleOnly) {
                const Vec3f fn = cross(p[1] - p[0], p[2] - p[0]);
                const Vec3f cen = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
                const Vec3f vd = seg.perspective ? normalize(cen - seg.eyeLocal) : seg.viewDirLocal;
                if (dot(fn, vd) >= 0.0f) {
                    newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                    if (hasTriMats) newMats.push_back(mSlot);
                    continue;
                }
            }

            const f32 sd[3] = {
                dot(p[0] - seg.planeOrigin, planeN),
                dot(p[1] - seg.planeOrigin, planeN),
                dot(p[2] - seg.planeOrigin, planeN)
            };
            const f32 eps = 1e-6f;
            int posC = 0, negC = 0, zeroIdx = -1;
            for (int k = 0; k < 3; ++k) {
                if (sd[k] > eps) ++posC;
                else if (sd[k] < -eps) ++negC;
                else zeroIdx = k;
            }
            if (posC == 0 || negC == 0) {
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                continue;
            }

            if (posC == 1 && negC == 1 && zeroIdx >= 0) {
                // Cut plane passes through vertex zeroIdx and splits opposite edge (iB, iC) into 2 triangles
                const int iB = (zeroIdx + 1) % 3, iC = (zeroIdx + 2) % 3;
                const f32 tCut = sd[iB] / (sd[iB] - sd[iC]);
                const Vec3f cutP = p[iB] + (p[iC] - p[iB]) * tCut;
                if (!segmentOverlapsClip(p[zeroIdx], cutP) ||
                    (visibleOnly && isPointOccluded((p[zeroIdx] + cutP) * 0.5f, t))) {
                    newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                    if (hasTriMats) newMats.push_back(mSlot);
                    continue;
                }
                const u32 vm = getOrCreateEdgeVert(idx[iB], idx[iC], cutP, tCut);
                newIndices.push_back(idx[zeroIdx]); newIndices.push_back(idx[iB]); newIndices.push_back(vm);
                newIndices.push_back(idx[zeroIdx]); newIndices.push_back(vm);      newIndices.push_back(idx[iC]);
                if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); }
                continue;
            }

            // Standard 1-vs-2 split -> 3 triangles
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
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                continue;
            }

            const u32 v1 = getOrCreateEdgeVert(idx[lone], idx[iB], cutP1, t1);
            const u32 v2 = getOrCreateEdgeVert(idx[lone], idx[iC], cutP2, t2);
            newIndices.push_back(idx[lone]); newIndices.push_back(v1);       newIndices.push_back(v2);
            newIndices.push_back(v1);        newIndices.push_back(idx[iB]);  newIndices.push_back(idx[iC]);
            newIndices.push_back(v1);        newIndices.push_back(idx[iC]);  newIndices.push_back(v2);
            if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); newMats.push_back(mSlot); }
        }

        mesh.indices = std::move(newIndices);
        if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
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

    const u32 beforeTris = static_cast<u32>(mesh.indices.size() / 3);
    const bool hasUv = (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size());

    for (size_t seg = 0; seg + 1 < localPolyline.size(); ++seg) {
        const Vec3f sA = localPolyline[seg];
        const Vec3f sB = localPolyline[seg + 1];
        const Vec3f sDir = sB - sA;
        const f32 sLen = length(sDir);
        if (sLen < 1e-6f) continue;
        const Vec3f planeN = normalize(cross(sDir, vd));
        if (length(planeN) < 1e-6f) continue;
        const Vec3f segAxis = sDir * (1.0f / sLen);

        const size_t triCount = mesh.indices.size() / 3;
        const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);
        std::vector<u32> newIndices;
        std::vector<u16> newMats;
        newIndices.reserve(mesh.indices.size() * 2);
        if (hasTriMats) newMats.reserve(triCount * 2);

        // Precompute triangle AABBs when visibleOnly is enabled for exact ray-occluder filtering
        // (prevents cutting front-facing triangles that are occluded behind closer solid walls!)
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
        const Vec3f toCamDir = vd * (-1.0f);
        auto isPointOccludedTowardCam = [&](Vec3f pt, size_t selfTri) -> bool {
            for (size_t k = 0; k < triCount; ++k) {
                if (k == selfTri) continue;
                // Quick ray-slab rejection along toCamDir
                const TriBox& tb = triBoxes[k];
                f32 tMin = 1e-4f, tMax = 1e30f;
                const f32 o[3] = {pt.x, pt.y, pt.z};
                const f32 d[3] = {toCamDir.x, toCamDir.y, toCamDir.z};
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
                const Vec3f h = cross(toCamDir, e2);
                const f32 det = dot(e1, h);
                if (std::abs(det) < 1e-10f) continue;
                const f32 invDet = 1.0f / det;
                const Vec3f s = pt - a;
                const f32 u = dot(s, h) * invDet;
                if (u < -1e-5f || u > 1.0f + 1e-5f) continue;
                const Vec3f q = cross(s, e1);
                const f32 v = dot(toCamDir, q) * invDet;
                if (v < -1e-5f || u + v > 1.0f + 1e-5f) continue;
                const f32 tHit = dot(e2, q) * invDet;
                if (tHit > 1e-4f) return true;
            }
            return false;
        };

        for (size_t t = 0; t < triCount; ++t) {
            const u32 idx[3] = {mesh.indices[t * 3 + 0], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
            const Vec3f p[3] = {mesh.positions[idx[0]], mesh.positions[idx[1]], mesh.positions[idx[2]]};
            const u16 mSlot  = hasTriMats ? mesh.triMaterialIds[t] : 0u;

            // Visible-Only filter: reject back-facing triangles immediately!
            if (visibleOnly) {
                const Vec3f fn = cross(p[1] - p[0], p[2] - p[0]);
                if (dot(fn, vd) >= 0.0f) {
                    newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                    if (hasTriMats) newMats.push_back(mSlot);
                    continue;
                }
            }

            // Check if triangle centroid projects within finite segment interval [0..sLen]
            const Vec3f cen = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
            const f32 projS = dot(cen - sA, segAxis);
            if (projS < -sLen * 0.25f || projS > sLen * 1.25f) {
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                continue;
            }

            const f32 sd[3] = {dot(p[0] - sA, planeN), dot(p[1] - sA, planeN), dot(p[2] - sA, planeN)};
            int posC = 0, negC = 0;
            for (int k = 0; k < 3; ++k) {
                if (sd[k] > 1e-6f) ++posC;
                else if (sd[k] < -1e-6f) ++negC;
            }
            if (posC == 0 || negC == 0) {
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                continue;
            }

            // Locate lone vertex on its side of the cut plane -> compute exact cut points
            int lone = 0;
            if (posC == 1) { for (int k = 0; k < 3; ++k) if (sd[k] > 1e-6f) lone = k; }
            else           { for (int k = 0; k < 3; ++k) if (sd[k] < -1e-6f) lone = k; }
            const int iB = (lone + 1) % 3, iC = (lone + 2) % 3;
            const f32 t1 = sd[lone] / (sd[lone] - sd[iB]);
            const f32 t2 = sd[lone] / (sd[lone] - sd[iC]);
            const Vec3f cutP1 = p[lone] + (p[iB] - p[lone]) * t1;
            const Vec3f cutP2 = p[lone] + (p[iC] - p[lone]) * t2;

            // Exact Visible-Only ray occlusion test: if the cut midpoint is behind another triangle, skip cutting!
            if (visibleOnly && isPointOccludedTowardCam((cutP1 + cutP2) * 0.5f, t)) {
                newIndices.push_back(idx[0]); newIndices.push_back(idx[1]); newIndices.push_back(idx[2]);
                if (hasTriMats) newMats.push_back(mSlot);
                continue;
            }

            const u32 v1 = static_cast<u32>(mesh.positions.size());
            mesh.positions.push_back(cutP1);
            const u32 v2 = static_cast<u32>(mesh.positions.size());
            mesh.positions.push_back(cutP2);
            if (hasUv) {
                mesh.uvs.push_back(mesh.uvs[idx[lone]] + (mesh.uvs[idx[iB]] - mesh.uvs[idx[lone]]) * t1);
                mesh.uvs.push_back(mesh.uvs[idx[lone]] + (mesh.uvs[idx[iC]] - mesh.uvs[idx[lone]]) * t2);
            }

            newIndices.push_back(idx[lone]); newIndices.push_back(v1);       newIndices.push_back(v2);
            newIndices.push_back(v1);        newIndices.push_back(idx[iB]);  newIndices.push_back(idx[iC]);
            newIndices.push_back(v1);        newIndices.push_back(idx[iC]);  newIndices.push_back(v2);
            if (hasTriMats) { newMats.push_back(mSlot); newMats.push_back(mSlot); newMats.push_back(mSlot); }
        }
        mesh.indices = std::move(newIndices);
        if (hasTriMats) mesh.triMaterialIds = std::move(newMats);
    }

    const u32 afterTris = static_cast<u32>(mesh.indices.size() / 3);
    if (afterTris > beforeTris) {
        recomputeCreaseNormalsPreservingUvs(mesh);
    }
    return afterTris - beforeTris;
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
    const bool hasTriMats = (mesh.triMaterialIds.size() == triCount);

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
                vertRemap.emplace(oldVi, newVi);
            }
            mesh.indices.push_back(newVi);
        }
        if (hasTriMats) mesh.triMaterialIds.push_back(mesh.triMaterialIds[f]);
        newFaces.push_back(newTriIdx);
    }

    if (newFaces.empty()) return 0;
    mesh.recomputeBounds();
    sel.faces = std::move(newFaces);
    return static_cast<u32>(sel.faces.size());
}

} // namespace frame::mesh_edit

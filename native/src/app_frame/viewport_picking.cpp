#include "viewport_tools.hpp"

namespace frame::app {

bool rayTriangleHitLocalDist(Vec3d ro, Vec3d rd, Vec3d a, Vec3d b, Vec3d c, f64& outT) {
    const Vec3d e1 = b - a;
    const Vec3d e2 = c - a;
    const Vec3d p  = cross(rd, e2);
    const f64 det  = dot(e1, p);
    if (std::abs(det) < 1e-12) return false;
    const f64 invD = 1.0 / det;
    const Vec3d t  = ro - a;
    const f64 u    = dot(t, p) * invD;
    if (u < -1e-5 || u > 1.0 + 1e-5) return false;
    const Vec3d q  = cross(t, e1);
    const f64 v    = dot(rd, q) * invD;
    if (v < -1e-5 || u + v > 1.0 + 1e-5) return false;
    const f64 hitT = dot(e2, q) * invD;
    if (!std::isfinite(hitT) || hitT <= 1e-6) return false;
    outT = hitT;
    return true;
}

bool isLocalPointOccludedByOwnMesh(const CanonicalMesh& cm,
                                   const Mat4d& world,
                                   const Mat4d& invWorld,
                                   const ViewportCamera& cam,
                                   Vec3d localTarget,
                                   u32 skipLogicalVertA,
                                   u32 skipLogicalVertB,
                                   const mesh_edit::LogicalMeshTopology* topo) {
    const size_t triCount = cm.indices.size() / 3u;
    if (triCount == 0u || triCount > 120000u) return false;
    const Vec3d worldTarget = world.transformPoint(localTarget);
    Vec3d rayOriginW{}, rayDirW{};
    f64 distW = 0.0;
    if (cam.isOrtho()) {
        const Vec3f fwd = cam.forward();
        rayDirW = normalize(Vec3d{fwd.x, fwd.y, fwd.z});
        const f64 back = std::max(cam.orthoHalfHeight() * 12.0, 500.0);
        rayOriginW = worldTarget - rayDirW * back;
        distW = back;
    } else {
        rayOriginW = cam.positionWorld();
        const Vec3d seg = worldTarget - rayOriginW;
        distW = length(seg);
        if (distW < 1e-6) return false;
        rayDirW = seg * (1.0 / distW);
    }
    const Vec3d roL = invWorld.transformPoint(rayOriginW);
    const Vec3d rdL = invWorld.transformVector(rayDirW);
    const f64 maxT  = distW * (1.0 - 2.5e-3);
    if (maxT <= 1e-6) return false;

    for (size_t ti = 0; ti < triCount; ++ti) {
        const u32 i0 = cm.indices[ti * 3 + 0];
        const u32 i1 = cm.indices[ti * 3 + 1];
        const u32 i2 = cm.indices[ti * 3 + 2];
        if (topo) {
            const u32 l0 = topo->vertToLogical[i0];
            const u32 l1 = topo->vertToLogical[i1];
            const u32 l2 = topo->vertToLogical[i2];
            if ((skipLogicalVertA != kInvalidU32 && (l0 == skipLogicalVertA || l1 == skipLogicalVertA || l2 == skipLogicalVertA)) ||
                (skipLogicalVertB != kInvalidU32 && (l0 == skipLogicalVertB || l1 == skipLogicalVertB || l2 == skipLogicalVertB))) {
                continue;
            }
        }
        const Vec3f& a = cm.positions[i0];
        const Vec3f& b = cm.positions[i1];
        const Vec3f& c = cm.positions[i2];
        f64 hitT = 0.0;
        if (rayTriangleHitLocalDist(roL, rdL, {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, hitT) && hitT < maxT) {
            return true;
        }
    }
    return false;
}

// Reliable screen-space component picker for Polygon Mesh Vertex / Edge / Polygon modes
// (10 CSS px vertex/edge capture radius matching HTML createFeatureHover, works on silhouette corners
// even when cursor lands over empty background pixels, with geometric occlusion in Solid/Render modes!)
MeshComponentHover pickMeshComponentScreen(const SceneStore& scene,
                                           const SceneAssets& assets,
                                           EntityId compOwner,
                                           const mesh_edit::LogicalMeshTopology& topo,
                                           mesh_edit::EditMode editMode,
                                           const ViewportCamera& cam,
                                           u32 paneW,
                                           u32 paneH,
                                           f32 uiScale,
                                           f32 lx,
                                           f32 ly,
                                           bool hasSurfacePick,
                                           const render::PickResultCpu& pk,
                                           bool checkOcclusion) {
    MeshComponentHover out{};
    if (editMode == mesh_edit::EditMode::Object) return out;
    if (!compOwner.isValid() || !scene.isAlive(compOwner)) return out;
    const u32 slot = scene.toDense(compOwner);
    const u32 mIdx = scene.meshIndices()[slot];
    if (mIdx >= assets.canonical.size()) return out;

    const CanonicalMesh& cm = assets.canonical[mIdx];
    const Mat4d& world = scene.worldTransforms()[slot];
    const Mat4d invWorld = Mat4d::inverseAffine(world);
    const f32 sc = std::max(uiScale, 1.0f);

    u32 visCanonTri = kInvalidU32;
    if (hasSurfacePick && pk.hitValid != 0u && pk.entityRaw == compOwner.raw && mIdx < assets.meshlets.size()) {
        visCanonTri = assets.meshlets[mIdx].resolveCanonicalTriangle(pk.meshletAndTri >> 8u, pk.meshletAndTri & 0xFFu);
    }

    if (editMode == mesh_edit::EditMode::Polygon) {
        if (visCanonTri != kInvalidU32 && static_cast<size_t>(visCanonTri) * 3u + 2u < cm.indices.size()) {
            out.valid    = true;
            out.owner    = compOwner;
            out.triIndex = visCanonTri;
            return out;
        }
        // Fallback CPU ray-triangle pick (needed in Pure Wireframe / Pure Isoparms and detached viewports where VisBuf pick isn't passed)
        if ((!checkOcclusion || pk.hitValid == 0u) && cm.indices.size() <= 300000u) {
            Vec3d roW{}, rdW{};
            cam.screenToWorldRay(lx, ly, paneW, paneH, roW, rdW);
            const Vec3d roL = invWorld.transformPoint(roW);
            const Vec3d rdL = invWorld.transformVector(rdW);
            f64 bestT = 1e30;
            u32 bestTri = kInvalidU32;
            const size_t tc = cm.indices.size() / 3u;
            for (size_t ti = 0; ti < tc; ++ti) {
                const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                f64 hitT = 0.0;
                if (rayTriangleHitLocalDist(roL, rdL, {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, hitT) && hitT < bestT) {
                    bestT = hitT;
                    bestTri = static_cast<u32>(ti);
                }
            }
            if (bestTri != kInvalidU32) {
                out.valid    = true;
                out.owner    = compOwner;
                out.triIndex = bestTri;
            }
        }
        return out;
    }

    if (editMode == mesh_edit::EditMode::Vertex) {
        if (topo.logicalPositions.size() > 80000u) return out;
        const f32 hitRad = 10.5f * sc;
        struct VertCand { u32 lv; f32 dist; f32 depth; Vec3d lp; };
        std::vector<VertCand> cands;
        cands.reserve(16u);
        for (u32 v = 0; v < topo.logicalPositions.size(); ++v) {
            const Vec3f& lp = topo.logicalPositions[v];
            Vec2f px{};
            f32 depth = 0.0f;
            if (!cam.projectWorldToScreen(world.transformPoint({lp.x, lp.y, lp.z}), paneW, paneH, px, &depth)) continue;
            const f32 d = std::hypot(px.x - lx, px.y - ly);
            if (d <= hitRad) cands.push_back({v, d, depth, {lp.x, lp.y, lp.z}});
        }
        if (cands.empty()) return out;
        std::sort(cands.begin(), cands.end(), [](const VertCand& a, const VertCand& b) {
            if (std::abs(a.dist - b.dist) > 1.25f) return a.dist < b.dist;
            if (std::abs(a.depth - b.depth) > 1e-4f) return a.depth < b.depth;
            return a.lv < b.lv;
        });

        auto isOnVisTri = [&](u32 lv) -> bool {
            if (visCanonTri == kInvalidU32 || static_cast<size_t>(visCanonTri) * 3u + 2u >= cm.indices.size()) return false;
            return topo.vertToLogical[cm.indices[visCanonTri * 3 + 0]] == lv ||
                   topo.vertToLogical[cm.indices[visCanonTri * 3 + 1]] == lv ||
                   topo.vertToLogical[cm.indices[visCanonTri * 3 + 2]] == lv;
        };

        const bool hasForeignSurf = checkOcclusion && !hasSurfacePick && pk.hitValid != 0u && pk.entityRaw != compOwner.raw;
        f32 foreignDepth = -1.0f;
        if (hasForeignSurf) {
            const Vec3f cf = cam.forward();
            foreignDepth = pk.hitPosCamRel.x * cf.x + pk.hitPosCamRel.y * cf.y + pk.hitPosCamRel.z * cf.z;
        }
        for (const auto& c : cands) {
            if (hasForeignSurf && foreignDepth > 0.0f && c.depth > foreignDepth + std::max(1e-3f, foreignDepth * 2e-3f)) {
                continue;
            }
            if (checkOcclusion && !isOnVisTri(c.lv)) {
                if (isLocalPointOccludedByOwnMesh(cm, world, invWorld, cam, c.lp, c.lv, kInvalidU32, &topo)) continue;
            }
            out.valid       = true;
            out.owner       = compOwner;
            out.logicalVert = c.lv;
            return out;
        }
        return out;
    }

    if (editMode == mesh_edit::EditMode::Edge) {
        if (topo.uniqueEdges.size() > 120000u) return out;
        const f32 hitRad = 9.5f * sc;
        struct EdgeCand { mesh_edit::EdgeKey edge; f32 dist; f32 depth; Vec3d lp; };
        std::vector<EdgeCand> cands;
        cands.reserve(16u);
        for (const auto& e : topo.uniqueEdges) {
            const Vec3f& pa = topo.logicalPositions[e.a];
            const Vec3f& pb = topo.logicalPositions[e.b];
            Vec2f p0{}, p1{};
            f32 d0 = 0.0f, d1 = 0.0f;
            if (!cam.projectWorldToScreen(world.transformPoint({pa.x, pa.y, pa.z}), paneW, paneH, p0, &d0)) continue;
            if (!cam.projectWorldToScreen(world.transformPoint({pb.x, pb.y, pb.z}), paneW, paneH, p1, &d1)) continue;
            const f32 abx = p1.x - p0.x, aby = p1.y - p0.y;
            const f32 l2  = abx * abx + aby * aby;
            const f32 t   = (l2 > 1e-6f) ? std::clamp(((lx - p0.x) * abx + (ly - p0.y) * aby) / l2, 0.0f, 1.0f) : 0.0f;
            const f32 d   = std::hypot(lx - (p0.x + abx * t), ly - (p0.y + aby * t));
            if (d <= hitRad) {
                const Vec3d lp{
                    static_cast<f64>(pa.x) + static_cast<f64>(pb.x - pa.x) * t,
                    static_cast<f64>(pa.y) + static_cast<f64>(pb.y - pa.y) * t,
                    static_cast<f64>(pa.z) + static_cast<f64>(pb.z - pa.z) * t
                };
                cands.push_back({e, d, d0 + (d1 - d0) * t, lp});
            }
        }
        if (cands.empty()) return out;
        std::sort(cands.begin(), cands.end(), [](const EdgeCand& a, const EdgeCand& b) {
            if (std::abs(a.dist - b.dist) > 1.25f) return a.dist < b.dist;
            return a.depth < b.depth;
        });
        auto isEdgeOnVisTri = [&](mesh_edit::EdgeKey e) -> bool {
            if (visCanonTri == kInvalidU32 || static_cast<size_t>(visCanonTri) * 3u + 2u >= cm.indices.size()) return false;
            const u32 l0 = topo.vertToLogical[cm.indices[visCanonTri * 3 + 0]];
            const u32 l1 = topo.vertToLogical[cm.indices[visCanonTri * 3 + 1]];
            const u32 l2 = topo.vertToLogical[cm.indices[visCanonTri * 3 + 2]];
            const bool hasA = (l0 == e.a || l1 == e.a || l2 == e.a);
            const bool hasB = (l0 == e.b || l1 == e.b || l2 == e.b);
            return hasA && hasB;
        };
        const bool hasForeignSurf = checkOcclusion && !hasSurfacePick && pk.hitValid != 0u && pk.entityRaw != compOwner.raw;
        f32 foreignDepth = -1.0f;
        if (hasForeignSurf) {
            const Vec3f cf = cam.forward();
            foreignDepth = pk.hitPosCamRel.x * cf.x + pk.hitPosCamRel.y * cf.y + pk.hitPosCamRel.z * cf.z;
        }
        for (const auto& c : cands) {
            if (hasForeignSurf && foreignDepth > 0.0f && c.depth > foreignDepth + std::max(1e-3f, foreignDepth * 2e-3f)) {
                continue;
            }
            if (checkOcclusion && !isEdgeOnVisTri(c.edge)) {
                if (isLocalPointOccludedByOwnMesh(cm, world, invWorld, cam, c.lp, c.edge.a, c.edge.b, &topo)) continue;
            }
            out.valid = true;
            out.owner = compOwner;
            out.edge  = c.edge;
            return out;
        }
    }
    return out;
}

// W3.8: Fallback screen-space edge/silhouette mesh picking for edge-on planar geometry (e.g. Disk/Plane in Front/Right ortho)
// and Pure Wireframe / Pure Isoparms picking when triangle VisBuf & ray-triangle pick miss due to zero projected area!
EntityId pickEdgeOnOrWireMeshEntity(const SceneStore& scene,
                                    const SceneAssets& assets,
                                    const ViewportCamera& cam,
                                    u32 paneW,
                                    u32 paneH,
                                    f32 uiScale,
                                    f32 lx,
                                    f32 ly,
                                    bool edgeOnOnly,
                                    ActiveSymmetryOccurrence* outSymOcc) {
    if (outSymOcc) *outSymOcc = {};
    const f32 hitRad = 8.0f * std::max(uiScale, 1.0f);
    f32 bestDist  = hitRad;
    f32 bestDepth = 1e30f;
    EntityId winner = EntityId::invalid();
    ActiveSymmetryOccurrence winnerSym{};

    auto testMeshInstance = [&](EntityId eid, u32 mIdx, const Mat4d& world, const ActiveSymmetryOccurrence& symOcc) {
        if (mIdx >= assets.canonical.size()) return;
        const CanonicalMesh& cm = assets.canonical[mIdx];
        if (cm.positions.empty() || cm.indices.empty() || cm.bounds.min.x > cm.bounds.max.x) return;
        // Fast projected AABB broad-phase reject + oriented thin/edge-on screen test!
        const Vec3f& b0 = cm.bounds.min;
        const Vec3f& b1 = cm.bounds.max;
        f32 minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        Vec2f projCorners[8]{};
        u32 projCnt = 0u;
        for (int c = 0; c < 8; ++c) {
            const Vec3d lc{(c & 1) ? b1.x : b0.x, (c & 2) ? b1.y : b0.y, (c & 4) ? b1.z : b0.z};
            Vec2f sp{};
            if (cam.projectWorldToScreen(world.transformPoint(lc), paneW, paneH, sp)) {
                minX = std::min(minX, sp.x); maxX = std::max(maxX, sp.x);
                minY = std::min(minY, sp.y); maxY = std::max(maxY, sp.y);
                projCorners[projCnt++] = sp;
            }
        }
        if (projCnt == 0u) return;
        if (lx < minX - hitRad || lx > maxX + hitRad || ly < minY - hitRad || ly > maxY + hitRad) return;
        if (edgeOnOnly) {
            f32 bestD2 = 0.0f, ux = 1.0f, uy = 0.0f;
            for (u32 i = 0; i < projCnt; ++i) {
                for (u32 j = i + 1u; j < projCnt; ++j) {
                    const f32 dx = projCorners[j].x - projCorners[i].x;
                    const f32 dy = projCorners[j].y - projCorners[i].y;
                    const f32 d2 = dx * dx + dy * dy;
                    if (d2 > bestD2) {
                        bestD2 = d2;
                        const f32 invL = 1.0f / std::sqrt(d2);
                        ux = dx * invL;
                        uy = dy * invL;
                    }
                }
            }
            f32 minU = 1e30f, maxU = -1e30f, minV = 1e30f, maxV = -1e30f;
            for (u32 i = 0; i < projCnt; ++i) {
                const f32 u = projCorners[i].x * ux + projCorners[i].y * uy;
                const f32 v = -projCorners[i].x * uy + projCorners[i].y * ux;
                minU = std::min(minU, u); maxU = std::max(maxU, u);
                minV = std::min(minV, v); maxV = std::max(maxV, v);
            }
            if (std::min(maxU - minU, maxV - minV) > 4.0f * std::max(uiScale, 1.0f)) return;
        }

        // Test projected triangle edges (bounded for huge meshes via stride)
        const size_t triCount = cm.indices.size() / 3u;
        const size_t step = (triCount > 40000u) ? (triCount / 20000u) : 1u;
        for (size_t ti = 0; ti < triCount; ti += step) {
            const u32 idx[3] = {cm.indices[ti * 3 + 0], cm.indices[ti * 3 + 1], cm.indices[ti * 3 + 2]};
            Vec2f sp[3]{};
            f32 dp[3]{};
            bool ok[3]{};
            for (int k = 0; k < 3; ++k) {
                const Vec3f& p = cm.positions[idx[k]];
                ok[k] = cam.projectWorldToScreen(world.transformPoint({p.x, p.y, p.z}), paneW, paneH, sp[k], &dp[k]);
            }
            for (int e = 0; e < 3; ++e) {
                const int e2 = (e + 1) % 3;
                if (!ok[e] || !ok[e2]) continue;
                const f32 abx = sp[e2].x - sp[e].x, aby = sp[e2].y - sp[e].y;
                const f32 l2 = abx * abx + aby * aby;
                const f32 t = (l2 > 1e-6f) ? std::clamp(((lx - sp[e].x) * abx + (ly - sp[e].y) * aby) / l2, 0.0f, 1.0f) : 0.0f;
                const f32 d = std::hypot(lx - (sp[e].x + abx * t), ly - (sp[e].y + aby * t));
                const f32 qd = dp[e] + (dp[e2] - dp[e]) * t;
                if (d <= bestDist && (!winner.isValid() || d < bestDist - 0.5f || qd < bestDepth)) {
                    bestDist  = d;
                    bestDepth = qd;
                    winner    = eid;
                    winnerSym = symOcc;
                }
            }
        }
    };

    const u32 n = scene.count();
    if (n <= 4096u) {
        if (scene.hasActiveGenerators() && !scene.lastEvaluatedOccurrences().empty()) {
            const auto& occs = scene.lastEvaluatedOccurrences();
            const size_t lim = std::min<size_t>(occs.size(), 4096u);
            for (size_t oi = 0; oi < lim; ++oi) {
                const auto& occ = occs[oi];
                if ((occ.flags & kEntityVisible) == 0u || occ.meshIndex == kInvalidU32) continue;
                ActiveSymmetryOccurrence symOcc{};
                EntityId owner = occ.ownerId;
                if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid()) {
                    owner              = occ.symmetrySourceId;
                    symOcc.sourceId    = occ.symmetrySourceId;
                    symOcc.ownerId     = occ.ownerId;
                    symOcc.sourceToOcc = occ.sourceToOccurrence;
                    symOcc.active      = true;
                }
                if (owner.isValid() && scene.isAlive(owner)) {
                    testMeshInstance(owner, occ.meshIndex, occ.world, symOcc);
                }
            }
        } else {
            const auto& ids = scene.entityIds();
            const auto& mIdxs = scene.meshIndices();
            const auto& worlds = scene.worldTransforms();
            for (u32 i = 0; i < n; ++i) {
                if (!scene.isSlotVisibleEffective(i)) continue;
                if (mIdxs[i] == kInvalidU32) continue;
                testMeshInstance(ids[i], mIdxs[i], worlds[i], {});
            }
        }
    }
    if (winner.isValid() && outSymOcc) *outSymOcc = winnerSym;
    return winner;
}

void buildComponentOverlay(const SceneStore& scene,
                           const SceneAssets& assets,
                           EntityId ownerId,
                           const mesh_edit::LogicalMeshTopology& topo,
                           const mesh_edit::ComponentSelection& sel,
                           mesh_edit::EditMode mode,
                           const ViewportCamera& cam,
                           u32 paneW,
                           u32 paneH,
                           f32 uiScale,
                           bool softSel,
                           f32 softRadius,
                           editor::GizmoDrawList& out,
                           const MeshComponentHover* hover,
                           std::span<const mesh_edit::EdgeKey> toolHighlightEdges) {
    if (mode == mesh_edit::EditMode::Object) return;
    if (!ownerId.isValid() || !scene.isAlive(ownerId)) return;
    const u32 slot = scene.toDense(ownerId);
    const u32 mIdx = scene.meshIndices()[slot];
    if (mIdx >= assets.canonical.size()) return;
    const CanonicalMesh& cm = assets.canonical[mIdx];
    const Mat4d& world = scene.worldTransforms()[slot];

    auto projLocal = [&](Vec3f lp, Vec2f& outPx) -> bool {
        const Vec3d wp = world.transformPoint({lp.x, lp.y, lp.z});
        return cam.projectWorldToScreen(wp, paneW, paneH, outPx);
    };

    const bool hasHover = (hover && hover->valid && hover->owner == ownerId);

    if (mode == mesh_edit::EditMode::Polygon) {
        // Exact HTML selected polygon color: vec4f(1.0, 0.48, 0.08, 0.45) (#ff7a14 @ 45%)
        const u32 fillCol = packRgba8(255, 122, 20, 115);
        for (u32 ti : sel.faces) {
            if (static_cast<size_t>(ti) * 3u + 2u >= cm.indices.size()) continue;
            Vec2f p0{}, p1{}, p2{};
            if (projLocal(cm.positions[cm.indices[ti * 3 + 0]], p0) &&
                projLocal(cm.positions[cm.indices[ti * 3 + 1]], p1) &&
                projLocal(cm.positions[cm.indices[ti * 3 + 2]], p2)) {
                out.tris.push_back({p0, p1, p2, fillCol});
            }
        }
        // Exact HTML hover polygon tint: vec3f(0.22, 0.85, 1.0) (#38d9ff @ 38%)
        if (hasHover && hover->triIndex != kInvalidU32 && static_cast<size_t>(hover->triIndex) * 3u + 2u < cm.indices.size()) {
            const u32 ti = hover->triIndex;
            Vec2f p0{}, p1{}, p2{};
            if (projLocal(cm.positions[cm.indices[ti * 3 + 0]], p0) &&
                projLocal(cm.positions[cm.indices[ti * 3 + 1]], p1) &&
                projLocal(cm.positions[cm.indices[ti * 3 + 2]], p2)) {
                out.tris.push_back({p0, p1, p2, packRgba8(56, 217, 255, 97)});
            }
        }
    } else if (mode == mesh_edit::EditMode::Edge) {
        // Exact HTML selected edge color: vec3f(0.396, 0.929, 0.525) (#65ed86)
        const u32 edgeCol = packRgba8(101, 237, 134, 255);
        for (const auto& e : sel.edges) {
            if (e.a >= topo.logicalPositions.size() || e.b >= topo.logicalPositions.size()) continue;
            Vec2f p0{}, p1{};
            if (projLocal(topo.logicalPositions[e.a], p0) && projLocal(topo.logicalPositions[e.b], p1)) {
                out.lines.push_back({p0, p1, 2.5f * uiScale, edgeCol});
            }
        }
        // Exact HTML hover edge color: vec3f(0.22, 0.85, 1.0) (#38d9ff)
        if (hasHover && hover->edge.a < topo.logicalPositions.size() && hover->edge.b < topo.logicalPositions.size() &&
            hover->edge.a != hover->edge.b) {
            Vec2f p0{}, p1{};
            if (projLocal(topo.logicalPositions[hover->edge.a], p0) && projLocal(topo.logicalPositions[hover->edge.b], p1)) {
                out.lines.push_back({p0, p1, 2.8f * uiScale, packRgba8(56, 217, 255, 255)});
            }
        }
    } else if (mode == mesh_edit::EditMode::Vertex) {
        // Exact HTML vertex marker colors: unselected #99a3b3, soft gradient #99a3b3 -> #ffd926 -> #ff7a14, selected #ff7a14, hovered #38d9ff
        const u32 baseDotFill = packRgba8(153, 163, 179, 255);
        const u32 baseDotEdge = packRgba8(18, 22, 30, 210);
        const u32 selDotFill  = packRgba8(255, 122, 20, 255);
        const u32 selDotEdge  = packRgba8(28, 16, 6, 255);
        const u32 hovDotFill  = packRgba8(56, 217, 255, 255);
        const u32 hovDotEdge  = packRgba8(10, 26, 36, 255);

        std::vector<f32> softWeights;
        if (softSel && softRadius > 1e-5f && !sel.vertices.empty() && topo.logicalPositions.size() <= 6000u) {
            softWeights = mesh_edit::computeSoftSelectionWeights(topo, sel.vertices, softRadius, &world);
        }

        if (topo.logicalPositions.size() <= 2500u) {
            for (u32 v = 0; v < topo.logicalPositions.size(); ++v) {
                Vec2f px{};
                if (projLocal(topo.logicalPositions[v], px)) {
                    u32 fill = baseDotFill;
                    f32 rad  = 2.5f * uiScale;
                    if (v < softWeights.size() && softWeights[v] > 0.005f) {
                        const f32 w = std::clamp(softWeights[v], 0.0f, 1.0f);
                        f32 cr = 0.0f, cg = 0.0f, cb = 0.0f;
                        if (w < 0.5f) {
                            const f32 t = w * 2.0f;
                            cr = 153.0f + (255.0f - 153.0f) * t;
                            cg = 163.0f + (217.0f - 163.0f) * t;
                            cb = 179.0f + (38.0f  - 179.0f) * t;
                        } else {
                            const f32 t = (w - 0.5f) * 2.0f;
                            cr = 255.0f;
                            cg = 217.0f + (122.0f - 217.0f) * t;
                            cb = 38.0f  + (20.0f  - 38.0f)  * t;
                        }
                        fill = packRgba8(static_cast<u8>(std::clamp(std::lround(cr), 0l, 255l)),
                                         static_cast<u8>(std::clamp(std::lround(cg), 0l, 255l)),
                                         static_cast<u8>(std::clamp(std::lround(cb), 0l, 255l)), 255);
                        rad  = (2.5f + w * 0.7f) * uiScale;
                    }
                    out.quads.push_back({px, rad, 0.0f, 0.8f, fill, baseDotEdge});
                }
            }
        }
        for (u32 v : sel.vertices) {
            if (v >= topo.logicalPositions.size()) continue;
            Vec2f px{};
            if (projLocal(topo.logicalPositions[v], px)) {
                out.quads.push_back({px, 3.2f * uiScale, 0.0f, 1.0f, selDotFill, selDotEdge});
            }
        }
        if (hasHover && hover->logicalVert < topo.logicalPositions.size()) {
            Vec2f px{};
            if (projLocal(topo.logicalPositions[hover->logicalVert], px)) {
                out.quads.push_back({px, 3.8f * uiScale, 0.0f, 1.1f, hovDotFill, hovDotEdge});
            }
        }
    }

    // Tool preview edges (#8affab for Bridge armed/hover, Close Hole rim, Loop Select preview)
    if (!toolHighlightEdges.empty()) {
        const u32 toolEdgeCol = packRgba8(138, 255, 171, 255);
        for (const auto& e : toolHighlightEdges) {
            if (e.a >= topo.logicalPositions.size() || e.b >= topo.logicalPositions.size()) continue;
            Vec2f p0{}, p1{};
            if (projLocal(topo.logicalPositions[e.a], p0) && projLocal(topo.logicalPositions[e.b], p1)) {
                out.lines.push_back({p0, p1, 2.8f * uiScale, toolEdgeCol});
            }
        }
    }
}

// Fast screen-space pick on visible Spline / ParamSpline / SplinePatch cages for navigation anchors
// (O(1) early-out when scene has no CAD/spline generators — zero overhead on 500k polygon scenes!)
// Walks up through Group containers to detect whether a Spline/ParamSpline is consumed
// by an enabled CAD generator (SplinePatch/Extrude/Lathe/Sweep).
bool isConsumedGeneratorChildSpline(const SceneStore& scene, u32 slot, bool allowWhenGeneratorSelected) {
    const auto& kinds   = scene.kinds();
    const auto& flags   = scene.flags();
    const auto& parents = scene.parentSlots();
    for (u32 p = parents[slot]; p != kInvalidU32;) {
        const EntityKind pk = kinds[p];
        if (pk == EntityKind::SplinePatch || pk == EntityKind::Extrude ||
            pk == EntityKind::Lathe || pk == EntityKind::Sweep) {
            if ((flags[p] & kEntityEnabled) != 0u && scene.meshIndices()[p] != kInvalidU32) {
                if (allowWhenGeneratorSelected && (flags[p] & kEntitySelected) != 0u) return false;
                return true;
            }
            return false;
        }
        if (pk == EntityKind::Group) {
            p = parents[p];
            continue;
        }
        break;
    }
    return false;
}

// Projects visible standalone/editable spline vertices and curves in screen space so camera navigation
// (orbit/zoom/pan) anchors directly on visible spline curves when VisBuf depth buffer misses.
bool pickVisibleSplineWorldPoint(const SceneStore& scene,
                                        const ViewportCamera& cam,
                                        u32 viewW,
                                        u32 viewH,
                                        f32 lx,
                                        f32 ly,
                                        f32 uiScale,
                                        Vec3d& outWorldPos,
                                        f32* outViewDepth,
                                        EntityId* outEntity) {
    if (!scene.hasCadGenerators()) return false;
    const f32 maxDistPx = 12.0f * std::max(uiScale, 1.0f);
    f32 bestDistPx = maxDistPx;
    f32 bestDepth  = 1e30f;
    bool found     = false;
    Vec3d bestW{};
    EntityId bestEntity = EntityId::invalid();

    const u32 count = scene.count();
    const auto& kinds = scene.kinds();
    const auto& ids   = scene.entityIds();
    const auto& ws    = scene.worldTransforms();
    for (u32 i = 0; i < count; ++i) {
        if (!scene.isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds[i];
        if (k != EntityKind::Spline && k != EntityKind::ParamSpline && k != EntityKind::SplinePatch) continue;
        const SplineNodeData* sd = scene.splineData(ids[i]);
        if (!sd || sd->cage.vertices.empty()) continue;
        const bool isPatch = (k == EntityKind::SplinePatch) || sd->isSurfacePatch;
        if (!isPatch && (scene.flags()[i] & kEntitySelected) == 0u && isConsumedGeneratorChildSpline(scene, i, false)) {
            continue;
        }
        const Mat4d& w = ws[i];

        for (const auto& v : sd->cage.vertices) {
            const Vec3d wp = w.transformPoint(v.pos);
            Vec2f px{}; f32 depth = 0.0f;
            if (!cam.projectWorldToScreen(wp, viewW, viewH, px, &depth)) continue;
            const f32 d = std::hypot(px.x - lx, px.y - ly);
            if (d <= bestDistPx && (!found || depth < bestDepth - 1e-4f || d < bestDistPx - 0.5f)) {
                bestDistPx = d;
                bestDepth  = depth;
                bestW      = wp;
                bestEntity = ids[i];
                found      = true;
            }
        }
        constexpr int kSteps = 12;
        for (const auto& seg : sd->cage.segments) {
            if (seg.a >= sd->cage.vertices.size() || seg.b >= sd->cage.vertices.size()) continue;
            const Vec3d& pa = sd->cage.vertices[seg.a].pos;
            const Vec3d& pb = sd->cage.vertices[seg.b].pos;
            Vec3d prevW = w.transformPoint(pa);
            Vec2f prevPx{}; f32 prevD = 0.0f;
            bool prevOk = cam.projectWorldToScreen(prevW, viewW, viewH, prevPx, &prevD);
            for (int s = 1; s <= kSteps; ++s) {
                const f64 t = static_cast<f64>(s) / static_cast<f64>(kSteps);
                const Vec3d curW = w.transformPoint(spline_edit::evalCubic(pa, seg.ha, seg.hb, pb, t));
                Vec2f curPx{}; f32 curD = 0.0f;
                const bool curOk = cam.projectWorldToScreen(curW, viewW, viewH, curPx, &curD);
                if (prevOk && curOk) {
                    const f32 abx = curPx.x - prevPx.x;
                    const f32 aby = curPx.y - prevPx.y;
                    const f32 l2  = abx * abx + aby * aby;
                    const f32 u   = l2 > 1e-6f ? std::clamp(((lx - prevPx.x) * abx + (ly - prevPx.y) * aby) / l2, 0.0f, 1.0f) : 0.0f;
                    const f32 qx  = prevPx.x + abx * u;
                    const f32 qy  = prevPx.y + aby * u;
                    const f32 d   = std::hypot(lx - qx, ly - qy);
                    const f32 qd  = prevD + (curD - prevD) * u;
                    if (d <= bestDistPx && (!found || qd < bestDepth - 1e-4f || d < bestDistPx - 0.5f)) {
                        bestDistPx = d;
                        bestDepth  = qd;
                        bestW      = prevW + (curW - prevW) * static_cast<f64>(u);
                        bestEntity = ids[i];
                        found      = true;
                    }
                }
                prevW = curW; prevPx = curPx; prevD = curD; prevOk = curOk;
            }
        }
    }
    if (found) {
        outWorldPos = bestW;
        if (outViewDepth) *outViewDepth = bestDepth;
        if (outEntity) *outEntity = bestEntity;
    }
    return found;
}

void collectMarqueeVisibleSplines(const SceneStore& scene,
                                  const ViewportCamera& cam,
                                  u32 viewW,
                                  u32 viewH,
                                  f32 rx0,
                                  f32 ry0,
                                  f32 rx1,
                                  f32 ry1,
                                  std::vector<EntityId>& ioHits) {
    if (!scene.hasCadGenerators()) return;
    const u32 count   = scene.count();
    const auto& kinds = scene.kinds();
    const auto& ids   = scene.entityIds();
    const auto& ws    = scene.worldTransforms();
    for (u32 i = 0; i < count; ++i) {
        if (!scene.isSlotVisibleEffective(i)) continue;
        const EntityKind k = kinds[i];
        if (k != EntityKind::Spline && k != EntityKind::ParamSpline && k != EntityKind::SplinePatch) continue;
        const SplineNodeData* sd = scene.splineData(ids[i]);
        if (!sd || sd->cage.vertices.empty()) continue;
        const bool isPatch = (k == EntityKind::SplinePatch) || sd->isSurfacePatch;
        if (!isPatch && (scene.flags()[i] & kEntitySelected) == 0u && isConsumedGeneratorChildSpline(scene, i, false)) {
            continue;
        }
        if (std::find(ioHits.begin(), ioHits.end(), ids[i]) != ioHits.end()) continue;

        const Mat4d& w = ws[i];
        bool hitSpline = false;
        for (const auto& v : sd->cage.vertices) {
            Vec2f px{};
            if (cam.projectWorldToScreen(w.transformPoint(v.pos), viewW, viewH, px) &&
                px.x >= rx0 && px.x <= rx1 && px.y >= ry0 && px.y <= ry1) {
                hitSpline = true;
                break;
            }
        }
        if (!hitSpline) {
            constexpr int kSteps = 8;
            for (const auto& seg : sd->cage.segments) {
                if (seg.a >= sd->cage.vertices.size() || seg.b >= sd->cage.vertices.size()) continue;
                const Vec3d& pa = sd->cage.vertices[seg.a].pos;
                const Vec3d& pb = sd->cage.vertices[seg.b].pos;
                for (int s = 1; s < kSteps; ++s) {
                    const f64 t = static_cast<f64>(s) / static_cast<f64>(kSteps);
                    Vec2f px{};
                    if (cam.projectWorldToScreen(w.transformPoint(spline_edit::evalCubic(pa, seg.ha, seg.hb, pb, t)), viewW, viewH, px) &&
                        px.x >= rx0 && px.x <= rx1 && px.y >= ry0 && px.y <= ry1) {
                        hitSpline = true;
                        break;
                    }
                }
                if (hitSpline) break;
            }
        }
        if (hitSpline) ioHits.push_back(ids[i]);
    }
}

// Collects 3D depth-tested world lines (in GPU-origin space) for standalone splines,
// selected spline segments, dangling SplinePatch spans, and unselected wire/iso cages
// so EVERY spline renders with exact Reverse-Z hardware depth occlusion against polygons!
void collectWorldSplineLines(const SceneStore& scene,
                             Vec3d gpuOrigin,
                             render::ShadingMode mode,
                             EntityId splineSelOwner,
                             const spline_edit::SplineSelection& splineSel,
                             std::vector<render::WorldLineVertex>& outLines) {
    outLines.clear();
    if (!scene.hasCadGenerators()) return;
    if (mode == render::ShadingMode::Off) return;
    const u32 n = scene.count();
    std::vector<Vec3d> pts;
    for (u32 slot = 0; slot < n; ++slot) {
        const EntityKind ek = scene.kinds()[slot];
        if (ek != EntityKind::Spline && ek != EntityKind::ParamSpline && ek != EntityKind::SplinePatch) continue;
        if (!scene.isSlotVisibleEffective(slot)) continue;
        const EntityId eid = scene.entityIds()[slot];
        const SplineNodeData* sd = scene.splineData(eid);
        if (!sd || sd->cage.segments.empty()) continue;

        const bool isPatch       = (ek == EntityKind::SplinePatch) || sd->isSurfacePatch;
        const bool isActiveOwner = (eid == splineSelOwner);
        const bool isSelected    = (scene.flags()[slot] & kEntitySelected) != 0;

        // Skip child splines consumed by an enabled CAD generator (including through Group containers) unless directly selected/edited
        if (!isPatch && !isSelected && !isActiveOwner && isConsumedGeneratorChildSpline(scene, slot, true)) {
            continue;
        }

        // Identify segments belonging to at least one emitted surface cell vs dangling/loose spans!
        std::vector<u8> inCell;
        if (isPatch) {
            inCell.assign(sd->cage.segments.size(), 0u);
            std::vector<SplineCell> fallbackCells;
            const std::vector<SplineCell>& cells = !sd->cage.sourceCells.empty()
                                                       ? sd->cage.sourceCells
                                                       : (fallbackCells = resolveSplineCells(sd->cage));
            for (const auto& cell : cells) {
                for (const auto& lp : cell.loops) {
                    for (const auto& er : lp) {
                        if (er.edge < inCell.size()) inCell[er.edge] = 1u;
                    }
                }
            }
        }

        const Mat4d& world    = scene.worldTransforms()[slot];
        // Exact index.html splineCageColor = [0.18095, 0.3542, 0.4158, 1] (#2e5a6a) and selected #65ed86
        const u32 curveCol    = packRgba8(46, 90, 106, 255);
        const u32 selSegCol   = packRgba8(101, 237, 134, 255); // Exact HTML #65ed86
        const u32 danglingCol = packRgba8(46, 90, 106, 255);
        const u32 cageCol     = packRgba8(46, 90, 106, 255);
        const u32 segCount    = static_cast<u32>(sd->cage.segments.size());
        const u32 sampleSteps = (segCount > 1000u) ? 6u : (segCount > 250u ? 10u : 14u);

        for (u32 si = 0; si < segCount; ++si) {
            const bool segSel = isActiveOwner &&
                std::binary_search(splineSel.segments.begin(), splineSel.segments.end(), si);
            if (isPatch) {
                const bool isDangling = (inCell[si] == 0u);
                // SplinePatch cell seams already render depth-certified via msMeshEdgeLines!
                // Emit via worldLines only for dangling spans, explicitly selected segments, or pure Wire/Iso on unselected patches.
                if (!isDangling && !segSel && (isSelected || (mode != render::ShadingMode::Wireframe && mode != render::ShadingMode::IsoparmsOnly))) {
                    continue;
                }
            }
            pts.clear();
            spline_edit::sampleSegment(sd->cage, si, sampleSteps, pts);
            const u32 col = segSel ? selSegCol : (isPatch ? (inCell[si] == 0u ? danglingCol : cageCol) : curveCol);
            for (size_t k = 0; k + 1 < pts.size(); ++k) {
                const Vec3d w0 = world.transformPoint(pts[k]) - gpuOrigin;
                const Vec3d w1 = world.transformPoint(pts[k + 1]) - gpuOrigin;
                outLines.push_back({{static_cast<f32>(w0.x), static_cast<f32>(w0.y), static_cast<f32>(w0.z)}, col});
                outLines.push_back({{static_cast<f32>(w1.x), static_cast<f32>(w1.y), static_cast<f32>(w1.z)}, col});
            }
        }
    }
}

void appendSplineAndMotionOverlays(const SceneStore& scene,
                                   const SceneAssets& assets,
                                   EntityId splineSelOwner,
                                   const spline_edit::SplineSelection& splineSel,
                                   mesh_edit::EditMode editMode,
                                   const ViewportCamera& cam,
                                   u32 paneW,
                                   u32 paneH,
                                   f32 uiScale,
                                   editor::GizmoDrawList& out,
                                   const SplineControlHover* spHover,
                                   EntityId drawEntity,
                                   u32 drawLastVert,
                                   const Vec3d* drawPendingOutHandle) {
    // 1. Control vertices & Bezier handles only (all 3D spline curves render hardware depth-tested via
    //    msMeshEdgeLines + collectWorldSplineLines!). Limit work on dense cages
    //    and UI + Transform Gizmo remain 100% visible even on 6000-cell SplinePatches!
    constexpr size_t kMaxSplineOverlayQuads = 1024u;
    size_t emittedSplineQuads = 0u;

    // SplinePatch Polygon mode hovered cell tint (exact HTML cyan #38d9ff @ 38%)
    if (spHover && spHover->valid && spHover->patchCellId != kInvalidU32 && editMode == mesh_edit::EditMode::Polygon) {
        const EntityId pOwner = spHover->owner;
        if (pOwner.isValid() && scene.isAlive(pOwner)) {
            const u32 pSlot = scene.toDense(pOwner);
            const u32 pmIdx = scene.meshIndices()[pSlot];
            if (pmIdx < assets.canonical.size()) {
                const CanonicalMesh& pcm = assets.canonical[pmIdx];
                const Mat4d& pw = scene.worldTransforms()[pSlot];
                const u32 cid = spHover->patchCellId;
                const u32 hovFill = packRgba8(56, 217, 255, 97);
                for (u32 t = 0; t < pcm.triCellIds.size(); ++t) {
                    if (pcm.triCellIds[t] != cid) continue;
                    Vec2f p0{}, p1{}, p2{};
                    const Vec3f& a = pcm.positions[pcm.indices[t * 3 + 0]];
                    const Vec3f& b = pcm.positions[pcm.indices[t * 3 + 1]];
                    const Vec3f& c = pcm.positions[pcm.indices[t * 3 + 2]];
                    if (cam.projectWorldToScreen(pw.transformPoint({a.x, a.y, a.z}), paneW, paneH, p0) &&
                        cam.projectWorldToScreen(pw.transformPoint({b.x, b.y, b.z}), paneW, paneH, p1) &&
                        cam.projectWorldToScreen(pw.transformPoint({c.x, c.y, c.z}), paneW, paneH, p2)) {
                        out.tris.push_back({p0, p1, p2, hovFill});
                    }
                }
            }
        }
    }

    if (scene.hasCadGenerators()) {
        const u32 n = scene.count();
        for (u32 slot = 0; slot < n && emittedSplineQuads < kMaxSplineOverlayQuads; ++slot) {
            const EntityKind ek = scene.kinds()[slot];
            if (ek != EntityKind::Spline && ek != EntityKind::ParamSpline && ek != EntityKind::SplinePatch) continue;
            if (!scene.isSlotVisibleEffective(slot)) continue;
            const EntityId eid = scene.entityIds()[slot];
            const SplineNodeData* sd = scene.splineData(eid);
            if (!sd || sd->cage.vertices.empty()) continue;

            const bool isActiveOwner = (eid == splineSelOwner);
            const bool isSelected    = (scene.flags()[slot] & kEntitySelected) != 0;
            const bool isDrawOwner   = (eid == drawEntity);
            if (!isSelected && !isActiveOwner && !isDrawOwner) continue;

            // In Object mode, dense SplinePatch cages (including child cages of SplinePatch) render clean
            // depth-occluded cyan isoparms without flooding the 2D overlay with unoccluded vertex dots!
            const bool isPatch = (ek == EntityKind::SplinePatch) || sd->isSurfacePatch ||
                                 isConsumedGeneratorChildSpline(scene, slot, false);
            if (isPatch && editMode == mesh_edit::EditMode::Object && !isDrawOwner && (!isActiveOwner || splineSel.empty())) {
                continue;
            }
            const bool onlySelectedVerts = (sd->cage.vertices.size() > 128u);

            const Mat4d& world = scene.worldTransforms()[slot];
            auto projW = [&](Vec3d lp, Vec2f& outPx) -> bool {
                return cam.projectWorldToScreen(world.transformPoint(lp), paneW, paneH, outPx);
            };

            // Exact HTML spline handle & control colors (index.html:42470, 41934-41935)
            const u32 handleLine = packRgba8(111, 130, 144, 255); // Exact HTML splineTangentColor #6f8290
            const u32 handleKnob = packRgba8(89, 216, 255, 255);  // #59d8ff
            const u32 selKnob    = packRgba8(255, 196, 0, 255);   // #ffc400
            const u32 hovHandle  = packRgba8(114, 255, 133, 255); // #72ff85
            const u32 hovVert    = packRgba8(255, 76, 255, 255);  // #ff4cff
            const u32 hovSeg     = packRgba8(138, 255, 171, 255); // #8affab

            // Hovered spline segment live overlay (exact HTML #8affab)
            const bool isHoverOwner = (spHover && spHover->valid && spHover->owner == eid);
            if (isHoverOwner && spHover->kind == spline_edit::SplinePickKind::Segment &&
                spHover->index < sd->cage.segments.size()) {
                std::vector<Vec3d> sPts;
                spline_edit::sampleSegment(sd->cage, spHover->index, 18u, sPts);
                for (size_t k = 0; k + 1 < sPts.size(); ++k) {
                    Vec2f p0{}, p1{};
                    if (projW(sPts[k], p0) && projW(sPts[k + 1], p1)) {
                        out.lines.push_back({p0, p1, 2.4f * uiScale, hovSeg});
                    }
                }
            }

            // Build set of vertices that are allowed to show their Bezier tangent handles
            // (matches HTML: ONLY selected vertices, vertices of selected segments, active handle, or hovered handle!)
            std::unordered_set<u32> handleVerts;
            if (isActiveOwner) {
                for (u32 vi : splineSel.vertices) handleVerts.insert(vi);
                for (u32 si : splineSel.segments) {
                    if (si < sd->cage.segments.size()) {
                        handleVerts.insert(sd->cage.segments[si].a);
                        handleVerts.insert(sd->cage.segments[si].b);
                    }
                }
                if (splineSel.activeHandle.isValid() && splineSel.activeHandle.segIdx < sd->cage.segments.size()) {
                    const auto& hs = sd->cage.segments[splineSel.activeHandle.segIdx];
                    handleVerts.insert(splineSel.activeHandle.isStart ? hs.a : hs.b);
                }
            }
            if (isDrawOwner && drawLastVert < sd->cage.vertices.size()) {
                handleVerts.insert(drawLastVert);
            }

            for (u32 si = 0; si < sd->cage.segments.size() && emittedSplineQuads < kMaxSplineOverlayQuads; ++si) {
                const auto& s = sd->cage.segments[si];
                if (s.a >= sd->cage.vertices.size() || s.b >= sd->cage.vertices.size()) continue;
                auto drawHandle = [&](u32 vIdx, Vec3d relH, bool isStart) {
                    if (emittedSplineQuads >= kMaxSplineOverlayQuads) return;
                    if (dot(relH, relH) < 1e-12) return;
                    const bool isActH = isActiveOwner && splineSel.activeHandle.segIdx == si && splineSel.activeHandle.isStart == isStart;
                    const bool isHovH = isHoverOwner && spHover->kind == spline_edit::SplinePickKind::Handle &&
                                        spHover->index == si && spHover->handleIsStart == isStart;
                    if (!isActH && !isHovH && !handleVerts.contains(vIdx)) return;
                    Vec2f vp{}, hp{};
                    if (projW(sd->cage.vertices[vIdx].pos, vp) && projW(sd->cage.vertices[vIdx].pos + relH, hp)) {
                        out.lines.push_back({vp, hp, 1.25f * uiScale, isHovH ? hovHandle : handleLine});
                        const u32 fill = isHovH ? hovHandle : (isActH ? selKnob : handleKnob);
                        out.quads.push_back({hp, (isActH || isHovH ? 3.8f : 3.0f) * uiScale, 0.0f, 1.0f,
                                             fill, packRgba8(16, 24, 30, 230)});
                        emittedSplineQuads += 2u;
                    }
                };
                drawHandle(s.a, s.ha, true);
                drawHandle(s.b, s.hb, false);
            }

            // W3.4: Live symmetric tangent preview during Spline Draw (including 1st draft point & active drag!)
            if (isDrawOwner && drawLastVert < sd->cage.vertices.size() && drawPendingOutHandle &&
                dot(*drawPendingOutHandle, *drawPendingOutHandle) > 1e-12) {
                const Vec3d anchor = sd->cage.vertices[drawLastVert].pos;
                const Vec3d outPt  = anchor + *drawPendingOutHandle;
                const Vec3d inPt   = anchor - *drawPendingOutHandle;
                Vec2f vp{}, op{}, ip{};
                if (projW(anchor, vp) && projW(outPt, op) && projW(inPt, ip)) {
                    out.lines.push_back({ip, op, 1.25f * uiScale, handleLine});
                    out.quads.push_back({ip, 3.0f * uiScale, 0.0f, 0.8f, handleLine, packRgba8(14, 22, 30, 220)});
                    out.quads.push_back({op, 3.0f * uiScale, 0.0f, 0.8f, handleLine, packRgba8(14, 22, 30, 220)});
                    out.quads.push_back({vp, 3.6f * uiScale, 0.0f, 1.0f, packRgba8(101, 237, 134, 255), packRgba8(14, 22, 30, 235)});
                    emittedSplineQuads += 3u;
                }
            }

            if (onlySelectedVerts) {
                if (isActiveOwner) {
                    for (u32 vi : splineSel.vertices) {
                        if (vi >= sd->cage.vertices.size() || emittedSplineQuads >= kMaxSplineOverlayQuads) break;
                        Vec2f vp{};
                        if (!projW(sd->cage.vertices[vi].pos, vp)) continue;
                        const bool vHov = isHoverOwner && spHover->kind == spline_edit::SplinePickKind::Vertex && spHover->index == vi;
                        out.quads.push_back({
                            vp, (vHov ? 4.2f : 3.5f) * uiScale, 0.0f, 1.0f,
                            vHov ? hovVert : selKnob,
                            packRgba8(14, 22, 32, 240)
                        });
                        ++emittedSplineQuads;
                    }
                }
                if (isHoverOwner && spHover->kind == spline_edit::SplinePickKind::Vertex &&
                    spHover->index < sd->cage.vertices.size()) {
                    Vec2f vp{};
                    if (projW(sd->cage.vertices[spHover->index].pos, vp)) {
                        out.quads.push_back({vp, 4.2f * uiScale, 0.0f, 1.0f, hovVert, packRgba8(14, 22, 32, 240)});
                        ++emittedSplineQuads;
                    }
                }
            } else {
                for (u32 vi = 0; vi < sd->cage.vertices.size() && emittedSplineQuads < kMaxSplineOverlayQuads; ++vi) {
                    Vec2f vp{};
                    if (!projW(sd->cage.vertices[vi].pos, vp)) continue;
                    const bool vSel = isActiveOwner &&
                        std::binary_search(splineSel.vertices.begin(), splineSel.vertices.end(), vi);
                    const bool vHov = isHoverOwner && spHover->kind == spline_edit::SplinePickKind::Vertex && spHover->index == vi;
                    const bool vDrawActive = isDrawOwner && vi == drawLastVert;
                    const u32 vCol = vHov ? hovVert
                                          : (vDrawActive ? packRgba8(101, 237, 134, 255)
                                                         : (vSel ? selKnob : packRgba8(168, 199, 220, 255)));
                    out.quads.push_back({
                        vp, (vHov ? 4.2f : (vSel || vDrawActive ? 3.5f : 2.8f)) * uiScale, 0.0f, 1.0f,
                        vCol, packRgba8(14, 22, 32, 240)
                    });
                    ++emittedSplineQuads;
                }
            }
        }
    }

    // 2. Render 3D Position Motion Path + Keyframe diamonds + Spatial Bezier Handles for all selected visible animated entities
    if (scene.animation().hasTracks()) {
        const auto sels = scene.selectedEntities();
        const f64 curFrame = scene.animation().timeline().currentFrame;
        const u32 pathCol   = packRgba8(0xAA, 0x86, 0xE8, 225); // Canonical #aa86e8
        const u32 tickCol   = packRgba8(0xBF, 0x9A, 0xFF, 165); // Canonical #bf9aff
        const u32 tanLineCol = packRgba8(120, 210, 255, 195);
        const u32 tanDotCol  = packRgba8(128, 224, 255, 255);
        auto findKfAt = [](const AnimationTrack* tr, f64 f) -> const Keyframe* {
            if (!tr) return nullptr;
            for (const auto& k : tr->keys) if (std::abs(k.frame - f) <= 0.25) return &k;
            return nullptr;
        };
        for (EntityId sel : sels) {
            if (!sel.isValid() || !scene.isAlive(sel)) continue;
            const u32 sl = scene.toDense(sel);
            if ((scene.flags()[sl] & kEntityVisible) == 0u) continue;
            std::vector<Vec3d> pathPts, keyPts;
            std::vector<f64> keyFrames;
            if (!scene.animation().sampleEntityMotionPath(scene, sel, 72u, pathPts, keyPts, &keyFrames)) continue;
            for (size_t i = 0; i + 1 < pathPts.size(); ++i) {
                Vec2f p0{}, p1{};
                if (cam.projectWorldToScreen(pathPts[i], paneW, paneH, p0, nullptr, false) &&
                    cam.projectWorldToScreen(pathPts[i + 1], paneW, paneH, p1, nullptr, false)) {
                    out.lines.push_back({p0, p1, 1.8f * uiScale, pathCol});
                }
            }
            for (size_t i = 1; i + 1 < pathPts.size(); i += 3) {
                Vec2f tp{};
                if (cam.projectWorldToScreen(pathPts[i], paneW, paneH, tp, nullptr, false)) {
                    out.quads.push_back({tp, 1.5f * uiScale, 1.5f * uiScale, 0.0f, tickCol, 0u});
                }
            }
            const Guid128 g = scene.guids()[sl];
            const auto* tx = scene.animation().findTrack(g, AnimChannelKind::PosX);
            const auto* ty = scene.animation().findTrack(g, AnimChannelKind::PosY);
            const auto* tz = scene.animation().findTrack(g, AnimChannelKind::PosZ);
            for (size_t ki = 0; ki < keyPts.size(); ++ki) {
                Vec2f px{};
                if (!cam.projectWorldToScreen(keyPts[ki], paneW, paneH, px, nullptr, false)) continue;
                const bool isCurKey = (ki < keyFrames.size() && std::abs(keyFrames[ki] - curFrame) <= 0.25);
                if (ki < keyFrames.size()) {
                    const f64 kfFrame = keyFrames[ki];
                    const Mat4d parentW = scene.animation().evaluateParentWorldAt(scene, sel, kfFrame);
                    const Keyframe* kx = findKfAt(tx, kfFrame);
                    const Keyframe* ky = findKfAt(ty, kfFrame);
                    const Keyframe* kz = findKfAt(tz, kfFrame);
                    const Vec3d inLocal{kx ? kx->inTangent.y : 0.0, ky ? ky->inTangent.y : 0.0, kz ? kz->inTangent.y : 0.0};
                    const Vec3d outLocal{kx ? kx->outTangent.y : 0.0, ky ? ky->outTangent.y : 0.0, kz ? kz->outTangent.y : 0.0};
                    if (ki > 0 && length(inLocal) > 1e-6) {
                        Vec2f hp{};
                        if (cam.projectWorldToScreen(keyPts[ki] + parentW.transformVector(inLocal), paneW, paneH, hp, nullptr, false)) {
                            out.lines.push_back({px, hp, 1.3f * uiScale, tanLineCol});
                            out.quads.push_back({hp, 3.0f * uiScale, 3.0f * uiScale, 1.0f, tanDotCol, packRgba8(12, 24, 34, 240)});
                        }
                    }
                    if (ki + 1 < keyPts.size() && length(outLocal) > 1e-6) {
                        Vec2f hp{};
                        if (cam.projectWorldToScreen(keyPts[ki] + parentW.transformVector(outLocal), paneW, paneH, hp, nullptr, false)) {
                            out.lines.push_back({px, hp, 1.3f * uiScale, tanLineCol});
                            out.quads.push_back({hp, 3.0f * uiScale, 3.0f * uiScale, 1.0f, tanDotCol, packRgba8(12, 24, 34, 240)});
                        }
                    }
                }
                const f32 ks = (isCurKey ? 4.8f : 3.6f) * uiScale;
                const u32 kfFill = isCurKey ? packRgba8(0xFF, 0xCF, 0x70, 255) : packRgba8(0xD2, 0x9C, 0xFF, 255);
                out.quads.push_back({px, ks, 1.2f, 1.2f, kfFill, packRgba8(24, 16, 36, 240)});
            }
        }
    }
}

} // namespace frame::app

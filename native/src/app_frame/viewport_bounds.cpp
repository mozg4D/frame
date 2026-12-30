#include "viewport_tools.hpp"
#include "editor/inspection.hpp"
#include "editor/view_state.hpp"
#include <cstring>
#include <limits>

namespace frame::app {

std::string lowerExtension(const std::filesystem::path& p) {
    std::string ext = pathToUtf8(p.extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

void buildDefaultPrimitiveAssets(SceneAssets& assets) {
    assets.clear();
    assets.addMesh(primitives::makeBeveledBox(0.95f, 0.95f, 0.95f, 0.09f));
    assets.addMesh(primitives::makeSphere(0.52f, 20, 12));
    assets.addMesh(primitives::makeTorus(0.46f, 0.17f, 24, 12));
    assets.addMesh(primitives::makeCylinder(0.42f, 1.0f, 20));
    assets.addMesh(primitives::makeHeroTorusKnot(4.2f, 224, 28));
}

void populateStressScene(SceneStore& scene,
                         SceneAssets& assets,
                         render::VisBufRenderer& renderer,
                         u32 targetCount,
                         JobSystem& jobs) {
    const f64 t0 = Clock::nowMs();
    buildDefaultPrimitiveAssets(assets);
    renderer.uploadMeshes(assets.meshlets);

    scene.clear();
    scene.ensureDefaultMaterial();
    scene.reserve(targetCount);

    {
        EntityCreateDesc hero{};
        hero.name        = "Hero_TorusKnot";
        hero.local       = Mat4d::translation({0.0, 5.2, 0.0});
        hero.meshIndex   = 4;
        hero.localSphere = assets.spheres[4];
        hero.colorRgba8  = packRgba8(90, 178, 248, 255);
        hero.roughness8  = 52;
        hero.metallic8   = 190;
        scene.createEntity(hero);
    }

    const u32 remaining = targetCount > 1 ? (targetCount - 1u) : 0u;
    const u32 layersY   = std::clamp<u32>(remaining >= 200000 ? 8u : (remaining >= 50000 ? 5u : 3u), 1u, 10u);
    const u32 sideXZ    = static_cast<u32>(std::ceil(std::sqrt(static_cast<f64>(remaining) / static_cast<f64>(layersY)))) + 4u;
    const f64 spacing   = 2.15;
    const f64 halfSpan  = 0.5 * static_cast<f64>(sideXZ) * spacing;

    const u32 palette[6] = {
        packRgba8(196, 204, 216, 255),
        packRgba8(136, 174, 218, 255),
        packRgba8(218, 162, 118, 255),
        packRgba8(130, 198, 166, 255),
        packRgba8(186, 152, 212, 255),
        packRgba8(152, 162, 176, 255),
    };

    u32 created = 0;
    for (u32 y = 0; y < layersY && created < remaining; ++y) {
        for (u32 z = 0; z < sideXZ && created < remaining; ++z) {
            for (u32 x = 0; x < sideXZ && created < remaining; ++x) {
                const f64 wx = static_cast<f64>(x) * spacing - halfSpan;
                const f64 wz = static_cast<f64>(z) * spacing - halfSpan;
                if (wx * wx + wz * wz < 420.0) continue;

                const f64 wy = static_cast<f64>(y) * spacing + 0.6;
                const u32 h = (created * 2654435761u) ^ (x * 73856093u) ^ (z * 19349663u) ^ (y * 83492791u);
                const u32 meshIdx = h & 3u;
                const f64 rotY = static_cast<f64>(h % 360u) * (kPiD / 180.0);
                const f64 rotX = static_cast<f64>((h >> 9) % 45u) * (kPiD / 180.0);
                const f64 sc   = 0.72 + static_cast<f64>((h >> 16) % 55u) * 0.01;

                EntityCreateDesc d{};
                d.local       = Mat4d::trs({wx, wy, wz}, {rotX, rotY, 0.0}, {sc, sc, sc});
                d.meshIndex   = meshIdx;
                d.localSphere = assets.spheres[meshIdx];
                d.colorRgba8  = palette[(h >> 4) % 6u];
                d.roughness8  = static_cast<u8>(60 + ((h >> 8) % 140));
                d.metallic8   = static_cast<u8>(((h >> 14) & 3u) == 0 ? 185 : 24);
                scene.createEntity(d);
                ++created;
            }
        }
    }

    scene.evaluateHierarchy(jobs);
    std::printf("[Scene] Populated %u objects in %.1f ms (grid %ux%ux%u)\n",
                scene.count(), Clock::nowMs() - t0, sideXZ, layersY, sideXZ);
}

void writeBmpRgba(const std::filesystem::path& path, u32 w, u32 h, const std::vector<u8>& rgba) {
    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) return;
    const u32 rowStride = (w * 3u + 3u) & ~3u;
    const u32 imgSize   = rowStride * h;
    const u32 fileSize  = 54u + imgSize;
    u8 hdr[54]{};
    hdr[0] = 'B'; hdr[1] = 'M';
    std::memcpy(hdr + 2,  &fileSize, 4);
    u32 off = 54u;
    std::memcpy(hdr + 10, &off, 4);
    u32 dib = 40u;
    std::memcpy(hdr + 14, &dib, 4);
    std::memcpy(hdr + 18, &w, 4);
    std::memcpy(hdr + 22, &h, 4);
    u16 planes = 1, bpp = 24;
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &imgSize, 4);
    f.write(reinterpret_cast<const char*>(hdr), 54);

    std::vector<u8> row(rowStride, 0);
    for (u32 y = 0; y < h; ++y) {
        const u32 srcY = h - 1u - y;
        for (u32 x = 0; x < w; ++x) {
            const size_t idx = (static_cast<size_t>(srcY) * w + x) * 4u;
            row[x * 3 + 0] = rgba[idx + 2];
            row[x * 3 + 1] = rgba[idx + 1];
            row[x * 3 + 2] = rgba[idx + 0];
        }
        f.write(reinterpret_cast<const char*>(row.data()), rowStride);
    }
}

void offsetDrawList(editor::GizmoDrawList& dl, f32 ox, f32 oy) {
    if (std::abs(ox) < 1e-4f && std::abs(oy) < 1e-4f) return;
    for (auto& l : dl.lines)  { l.p0.x += ox; l.p0.y += oy; l.p1.x += ox; l.p1.y += oy; }
    for (auto& t : dl.tris)   { t.a.x += ox; t.a.y += oy; t.b.x += ox; t.b.y += oy; t.c.x += ox; t.c.y += oy; }
    for (auto& q : dl.quads)  { q.centerPx.x += ox; q.centerPx.y += oy; }
    for (auto& lb : dl.labels){ lb.posPx.x += ox; lb.posPx.y += oy; }
}

u64 computeComponentPivotSelectionSig(mesh_edit::EditMode editMode,
                                      u64 selRev,
                                      EntityId splineOwner,
                                      const spline_edit::SplineSelection& splineSel,
                                      EntityId compOwner,
                                      const mesh_edit::ComponentSelection& compSel) {
    u64 h = 14695981039346656037ull;
    auto mix = [&](u64 v) { h ^= v; h *= 1099511628211ull; };
    mix(static_cast<u64>(editMode));
    mix(selRev);
    mix(splineOwner.raw);
    for (u32 v : splineSel.vertices) mix(v);
    for (u32 s : splineSel.segments) mix(s);
    mix(splineSel.activeHandle.segIdx);
    mix(splineSel.activeHandle.isStart ? 1u : 0u);
    mix(compOwner.raw);
    for (u32 v : compSel.vertices) mix(v);
    for (const auto& e : compSel.edges) { mix(e.a); mix(e.b); }
    for (u32 f : compSel.faces) mix(f);
    return h;
}

// Exact index.html projectedBoundsFlash parity (lines 41030-41041):
// Computes tight world AABB for a selected object root and emits 12 frustum-clipped #ffda00 wireframe edges.
bool computeEntityTightWorldAabb(const SceneStore& scene,
                                 const SceneAssets& assets,
                                 EntityId rootId,
                                 const ViewportCamera& cam,
                                 u32 paneH,
                                 Vec3d& outLo,
                                 Vec3d& outHi) {
    if (!rootId.isValid() || !scene.isAlive(rootId)) return false;
    editor::PointBounds bounds;
    auto expandEntitySlot = [&](u32 slot, const Mat4d& world) {
        const u32 mi = scene.meshIndices()[slot];
        if (mi < assets.canonical.size() && assets.canonical[mi].bounds.min.x <= assets.canonical[mi].bounds.max.x) {
            bounds.addBox(assets.canonical[mi].placedFrame(world), assets.canonical[mi].bounds);
            return;
        }
        if (const auto* sd = scene.splineData(scene.entityIds()[slot]); sd && !sd->cage.vertices.empty()) {
            const Aabb3f sb = spline_edit::computeCageAabb(sd->cage);
            bounds.addBox(world, sb);
            return;
        }
        if (mi != kInvalidU32) {
            const auto& ls = scene.localSpheres()[slot];
            const Vec3d wc = world.transformPoint({ls.x, ls.y, ls.z});
            const f64 r = std::max(static_cast<f64>(ls.r) * world.maxAxisScale(), 1e-4);
            bounds.add({wc.x - r, wc.y - r, wc.z - r});
            bounds.add({wc.x + r, wc.y + r, wc.z + r});
        }
    };

    const u32 rootSlot = scene.toDense(rootId);
    const auto& symOcc = scene.activeSymmetryOccurrence();
    const bool useSymOcc = symOcc.active && symOcc.sourceId == rootId;

    if (useSymOcc) {
        expandEntitySlot(rootSlot, Mat4d::mulAffine(symOcc.sourceToOcc, scene.worldTransforms()[rootSlot]));
    } else {
        // Generator occurrences owned directly by rootId (Instance / Symmetry / Cloner)
        if (scene.hasActiveGenerators()) {
            const EntityKind rk = scene.kinds()[rootSlot];
            if (rk == EntityKind::Instance || rk == EntityKind::Symmetry || rk == EntityKind::Cloner) {
                for (const auto& occ : scene.lastEvaluatedOccurrences()) {
                    if (occ.ownerId != rootId) continue;
                    if (occ.meshIndex < assets.canonical.size() &&
                        assets.canonical[occ.meshIndex].bounds.min.x <= assets.canonical[occ.meshIndex].bounds.max.x) {
                        bounds.addBox(occ.world, assets.canonical[occ.meshIndex].bounds);
                    }
                }
            }
        }
        if (bounds.empty()) {
            expandEntitySlot(rootSlot, scene.worldTransforms()[rootSlot]);
            const auto kids = scene.childrenOf(rootId);
            if (!kids.empty()) {
                for (EntityId descId : scene.subtreeOf(rootId)) {
                    if (descId == rootId || !scene.isAlive(descId)) continue;
                    const u32 ds = scene.toDense(descId);
                    expandEntitySlot(ds, scene.worldTransforms()[ds]);
                }
            }
        }
    }

    if (bounds.empty()) {
        const Vec3d p = scene.worldTransforms()[rootSlot].translationVec();
        const f64 r = std::max(1e-5, cam.worldPerPixelAt(p, std::max(paneH, 1u)) * 12.0);
        bounds.add({p.x - r, p.y - r, p.z - r});
        bounds.add({p.x + r, p.y + r, p.z + r});
    }
    outLo = bounds.min;
    outHi = bounds.max;
    return !bounds.empty();
}

void appendProjectedBoundsFlashBox(Vec3d lo,
                                   Vec3d hi,
                                   const ViewportCamera& cam,
                                   Vec4f paneRectPx,
                                   f32 uiScale,
                                   u8 alphaByte,
                                   editor::GizmoDrawList& out) {
    if (alphaByte == 0u) return;
    const f64 paneW  = std::max<f64>(paneRectPx.z - paneRectPx.x, 1.0);
    const f64 paneH  = std::max<f64>(paneRectPx.w - paneRectPx.y, 1.0);
    const f64 aspect = paneW / paneH;

    const Vec3d camPos = cam.positionWorld();
    const Vec3f rF = cam.right();
    const Vec3f uF = cam.up();
    const Vec3f fF = cam.forward();
    const Vec3d r{rF.x, rF.y, rF.z};
    const Vec3d u{uF.x, uF.y, uF.z};
    const Vec3d f{fF.x, fF.y, fF.z};

    const bool ortho    = cam.isOrtho();
    const f64  nearP    = static_cast<f64>(cam.nearPlane());
    const f64  farP     = static_cast<f64>(cam.farPlane());
    const f64  halfH    = cam.orthoHalfHeight();
    const f64  halfW    = halfH * aspect;
    const f64  tanHalfY = std::tan(static_cast<f64>(cam.fovYRad()) * 0.5);
    const f64  invTanY  = 1.0 / std::max(tanHalfY, 1e-6);
    const f64  invTanX  = invTanY / std::max(aspect, 1e-6);

    struct ClipPt { f64 x, y, z, w; };
    ClipPt corners[8]{};
    for (u32 mask = 0u; mask < 8u; ++mask) {
        const Vec3d wp{
            (mask & 1u) ? hi.x : lo.x,
            (mask & 2u) ? hi.y : lo.y,
            (mask & 4u) ? hi.z : lo.z
        };
        const Vec3d rel = wp - camPos;
        const f64 vx = dot(rel, r);
        const f64 vy = dot(rel, u);
        const f64 vz = dot(rel, f);
        if (ortho) {
            corners[mask] = {vx / halfW, vy / halfH, vz, 1.0};
        } else {
            corners[mask] = {vx * invTanX, vy * invTanY, vz, vz};
        }
    }

    auto evalPlanes = [&](const ClipPt& p, f64 outP[6]) {
        outP[0] = p.w + p.x;
        outP[1] = p.w - p.x;
        outP[2] = p.w + p.y;
        outP[3] = p.w - p.y;
        outP[4] = p.z - nearP;
        outP[5] = farP - p.z;
    };

    constexpr u32 kEdges[12][2] = {
        {0,1},{0,2},{0,4},{1,3},{1,5},{2,3},
        {2,6},{3,7},{4,5},{4,6},{5,7},{6,7}
    };
    const u32 col   = packRgba8(0xFFu, 0xDAu, 0x00u, alphaByte); // Exact index.html #ffda00
    const f32 thick = std::max(1.0f, 1.0f * uiScale);
    const size_t beforeLines = out.lines.size();

    for (const auto& e : kEdges) {
        const ClipPt& p = corners[e[0]];
        const ClipPt& q = corners[e[1]];
        f64 A[6]{}, B[6]{};
        evalPlanes(p, A);
        evalPlanes(q, B);
        f64 tLo = 0.0, tHi = 1.0;
        for (int k = 0; k < 6; ++k) {
            if (A[k] < 0.0 && B[k] < 0.0) { tHi = -1.0; break; }
            if (A[k] < 0.0) tLo = std::max(tLo, A[k] / (A[k] - B[k]));
            else if (B[k] < 0.0) tHi = std::min(tHi, A[k] / (A[k] - B[k]));
        }
        if (tLo > tHi) continue;
        auto toPx = [&](f64 t) -> Vec2f {
            const f64 x = p.x + (q.x - p.x) * t;
            const f64 y = p.y + (q.y - p.y) * t;
            const f64 w = p.w + (q.w - p.w) * t;
            const f64 invW = (std::abs(w) > 1e-12) ? (1.0 / w) : 0.0;
            return {
                static_cast<f32>(paneRectPx.x + (x * invW * 0.5 + 0.5) * paneW),
                static_cast<f32>(paneRectPx.y + (0.5 - y * invW * 0.5) * paneH)
            };
        };
        const Vec2f p0 = toPx(tLo);
        const Vec2f p1 = toPx(tHi);
        if (std::isfinite(p0.x) && std::isfinite(p0.y) && std::isfinite(p1.x) && std::isfinite(p1.y)) {
            out.lines.push_back({p0, p1, thick, col});
        }
    }

    if (out.lines.size() == beforeLines) {
        bool allFinite = true;
        f64 cp[8][6]{};
        for (u32 i = 0u; i < 8u; ++i) {
            const ClipPt& c = corners[i];
            if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || !std::isfinite(c.w)) {
                allFinite = false;
                break;
            }
            evalPlanes(c, cp[i]);
        }
        bool rejected = !allFinite;
        for (int k = 0; !rejected && k < 6; ++k) {
            bool allOut = true;
            for (u32 i = 0u; i < 8u; ++i) {
                if (cp[i][k] >= 0.0) { allOut = false; break; }
            }
            if (allOut) rejected = true;
        }
        if (!rejected) {
            bool intersects = false;
            constexpr u32 kFaces[6][4] = {
                {0,1,3,2},{4,5,7,6},{0,1,5,4},{2,3,7,6},{0,2,6,4},{1,3,7,5}
            };
            for (const auto& face : kFaces) {
                ClipPt poly[16]{};
                ClipPt next[16]{};
                int count = 4;
                for (int i = 0; i < 4; ++i) poly[i] = corners[face[i]];
                for (int k = 0; k < 6 && count > 0; ++k) {
                    int nextCount = 0;
                    for (int i = 0; i < count; ++i) {
                        const ClipPt& a = poly[i];
                        const ClipPt& b = poly[(i + 1) % count];
                        f64 pa[6]{}, pb[6]{};
                        evalPlanes(a, pa);
                        evalPlanes(b, pb);
                        const f64 da = pa[k];
                        const f64 db = pb[k];
                        if (da >= 0.0 && nextCount < 16) next[nextCount++] = a;
                        if ((da >= 0.0) != (db >= 0.0) && nextCount < 16) {
                            const f64 t = da / (da - db);
                            next[nextCount++] = {
                                a.x + (b.x - a.x) * t,
                                a.y + (b.y - a.y) * t,
                                a.z + (b.z - a.z) * t,
                                a.w + (b.w - a.w) * t
                            };
                        }
                    }
                    count = nextCount;
                    for (int i = 0; i < count; ++i) poly[i] = next[i];
                }
                if (count >= 3) { intersects = true; break; }
            }
            if (!intersects) {
                const ClipPt& v0 = corners[0];
                const Vec3d e0{corners[1].x - v0.x, corners[1].y - v0.y, corners[1].z - v0.z};
                const Vec3d e1{corners[2].x - v0.x, corners[2].y - v0.y, corners[2].z - v0.z};
                const Vec3d e2{corners[4].x - v0.x, corners[4].y - v0.y, corners[4].z - v0.z};
                const Vec3d d{-v0.x, -v0.y, 0.5 * (nearP + farP) - v0.z};
                auto det3 = [](Vec3d a, Vec3d b, Vec3d c) {
                    return a.x * (b.y * c.z - b.z * c.y)
                         - b.x * (a.y * c.z - a.z * c.y)
                         + c.x * (a.y * b.z - a.z * b.y);
                };
                const f64 det = det3(e0, e1, e2);
                if (std::abs(det) > 1e-30) {
                    const f64 uC = det3(d, e1, e2) / det;
                    const f64 vC = det3(e0, d, e2) / det;
                    const f64 wC = det3(e0, e1, d) / det;
                    if (uC >= 0.0 && uC <= 1.0 && vC >= 0.0 && vC <= 1.0 && wC >= 0.0 && wC <= 1.0) {
                        intersects = true;
                    }
                }
            }
            if (intersects) {
                const f32 inset = std::max(1.0f, 1.0f * uiScale);
                const f32 x0 = paneRectPx.x + inset;
                const f32 y0 = paneRectPx.y + inset;
                const f32 x1 = std::max(x0, paneRectPx.z - inset);
                const f32 y1 = std::max(y0, paneRectPx.w - inset);
                out.lines.push_back({{x0, y0}, {x1, y0}, thick, col});
                out.lines.push_back({{x1, y0}, {x1, y1}, thick, col});
                out.lines.push_back({{x1, y1}, {x0, y1}, thick, col});
                out.lines.push_back({{x0, y1}, {x0, y0}, thick, col});
            }
        }
    }
}

void appendSelectionBoundsFlashForPane(const SceneStore& scene,
                                       const SceneAssets& assets,
                                       const ViewportCamera& cam,
                                       Vec4f paneRectPx,
                                       f32 uiScale,
                                       u8 alphaByte,
                                       editor::GizmoDrawList& out) {
    if (alphaByte == 0u || scene.selectedCount() == 0u) return;
    const u32 paneH = static_cast<u32>(std::max(1.0f, paneRectPx.w - paneRectPx.y));
    const auto& roots = scene.selectedTransformRootsCached();
    if (roots.empty()) return;
    constexpr size_t kMaxIndividualBoxes = 64u;
    if (roots.size() <= kMaxIndividualBoxes) {
        for (EntityId rid : roots) {
            Vec3d lo{}, hi{};
            if (computeEntityTightWorldAabb(scene, assets, rid, cam, paneH, lo, hi)) {
                appendProjectedBoundsFlashBox(lo, hi, cam, paneRectPx, uiScale, alphaByte, out);
            }
        }
    } else {
        // Cached union world AABB for large multi-selections (e.g. Ctrl+A on 500k scene):
        // computed once per (selectionRevision, structureRevision, transformRevision) in O(N) using sphere bounds.
        static u64   sUnionSelRev    = 0;
        static u64   sUnionStructRev = 0;
        static u64   sUnionTransRev  = 0;
        static Vec3d sUnionLo{};
        static Vec3d sUnionHi{};
        static bool  sUnionValid     = false;

        const u64 selRev    = scene.selectionRevision();
        const u64 structRev = scene.structureRevision();
        const u64 transRev  = scene.transformRevision();
        if (!sUnionValid || sUnionSelRev != selRev || sUnionStructRev != structRev || sUnionTransRev != transRev) {
            Vec3d uLo{1e30, 1e30, 1e30}, uHi{-1e30, -1e30, -1e30};
            bool any = false;
            const auto& worlds  = scene.worldTransforms();
            const auto& spheres = scene.localSpheres();
            for (EntityId rid : roots) {
                const u32 slot = scene.toDense(rid);
                if (slot >= worlds.size()) continue;
                const u32 mi = scene.meshIndices()[slot];
                const Mat4d w  = scene.placedEntityWorld(rid, worlds[slot]);
                const auto&  ls = spheres[slot];
                const Vec3d  wc = (mi != kInvalidU32) ? w.transformPoint({ls.x, ls.y, ls.z}) : w.translationVec();
                const f64    r  = (mi != kInvalidU32) ? std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 1e-4) : 1e-4;
                uLo.x = std::min(uLo.x, wc.x - r); uLo.y = std::min(uLo.y, wc.y - r); uLo.z = std::min(uLo.z, wc.z - r);
                uHi.x = std::max(uHi.x, wc.x + r); uHi.y = std::max(uHi.y, wc.y + r); uHi.z = std::max(uHi.z, wc.z + r);
                any = true;
            }
            sUnionSelRev    = selRev;
            sUnionStructRev = structRev;
            sUnionTransRev  = transRev;
            sUnionLo        = uLo;
            sUnionHi        = uHi;
            sUnionValid     = any;
        }
        if (sUnionValid) appendProjectedBoundsFlashBox(sUnionLo, sUnionHi, cam, paneRectPx, uiScale, alphaByte, out);
    }
}

bool computeSelectionOrSceneBoundsD(const SceneStore& scene, Vec3d& outMin, Vec3d& outMax) {
    constexpr f64 inf = std::numeric_limits<f64>::infinity();
    outMin = {inf, inf, inf};
    outMax = {-inf, -inf, -inf};
    bool any = false;
    auto expandSlot = [&](u32 slot) {
        if (scene.meshIndices()[slot] == kInvalidU32) return;
        const auto& ls = scene.localSpheres()[slot];
        const Mat4d w = scene.placedEntityWorld(scene.entityIds()[slot], scene.worldTransforms()[slot]);
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f64 r = std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 0.0);
        outMin.x = std::min(outMin.x, wc.x - r);
        outMin.y = std::min(outMin.y, wc.y - r);
        outMin.z = std::min(outMin.z, wc.z - r);
        outMax.x = std::max(outMax.x, wc.x + r);
        outMax.y = std::max(outMax.y, wc.y + r);
        outMax.z = std::max(outMax.z, wc.z + r);
        any = true;
    };

    if (scene.selectedCount() > 0) {
        for (EntityId id : scene.selectedEntities()) {
            if (!scene.isAlive(id)) continue;
            expandSlot(scene.toDense(id));
            // Also include generator descendants if a Group/Symmetry/Cloner is selected
            for (EntityId child : scene.subtreeOf(id)) {
                if (scene.isAlive(child)) expandSlot(scene.toDense(child));
            }
        }
    }
    if (!any) {
        const u32 lim = scene.count();
        for (u32 i = 0; i < lim; ++i) expandSlot(i);
    }
    return any;
}

bool computeSelectionOrSceneBounds(const SceneStore& scene, Aabb3f& outBox) {
    outBox = {};
    Vec3d lo{}, hi{};
    if (!computeSelectionOrSceneBoundsD(scene, lo, hi)) return false;
    outBox.expand(lo.toFloat());
    outBox.expand(hi.toFloat());
    return true;
}

void frameSelectionOrScene(const SceneStore& scene, ViewportCamera& cam) {
    Vec3d lo{}, hi{};
    if (computeSelectionOrSceneBoundsD(scene, lo, hi)) {
        const u8 webKind = editor::view::sceneViewKindOrdToWebKind(static_cast<u8>(cam.viewKind()));
        const auto plan = editor::view::planCameraFraming(
            webKind, lo * 1000.0, hi * 1000.0,
            cam.yawRad(), cam.pitchRad(), 0.0, cam.fovYRad() * (180.0 / 3.14159265358979323846),
            1.0, {0.0, 0.0, 0.0});
        if (plan.valid) {
            cam.frameBounds(plan.targetMm * 0.001, plan.radiusMm * 0.001 * 1.45);
        } else {
            const Vec3d c = (lo + hi) * 0.5;
            cam.frameBounds(c, length(hi - lo) * 0.5 * 1.45);
        }
    } else if (cam.isOrtho()) {
        cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
    } else {
        cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
    }
}

void frameAllPanes(const SceneStore& scene, std::array<ViewportPane, 4>& panes) {
    Vec3d lo{}, hi{};
    const bool any = computeSelectionOrSceneBoundsD(scene, lo, hi);
    for (auto& p : panes) {
        if (any) {
            const u8 webKind = editor::view::sceneViewKindOrdToWebKind(static_cast<u8>(p.cam.viewKind()));
            const auto plan = editor::view::planCameraFraming(
                webKind, lo * 1000.0, hi * 1000.0,
                p.cam.yawRad(), p.cam.pitchRad(), 0.0, p.cam.fovYRad() * (180.0 / 3.14159265358979323846),
                1.0, {0.0, 0.0, 0.0});
            if (plan.valid) {
                p.cam.frameBounds(plan.targetMm * 0.001, plan.radiusMm * 0.001 * 1.45);
            } else {
                const Vec3d c = (lo + hi) * 0.5;
                p.cam.frameBounds(c, length(hi - lo) * 0.5 * 1.45);
            }
        } else if (p.cam.isOrtho()) {
            p.cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
        } else {
            p.cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
        }
    }
}

} // namespace frame::app

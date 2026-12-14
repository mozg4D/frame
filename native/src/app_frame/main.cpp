#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "core/utf8_path.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"
#include "editor/selection_tools.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/primitives.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/uv_tools.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/embedded_bundle.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "io/extra_io.hpp"
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/player_overlay.hpp"
#include "io/step_io.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/gpu_quad_patch.hpp"
#include "render/gpu_spline_patch.hpp"
#include "render/material_system.hpp"
#include "render/mp4_video_writer.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include "ui/editor_ui.hpp"
#include "ui/scene_control_host.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/yoga_ui.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

FRAME_EXPORT_DX12_AGILITY_SDK()

namespace {

using namespace frame;

struct SceneAssets {
    std::vector<CanonicalMesh>    canonical;
    std::vector<MeshletizedMesh>  meshlets;
    std::vector<BoundingSphere4f> spheres;
    std::vector<u8>               slotAlive;
    std::vector<u32>              freeSlots; // Sorted descending so back() pops lowest free index

    void clear() {
        canonical.clear();
        meshlets.clear();
        spheres.clear();
        slotAlive.clear();
        freeSlots.clear();
    }

    void syncAppendedFromCanonical() {
        if (canonical.size() < meshlets.size()) {
            meshlets.resize(canonical.size());
            spheres.resize(canonical.size());
            slotAlive.resize(canonical.size());
            std::erase_if(freeSlots, [&](u32 idx) { return idx >= canonical.size(); });
        }
        while (slotAlive.size() < canonical.size()) slotAlive.push_back(1u);
        while (spheres.size() < canonical.size())   spheres.push_back(canonical[spheres.size()].sphere);
        while (meshlets.size() < canonical.size()) {
            const u32 idx = static_cast<u32>(meshlets.size());
            meshlets.push_back(buildMeshlets(canonical[idx]));
        }
    }

    u32 addMesh(CanonicalMesh cm) {
        syncAppendedFromCanonical();
        while (!freeSlots.empty()) {
            const u32 idx = freeSlots.back();
            freeSlots.pop_back();
            if (idx < canonical.size() && idx < slotAlive.size() && slotAlive[idx] == 0u) {
                spheres[idx]   = cm.sphere;
                meshlets[idx]  = buildMeshlets(cm);
                canonical[idx] = std::move(cm);
                slotAlive[idx] = 1u;
                return idx;
            }
        }
        const u32 idx = static_cast<u32>(canonical.size());
        spheres.push_back(cm.sphere);
        meshlets.push_back(buildMeshlets(cm));
        canonical.push_back(std::move(cm));
        slotAlive.push_back(1u);
        return idx;
    }

    void rebuildMesh(u32 idx) {
        syncAppendedFromCanonical();
        if (idx >= canonical.size()) return;
        slotAlive[idx] = 1u;
        spheres[idx]   = canonical[idx].sphere;
        meshlets[idx]  = buildMeshlets(canonical[idx]);
    }

    u32 collectGarbage(const SceneStore& scene,
                       std::vector<u8>& outRefMask,
                       std::vector<u8>& outLiveMask) {
        syncAppendedFromCanonical();
        const u32 n = static_cast<u32>(canonical.size());
        scene.collectReferencedMeshSlots(n, outRefMask);
        scene.collectLiveMeshSlots(n, outLiveMask);
        u32 reclaimed = 0u;
        for (u32 i = 0; i < n; ++i) {
            if (outRefMask[i] == 0u) {
                if (slotAlive[i] != 0u || !canonical[i].positions.empty() || !meshlets[i].vertices.empty()) {
                    canonical[i] = CanonicalMesh{};
                    meshlets[i]  = MeshletizedMesh{};
                    spheres[i]   = {};
                    slotAlive[i] = 0u;
                    ++reclaimed;
                }
            } else {
                slotAlive[i] = 1u;
                if (outLiveMask[i] != 0u && meshlets[i].vertices.empty() && !canonical[i].positions.empty()) {
                    spheres[i]  = canonical[i].sphere;
                    meshlets[i] = buildMeshlets(canonical[i]);
                }
            }
        }
        u32 newSize = n;
        while (newSize > 0u && slotAlive[newSize - 1u] == 0u) {
            --newSize;
        }
        if (newSize < n) {
            canonical.resize(newSize);
            meshlets.resize(newSize);
            spheres.resize(newSize);
            slotAlive.resize(newSize);
            outRefMask.resize(newSize);
            outLiveMask.resize(newSize);
        }
        freeSlots.clear();
        for (u32 idx = newSize; idx > 0u; --idx) {
            if (slotAlive[idx - 1u] == 0u) freeSlots.push_back(idx - 1u);
        }
        return reclaimed;
    }
};

struct ViewportPane {
    ViewportCamera          cam{ViewKind::Perspective};
    render::ViewportTargets targets;
    Vec4f                   rectPx{};
    render::ShadingMode     shadingMode = render::ShadingMode::SolidIsoparms;
};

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
    outLo = {1e30, 1e30, 1e30};
    outHi = {-1e30, -1e30, -1e30};
    bool any = false;

    auto expandPt = [&](Vec3d p) {
        outLo.x = std::min(outLo.x, p.x); outLo.y = std::min(outLo.y, p.y); outLo.z = std::min(outLo.z, p.z);
        outHi.x = std::max(outHi.x, p.x); outHi.y = std::max(outHi.y, p.y); outHi.z = std::max(outHi.z, p.z);
        any = true;
    };
    auto expandLocalBox = [&](const Aabb3f& b, const Mat4d& world) {
        if (b.min.x > b.max.x || b.min.y > b.max.y || b.min.z > b.max.z) return;
        for (u32 m = 0; m < 8u; ++m) {
            const Vec3d lp{
                (m & 1u) ? static_cast<f64>(b.max.x) : static_cast<f64>(b.min.x),
                (m & 2u) ? static_cast<f64>(b.max.y) : static_cast<f64>(b.min.y),
                (m & 4u) ? static_cast<f64>(b.max.z) : static_cast<f64>(b.min.z)
            };
            expandPt(world.transformPoint(lp));
        }
    };
    auto expandEntitySlot = [&](u32 slot, const Mat4d& world) {
        const u32 mi = scene.meshIndices()[slot];
        if (mi < assets.canonical.size() && assets.canonical[mi].bounds.min.x <= assets.canonical[mi].bounds.max.x) {
            expandLocalBox(assets.canonical[mi].bounds, world);
            return;
        }
        if (const auto* sd = scene.splineData(scene.entityIds()[slot]); sd && !sd->cage.vertices.empty()) {
            const Aabb3f sb = spline_edit::computeCageAabb(sd->cage);
            expandLocalBox(sb, world);
            return;
        }
        if (mi != kInvalidU32) {
            const auto& ls = scene.localSpheres()[slot];
            const Vec3d wc = world.transformPoint({ls.x, ls.y, ls.z});
            const f64 r = std::max(static_cast<f64>(ls.r) * world.maxAxisScale(), 1e-4);
            expandPt({wc.x - r, wc.y - r, wc.z - r});
            expandPt({wc.x + r, wc.y + r, wc.z + r});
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
                        expandLocalBox(assets.canonical[occ.meshIndex].bounds, occ.world);
                    }
                }
            }
        }
        if (!any) {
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

    if (!any) {
        const Vec3d p = scene.worldTransforms()[rootSlot].translationVec();
        const f64 r = std::max(1e-5, cam.worldPerPixelAt(p, std::max(paneH, 1u)) * 12.0);
        expandPt({p.x - r, p.y - r, p.z - r});
        expandPt({p.x + r, p.y + r, p.z + r});
    }
    return any;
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
    const f64  halfH    = std::max(cam.orthoHalfHeight(), 1e-6);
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
    const auto& roots = scene.selectedRootsCached();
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
                const Mat4d& w  = worlds[slot];
                const auto&  ls = spheres[slot];
                const Vec3d  wc = w.transformPoint({ls.x, ls.y, ls.z});
                const f64    r  = std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 1e-4);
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

bool computeSelectionOrSceneBounds(const SceneStore& scene, Aabb3f& outBox) {
    outBox = {};
    bool any = false;
    auto expandSlot = [&](u32 slot) {
        if (scene.meshIndices()[slot] == kInvalidU32) return;
        const auto& ls = scene.localSpheres()[slot];
        const Mat4d& w = scene.worldTransforms()[slot];
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f32 r = static_cast<f32>(std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 1e-4));
        outBox.expand({static_cast<f32>(wc.x) - r, static_cast<f32>(wc.y) - r, static_cast<f32>(wc.z) - r});
        outBox.expand({static_cast<f32>(wc.x) + r, static_cast<f32>(wc.y) + r, static_cast<f32>(wc.z) + r});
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
        const u32 lim = std::min<u32>(scene.count(), 4096u);
        for (u32 i = 0; i < lim; ++i) expandSlot(i);
    }
    return any;
}

void frameSelectionOrScene(const SceneStore& scene, ViewportCamera& cam) {
    Aabb3f box{};
    if (computeSelectionOrSceneBounds(scene, box)) {
        const Vec3f c = box.center();
        cam.frameBounds({c.x, c.y, c.z}, std::max(box.radius() * 1.45f, 1e-4f));
    } else if (cam.isOrtho()) {
        cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
    } else {
        cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
    }
}

void frameAllPanes(const SceneStore& scene, std::array<ViewportPane, 4>& panes) {
    Aabb3f box{};
    const bool any = computeSelectionOrSceneBounds(scene, box);
    for (auto& p : panes) {
        if (any) {
            const Vec3f c = box.center();
            p.cam.frameBounds({c.x, c.y, c.z}, std::max(box.radius() * 1.45f, 1e-4f));
        } else if (p.cam.isOrtho()) {
            p.cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
        } else {
            p.cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
        }
    }
}

struct MeshComponentHover {
    bool               valid       = false;
    EntityId           owner       = EntityId::invalid();
    u32                logicalVert = kInvalidU32;
    mesh_edit::EdgeKey edge{};
    u32                triIndex    = kInvalidU32;
    void clear() { *this = {}; }
};

struct SplineControlHover {
    bool                        valid         = false;
    EntityId                    owner         = EntityId::invalid();
    spline_edit::SplinePickKind kind          = spline_edit::SplinePickKind::None;
    u32                         index         = kInvalidU32;
    bool                        handleIsStart = false;
    u32                         patchCellId   = kInvalidU32;
    void clear() { *this = {}; }
};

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

        for (const auto& c : cands) {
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
        for (const auto& c : cands) {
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
                                    bool edgeOnOnly = false,
                                    ActiveSymmetryOccurrence* outSymOcc = nullptr) {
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
                           const MeshComponentHover* hover = nullptr,
                           std::span<const mesh_edit::EdgeKey> toolHighlightEdges = {}) {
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
static // Walks up through Group containers to detect whether a Spline/ParamSpline is consumed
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
                                        f32* outViewDepth = nullptr,
                                        EntityId* outEntity = nullptr) {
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
                                   const SplineControlHover* spHover = nullptr,
                                   EntityId drawEntity = EntityId::invalid(),
                                   u32 drawLastVert = kInvalidU32,
                                   const Vec3d* drawPendingOutHandle = nullptr) {
    // 1. Control vertices & Bezier handles only (all 3D spline curves render hardware depth-tested via
    //    msMeshEdgeLines + collectWorldSplineLines!). Strictly bounded so UiRenderer::kMaxQuads never overflows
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

} // namespace

int main(int argc, char** argv) {
    u32  initialCount    = 500000;
    bool enableDebugGpu  = false;
    bool benchmarkMode   = false;
    bool benchmarkOps    = false;
    bool staticCamera    = false;
    bool overviewCamera  = false;
    bool initialAutoLod  = false;
    bool initialSolid    = false;
    bool initialIso      = false;
    bool initialWireSolid = false;
    bool initialWireOnly = false;
    bool initialRender   = false;
    bool initialRenderW  = false;
    bool initialRenderI  = false;
    bool initialQuad     = false;
    bool selectFirst     = false;
    bool hideUi          = false;
    bool aiExitAfterRun  = false;
    bool aiPipeMode      = false;
    bool initialCurves   = false;
    bool initialUv       = false;
    bool initialControl  = false;
    bool initialDoc      = false;
    bool initialHelp     = false;
    ui::PanelTab initialTab = ui::PanelTab::Objects;
    u32  initialSpp        = 1;
    u32  benchmarkFrames   = 90;
    bool hasExplicitFrames = false;
    ViewKind initialViewKind = ViewKind::Perspective;
    gpu::DlssQuality initialDlssQuality = gpu::DlssQuality::Quality;
    render::PathTracerDenoiser initialDenoiser = render::PathTracerDenoiser::AutoDlssRR;
    std::filesystem::path screenshotPath;
    std::filesystem::path openFilePath;
    std::filesystem::path mergeFilePath;
    std::filesystem::path aiScriptPath;
    std::filesystem::path playerPayloadPath;

    // Parse UTF-16 Windows command line into UTF-8 arguments so Unicode/Cyrillic paths work on any locale (BUG-P016).
    std::vector<std::string> utf8Args;
    {
        const wchar_t* cmdW = GetCommandLineW();
        if (cmdW) {
            auto wideToUtf8 = [](const std::wstring& ws) -> std::string {
                if (ws.empty()) return {};
                const int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
                if (n <= 0) return {};
                std::string out(static_cast<size_t>(n), '\0');
                WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
                return out;
            };
            const wchar_t* p = cmdW;
            while (*p) {
                while (*p == L' ' || *p == L'\t') ++p;
                if (!*p) break;
                std::wstring tok;
                bool inQuotes = false;
                while (*p) {
                    if (*p == L'"') { inQuotes = !inQuotes; ++p; continue; }
                    if (!inQuotes && (*p == L' ' || *p == L'\t')) break;
                    tok.push_back(*p++);
                }
                utf8Args.push_back(wideToUtf8(tok));
            }
        }
        if (utf8Args.empty()) {
            for (int i = 0; i < argc; ++i) utf8Args.emplace_back(argv[i]);
        }
    }

    for (size_t i = 1; i < utf8Args.size(); ++i) {
        std::string_view arg(utf8Args[i]);
        if (arg == "--debug-gpu") enableDebugGpu = true;
        else if (arg == "--benchmark") benchmarkMode = true;
        else if (arg == "--benchmark-ops") { benchmarkMode = true; benchmarkOps = true; }
        else if (arg == "--static-cam") staticCamera = true;
        else if (arg == "--overview") overviewCamera = true;
        else if (arg == "--lod") initialAutoLod = true;
        else if (arg == "--solid") initialSolid = true;
        else if (arg == "--isoparms") initialIso = true;
        else if (arg == "--solid-wire") initialWireSolid = true;
        else if (arg == "--wire") initialWireOnly = true;
        else if (arg == "--render") initialRender = true;
        else if (arg == "--render-wire") initialRenderW = true;
        else if (arg == "--render-iso") initialRenderI = true;
        else if (arg == "--quad") initialQuad = true;
        else if (arg == "--select-first") selectFirst = true;
        else if (arg == "--no-ui") hideUi = true;
        else if (arg == "--ai-exit") aiExitAfterRun = true;
        else if (arg == "--ai-pipe") aiPipeMode = true;
        else if (arg == "--curves") initialCurves = true;
        else if (arg == "--uv") initialUv = true;
        else if (arg == "--control") initialControl = true;
        else if (arg == "--doc") initialDoc = true;
        else if (arg == "--help-ui") initialHelp = true;
        else if (arg == "--tab=attr")  initialTab = ui::PanelTab::Attributes;
        else if (arg == "--tab=obj")   initialTab = ui::PanelTab::Objects;
        else if (arg == "--tab=mated") initialTab = ui::PanelTab::MatEditor;
        else if (arg == "--tab=mats")  initialTab = ui::PanelTab::Materials;
        else if (arg == "--tab=tex")   initialTab = ui::PanelTab::Textures;
        else if (arg == "--tab=plg")   initialTab = ui::PanelTab::Plugins;
        else if (arg == "--view=top")   initialViewKind = ViewKind::Top;
        else if (arg == "--view=front") initialViewKind = ViewKind::Front;
        else if (arg == "--view=right") initialViewKind = ViewKind::Right;
        else if (arg == "--view=persp") initialViewKind = ViewKind::Perspective;
        else if (arg == "--dlss-off") {
            initialDlssQuality = gpu::DlssQuality::Off;
            initialDenoiser    = render::PathTracerDenoiser::Progressive;
        } else if (arg == "--dlss-dlaa")     initialDlssQuality = gpu::DlssQuality::DLAA;
        else if (arg == "--dlss-quality")    initialDlssQuality = gpu::DlssQuality::Quality;
        else if (arg == "--dlss-balanced")   initialDlssQuality = gpu::DlssQuality::Balanced;
        else if (arg == "--dlss-perf")       initialDlssQuality = gpu::DlssQuality::Performance;
        else if (arg == "--dlss-sr")         initialDenoiser    = render::PathTracerDenoiser::DlssSR;
        else if (arg.starts_with("--spp=")) {
            initialSpp = std::clamp<u32>(static_cast<u32>(std::strtoul(std::string(arg.substr(6)).c_str(), nullptr, 10)), 1u, 16u);
        } else if (arg.starts_with("--count=")) {
            initialCount = static_cast<u32>(std::strtoul(std::string(arg.substr(8)).c_str(), nullptr, 10));
        } else if (arg.starts_with("--frames=")) {
            benchmarkFrames   = static_cast<u32>(std::strtoul(std::string(arg.substr(9)).c_str(), nullptr, 10));
            hasExplicitFrames = true;
        } else if (arg.starts_with("--screenshot=")) {
            screenshotPath = pathFromUtf8(arg.substr(13));
        } else if (arg.starts_with("--open=")) {
            openFilePath = pathFromUtf8(arg.substr(7));
        } else if (arg.starts_with("--merge=")) {
            mergeFilePath = pathFromUtf8(arg.substr(8));
        } else if (arg.starts_with("--ai-script=")) {
            aiScriptPath = pathFromUtf8(arg.substr(12));
        } else if (arg.starts_with("--player-payload=")) {
            playerPayloadPath = pathFromUtf8(arg.substr(17));
        }
    }

    wchar_t exePathBuf[MAX_PATH * 4]{};
    GetModuleFileNameW(nullptr, exePathBuf, static_cast<DWORD>(std::size(exePathBuf)));
    const std::filesystem::path exePath   = std::filesystem::path(exePathBuf);
    const std::filesystem::path exeDir    = exePath.parent_path();
    const std::filesystem::path agilitySdkDir = gpu::ensureEmbeddedAgilitySdk(exeDir);
    if (!agilitySdkDir.empty()) {
        int forwardedCode = 0;
        if (gpu::relaunchFromAgilityCacheIfNeeded(exePath, agilitySdkDir, forwardedCode)) {
            return forwardedCode;
        }
    }

    // Prevent GPU driver / NVIDIA NGX helpers (e.g., nvngx_update.exe) from inheriting our stdout/stderr pipes.
    for (DWORD stdId : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        HANDLE h = GetStdHandle(stdId);
        if (h && h != INVALID_HANDLE_VALUE) {
            SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
        }
    }

    // Hide the empty auto-created console window when double-clicked directly from Windows Explorer
    // (preserves stdout/stderr when launched from cmd/PowerShell or with CLI flags like --ai-pipe / --screenshot!)
    const bool onlyForwardedPayloadArg = (utf8Args.size() == 2u && !playerPayloadPath.empty());
    if (argc <= 1 || onlyForwardedPayloadArg) {
        DWORD procIds[4]{};
        if (GetConsoleProcessList(procIds, 4u) == 1u) {
            FreeConsole();
        }
    }

    gpu::Win32Window::initProcessDpiAwareness();

    const std::filesystem::path shaderDir = exeDir / "shaders";
    const std::filesystem::path embeddedAssetsDir = gpu::ensureEmbeddedAssets(exeDir);
    const std::filesystem::path overlaySourceExePath = playerPayloadPath.empty() ? exePath : playerPayloadPath;

    io::setHostOverlayExecutablePath(overlaySourceExePath);
    io::setEmbeddedAssetLookup([overlaySourceExePath](std::string_view relPath, std::vector<u8>& outBytes) -> bool {
        if (gpu::readEmbeddedFile(relPath, outBytes)) return true;
        if (!overlaySourceExePath.empty() && io::readOverlayEntry(overlaySourceExePath, relPath, outBytes)) return true;
        return false;
    });

    io::OverlayInfo hostOverlayInfo{};
    io::inspectPlayerOverlay(overlaySourceExePath, hostOverlayInfo);
    const bool exePlayerMode = hostOverlayInfo.isPlayerMode();
    io::PlayerManifest exePlayerManifest{};
    std::filesystem::path exePlayerFilesRoot;
    std::filesystem::path exePlayerAssetsRoot;
    if (exePlayerMode) {
        hideUi          = true;
        initialQuad     = false;
        initialViewKind = ViewKind::Perspective;
        std::vector<u8> manBytes;
        if (io::readOverlayEntry(overlaySourceExePath, "manifest.json", manBytes, "player")) {
            io::parsePlayerManifestJson(
                std::string_view(reinterpret_cast<const char*>(manBytes.data()), manBytes.size()),
                exePlayerManifest);
        }
        if (exePlayerManifest.title.empty()) {
            exePlayerManifest.title = pathToUtf8(overlaySourceExePath.stem());
        }
        wchar_t hexBuf[32]{};
        std::swprintf(hexBuf, 32, L"%016llx", static_cast<unsigned long long>(hostOverlayInfo.payloadChecksum));
        exePlayerFilesRoot  = gpu::getFrameAppCacheRoot() / L"player_cache" / hexBuf / L"files";
        exePlayerAssetsRoot = exePlayerFilesRoot / L"assets";
        std::string exErr;
        if (!io::extractOverlayEntries(overlaySourceExePath, "player", "files/", exePlayerFilesRoot, &exErr)) {
            std::fprintf(stderr, "[FramePlayer] Failed extracting packed player files: %s\n", exErr.c_str());
        }
    }

    JobSystem jobs;
    std::printf("[FrameNative] JobSystem ready with %u threads | Shaders: %s\n",
                jobs.threadCount(),
                std::filesystem::is_directory(shaderDir) ? pathToUtf8(shaderDir).c_str() : "<embedded>");

    const bool isHeadlessAiBoot = aiPipeMode || (!aiScriptPath.empty() && aiExitAfterRun);
    const bool isStandaloneShot = !isHeadlessAiBoot && !benchmarkMode && !screenshotPath.empty();
    const bool wantInitialRender = initialRender || initialRenderW || initialRenderI;
    const bool skipStreamline   = isHeadlessAiBoot ||
                                  ((isStandaloneShot || benchmarkMode) &&
                                   (!wantInitialRender || initialDlssQuality == gpu::DlssQuality::Off));

    // Initialize NVIDIA Streamline BEFORE DXGI/D3D12 creation (skip in headless AI RPC / non-DXR standalone screenshot for fast startup!)
    gpu::StreamlineBridge streamline;
    if (!skipStreamline) {
        streamline.initEarly(exeDir);
    }

    auto showStartupErrorDialog = [&](const std::string& msg) {
        if (isHeadlessAiBoot) return;
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, msg.c_str(), -1, nullptr, 0);
        std::wstring wmsg(static_cast<size_t>(std::max(wlen, 1)), L'\0');
        if (wlen > 0) MultiByteToWideChar(CP_UTF8, 0, msg.c_str(), -1, wmsg.data(), wlen);
        MessageBoxW(nullptr, wmsg.c_str(), L"Frame Native — Startup Error", MB_OK | MB_ICONERROR);
    };

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions dxOpts{};
    dxOpts.enableDebugLayer = enableDebugGpu;
    dxOpts.streamline       = skipStreamline ? nullptr : &streamline;
    dxOpts.agilitySdkDir    = agilitySdkDir;
    if (!dx12.init(dxOpts)) {
        const std::string err = dx12.lastError().empty()
            ? "DirectX 12 initialization failed. Please check that your GPU supports DirectX 12 Ultimate (Mesh Shaders) and drivers are up to date."
            : dx12.lastError();
        showStartupErrorDialog(err);
        return 1;
    }

    std::wstring initialWinTitle = L"Frame";
    if (exePlayerMode && !exePlayerManifest.title.empty()) {
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, exePlayerManifest.title.c_str(), -1, nullptr, 0);
        if (wlen > 1) {
            initialWinTitle.assign(static_cast<size_t>(wlen - 1), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, exePlayerManifest.title.c_str(), -1, initialWinTitle.data(), wlen);
        }
    }
    gpu::Win32Window mainWin;
    if (!mainWin.create(dx12, initialWinTitle.c_str(), 1440, 860, !isHeadlessAiBoot, !skipStreamline)) {
        std::fprintf(stderr, "Failed to create main Win32 window\n");
        showStartupErrorDialog("Failed to create DirectX 12 application window / swapchain.");
        return 1;
    }

    const bool deferSecondaryPsos = !benchmarkMode && !isHeadlessAiBoot && screenshotPath.empty() && !initialRender;

    render::VisBufRenderer renderer;
    renderer.init(dx12, shaderDir, deferSecondaryPsos);

    render::DxrPathTracer pathTracer;
    pathTracer.init(dx12, shaderDir, deferSecondaryPsos);

    render::Dx12SplinePatchGenerator gpuSplineGen;
    const bool gpuSplineReady = gpuSplineGen.init(dx12, shaderDir, deferSecondaryPsos);
    SceneStore::GpuSplinePatchFn gpuPatchFn;
    if (gpuSplineReady) {
        gpuPatchFn = [&gpuSplineGen](const SplineCageData& cage, const SplinePatchOptions& opts, CanonicalMesh& outMesh) -> bool {
            return gpuSplineGen.evaluateCageOnGpu(cage, opts, 1.0f, outMesh);
        };
    }

    render::Dx12QuadPatchSolver quadPatchSolver;
    const bool quadPatchGpuReady = quadPatchSolver.init(dx12, shaderDir, deferSecondaryPsos);

    // Idle background DX12 PSO precompiler (runs only while user is idle, pauses on interaction, reports 0..100%)
    struct IdleShaderPrecompiler {
        std::vector<std::function<void()>> tasks;
        std::mutex                         mtx;
        std::condition_variable            cv;
        std::thread                        worker;
        std::atomic<u32>                   completed{0u};
        std::atomic<u32>                   total{0u};
        std::atomic<bool>                  running{false};
        std::atomic<bool>                  done{true};
        bool                               idleAllowed = false;
        bool                               stopFlag    = false;
        f64                                doneAtSec   = -1.0;

        void start(std::vector<std::function<void()>> list) {
            tasks = std::move(list);
            total.store(static_cast<u32>(tasks.size()), std::memory_order_release);
            completed.store(0u, std::memory_order_release);
            if (tasks.empty()) {
                done.store(true, std::memory_order_release);
                return;
            }
            done.store(false, std::memory_order_release);
            stopFlag    = false;
            idleAllowed = false;
            worker = std::thread([this]() {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                for (size_t i = 0; i < tasks.size(); ++i) {
                    {
                        std::unique_lock<std::mutex> lk(mtx);
                        running.store(false, std::memory_order_release);
                        cv.wait(lk, [&]() { return stopFlag || idleAllowed; });
                        if (stopFlag) return;
                        running.store(true, std::memory_order_release);
                    }
                    try {
                        tasks[i]();
                    } catch (...) {}
                    completed.store(static_cast<u32>(i + 1u), std::memory_order_release);
                }
                running.store(false, std::memory_order_release);
                done.store(true, std::memory_order_release);
            });
        }

        void setIdle(bool isIdleNow) {
            if (done.load(std::memory_order_acquire)) return;
            std::lock_guard<std::mutex> lk(mtx);
            if (idleAllowed != isIdleNow) {
                idleAllowed = isIdleNow;
                if (idleAllowed) cv.notify_one();
            }
        }

        void stop() {
            {
                std::lock_guard<std::mutex> lk(mtx);
                stopFlag = true;
            }
            cv.notify_all();
            if (worker.joinable()) worker.join();
            running.store(false, std::memory_order_release);
        }

        void fillUiState(ui::EditorUiState& st, f64 nowSec) {
            const u32 tot = total.load(std::memory_order_acquire);
            if (tot == 0u) {
                st.shaderPrecompileActive = false;
                st.shaderPrecompilePct    = 100u;
                return;
            }
            const u32 comp = completed.load(std::memory_order_acquire);
            const u32 pct  = std::min(100u, (comp * 100u) / tot);
            st.shaderPrecompilePct = pct;
            if (done.load(std::memory_order_acquire)) {
                if (doneAtSec < 0.0) doneAtSec = nowSec;
                st.shaderPrecompileActive = (nowSec - doneAtSec) < 0.65;
            } else {
                st.shaderPrecompileActive = running.load(std::memory_order_acquire) || (comp > 0u && idleAllowed);
            }
        }
    } shaderPrecompiler;
    f64 lastUserActivitySec = Clock::nowSeconds();
    if (deferSecondaryPsos) {
        std::vector<std::function<void()>> psoTasks;
        for (u32 i = 0u; i < render::VisBufRenderer::kDeferredPsoCount; ++i) {
            psoTasks.push_back([&renderer, i]() { renderer.compileDeferredPso(i); });
        }
        if (pathTracer.isSupported()) {
            for (u32 i = 0u; i < render::DxrPathTracer::kDeferredPsoCount; ++i) {
                psoTasks.push_back([&pathTracer, i]() { pathTracer.compileDeferredPso(i); });
            }
        }
        if (gpuSplineReady) {
            for (u32 i = 0u; i < render::Dx12SplinePatchGenerator::kDeferredPsoCount; ++i) {
                psoTasks.push_back([&gpuSplineGen, i]() { gpuSplineGen.compileDeferredPso(i); });
            }
        }
        if (quadPatchGpuReady) {
            for (u32 i = 0u; i < render::Dx12QuadPatchSolver::kDeferredPsoCount; ++i) {
                psoTasks.push_back([&quadPatchSolver, i]() { quadPatchSolver.compileDeferredPso(i); });
            }
        }
        shaderPrecompiler.start(std::move(psoTasks));
    }
    cad::QuadPatchGpuSolveFn quadPatchGpuFn;
    if (quadPatchGpuReady) {
        quadPatchGpuFn = [&quadPatchSolver](const cad::QuadPatchGpuBvh& bvh,
                                            const cad::QuadPatchGpuTopo& topo,
                                            std::vector<Vec4f>& outPos,
                                            std::vector<Vec4f>& outHandles) -> bool {
            return quadPatchSolver.solve(bvh.generationId, bvh, topo, outPos, outHandles);
        };
    }

    render::MaterialSystem materials;
    materials.init(dx12);
    materials.setFallbackAssetDir(embeddedAssetsDir);

    ui::UiRenderer uiRenderer;
    uiRenderer.init(dx12, shaderDir);
    ui::YogaUiContext yogaUi;
    ui::EditorUi      editorUi;

    SceneStore             scene;
    SceneClipboard         clipboard;
    SceneAssets            assets;
    scene.setCanonicalMeshesRef(&assets.canonical);
    editor::CommandBus     cmdBus;
    editor::PluginHost     pluginHost;
    editor::TransformGizmo gizmo;
    editor::ClickStackPicker stackPicker;
    editor::GizmoDrawList  gizmoDrawList;
    editor::GizmoDrawList  componentOverlay;

    // Discover any local Frame plugins under plugins/*/manifest.json (and autonomous FRMP plugin:atomic fallback!)
    pluginHost.discover(exeDir / "plugins");
    pluginHost.discover(exeDir.parent_path().parent_path().parent_path() / "plugins");
    pluginHost.discover(std::filesystem::current_path() / "plugins");
    if (!pluginHost.find("atomic")) {
        std::vector<u8> atomicJsonBytes;
        if (io::readOverlayEntry(overlaySourceExePath, "plugins/atomic/plugin.json", atomicJsonBytes, "plugin:atomic") &&
            !atomicJsonBytes.empty()) {
            pluginHost.registerFromJson(
                std::string_view(reinterpret_cast<const char*>(atomicJsonBytes.data()), atomicJsonBytes.size()));
        }
    }
    editorUi.setPluginHost(&pluginHost);

    // 4-Pane Quad-View + Single-View state matching Frame HTML (TL=Persp, TR=Top, BL=Right, BR=Front)
    std::array<ViewportPane, 4> panes;
    panes[0].cam.setViewKind(initialViewKind);
    panes[1].cam.setViewKind(ViewKind::Top);
    panes[2].cam.setViewKind(ViewKind::Right);
    panes[3].cam.setViewKind(ViewKind::Front);

    bool quadView       = initialQuad;
    u32  activePaneIdx  = 0;
    u32  hoveredPaneIdx = 0;

    editor::HostViewportAccessor hostViewport{
        [&](ViewportCamera& outCam, u32& outW, u32& outH) -> bool {
            outCam = panes[activePaneIdx].cam;
            outW   = std::max(mainWin.width(), 1u);
            outH   = std::max(mainWin.height(), 1u);
            return true;
        },
        [&](const ViewportCamera& cam) {
            panes[activePaneIdx].cam = cam;
        },
        [&]() -> bool {
            return gizmo.pivotEdit();
        },
        [&]() -> bool {
            return gizmo.coordSpace() == editor::CoordSpace::Object;
        },
        [&](bool open, const std::string& mode, const std::vector<u32>& axes, bool fit) {
            editorUi.setCurvesViewFromApi(scene, open, mode, axes, fit);
        },
        [&](bool& outOpen, std::string& outMode, std::vector<u32>& outAxes, u32& outChannels, u32& outSamples, u32& outTriangles) -> bool {
            return editorUi.getCurvesStateForApi(scene, outOpen, outMode, outAxes, outChannels, outSamples, outTriangles);
        }
    };
    editor::registerCoreSceneCommands(cmdBus, scene, &clipboard, &assets.canonical, &pluginHost, std::move(hostViewport));

    CameraPoseSnapshot prePanPose{};
    bool               prePanPoseValid = false;
    f64                panSurfaceDepth = -1.0;
    u64                lastCompPivotSelSig = 0;

    // Component Modeling Mode state (Object / Vertex / Edge / Polygon) + Interactive Spline Editing
    mesh_edit::EditMode            editMode        = mesh_edit::EditMode::Object;
    mesh_edit::ComponentSelection  compSel{};
    mesh_edit::LogicalMeshTopology compTopo{};
    u32                            compTopoMeshIdx = kInvalidU32;
    bool                           compTopoDirty   = true;
    bool                           gpuMeshesDirty  = false;
    bool                           dxrBlasDirty    = false;

    spline_edit::SplineSelection   splineSel{};
    EntityId                       splineSelOwner  = EntityId::invalid();

    auto syncSplineSelOwner = [&]() -> EntityId {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) {
            if (splineSelOwner.isValid()) { splineSel.clear(); splineSelOwner = EntityId::invalid(); }
            return EntityId::invalid();
        }
        const EntityKind ek = scene.kinds()[scene.toDense(sel)];
        EntityId resolved = EntityId::invalid();
        if ((ek == EntityKind::Spline || ek == EntityKind::SplinePatch) &&
            scene.splineData(sel) && !scene.splineData(sel)->cage.vertices.empty()) {
            resolved = sel;
        } else if (ek == EntityKind::SplinePatch) {
            // W3.2: Resolve editable child Spline of a SplinePatch (exact match to HTML FrameSpline.sourceNode!)
            for (EntityId ch : scene.childrenOf(sel)) {
                if (scene.isAlive(ch) && scene.kinds()[scene.toDense(ch)] == EntityKind::Spline &&
                    scene.splineData(ch) && !scene.splineData(ch)->cage.vertices.empty()) {
                    resolved = ch;
                    break;
                }
            }
        }
        if (!resolved.isValid()) {
            if (splineSelOwner.isValid()) {
                splineSel.clear();
                splineSelOwner = EntityId::invalid();
            }
            return EntityId::invalid();
        }
        if (splineSelOwner != resolved) {
            splineSel.clear();
            splineSelOwner = resolved;
        }
        return resolved;
    };

    auto resolveSplinePatchSurfaceOwner = [&](EntityId activeSpline) -> EntityId {
        const EntityId sel = scene.selectedEntity();
        if (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::SplinePatch) {
            return sel;
        }
        if (activeSpline.isValid() && scene.isAlive(activeSpline)) {
            const EntityId p = scene.parentOf(activeSpline);
            if (p.isValid() && scene.isAlive(p) && scene.kinds()[scene.toDense(p)] == EntityKind::SplinePatch) {
                return p;
            }
        }
        return activeSpline;
    };

    std::filesystem::path currentFilePath = openFilePath;
    io::FileInstanceManager fileInstanceMgr;
    std::filesystem::file_time_type rootFileLastWrite{};
    u64 rootFileLastSize = 0;
    bool rootFileWatchValid = false;
    bool rootFileExternalDirty = false;
    auto recordRootFileStamp = [&](const std::filesystem::path& p) {
        rootFileWatchValid = false;
        rootFileExternalDirty = false;
        if (p.empty()) return;
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) {
            rootFileLastWrite  = std::filesystem::last_write_time(p, ec);
            rootFileLastSize   = static_cast<u64>(std::filesystem::file_size(p, ec));
            rootFileWatchValid = !ec;
        }
    };
    std::string statusBanner;
    auto notifyFileInstanceUpdate = [&](const std::vector<io::FileInstanceManager::SyncedPartInfo>& parts) {
        if (parts.empty()) return;
        if (parts.size() == 1u) {
            std::string fname = pathToUtf8(pathFromUtf8(parts[0].file).filename());
            if (fname.empty()) fname = parts[0].name;
            if (fname.empty()) fname = "file";
            editorUi.showToast("Updated " + fname, 2.5);
        } else {
            editorUi.showToast("Updated " + std::to_string(parts.size()) + " files", 2.5);
        }
    };

    // Independent geometry cloning callback so Duplicate (Ctrl+D / Ctrl+Drag) & Paste never share canonical mesh storage!
    scene.setCloneMeshCallback([&](u32 srcMeshIdx) -> u32 {
        if (srcMeshIdx >= assets.canonical.size()) return kInvalidU32;
        CanonicalMesh cloned = assets.canonical[srcMeshIdx];
        const u32 newIdx = assets.addMesh(std::move(cloned));
        gpuMeshesDirty = true;
        return newIdx;
    });

    std::vector<u8> meshRefMask;
    std::vector<u8> meshLiveMask;
    u64             lastAssetGcStructRev = 0;
    u64             lastAssetGcHistRev   = 0;

    auto syncAssetGarbage = [&]() {
        assets.collectGarbage(scene, meshRefMask, meshLiveMask);
        fileInstanceMgr.pruneDeadMeshSlots(meshRefMask);
        lastAssetGcStructRev = scene.structureRevision();
        lastAssetGcHistRev   = scene.historyEvictionRevision();
        if (compTopoMeshIdx != kInvalidU32 &&
            (compTopoMeshIdx >= assets.slotAlive.size() || assets.slotAlive[compTopoMeshIdx] == 0u)) {
            compTopoMeshIdx = kInvalidU32;
            compTopoDirty   = true;
        }
        // If Undo revived a previously skipped/non-resident mesh slot, trigger upload cleanly.
        for (u32 mi = 0; mi < static_cast<u32>(meshLiveMask.size()); ++mi) {
            if (meshLiveMask[mi] != 0u && !assets.canonical[mi].positions.empty() && !renderer.isMeshResident(mi)) {
                gpuMeshesDirty = true;
                break;
            }
        }
        if (!gpuMeshesDirty && pathTracer.isSupported()) {
            pathTracer.pruneDeadMeshes(meshLiveMask);
        }
    };

    auto syncDxrBlas = [&]() {
        if (!pathTracer.isSupported()) {
            dxrBlasDirty = false;
            return;
        }
        assets.collectGarbage(scene, meshRefMask, meshLiveMask);
        fileInstanceMgr.pruneDeadMeshSlots(meshRefMask);
        const size_t mc = assets.meshlets.size();
        auto allowUpdate = std::make_unique<bool[]>(std::max<size_t>(mc, 1u));
        std::fill_n(allowUpdate.get(), mc, false);
        for (u32 s = 0; s < scene.count(); ++s) {
            const EntityId eid = scene.entityIds()[s];
            const u32 mi = scene.meshIndices()[s];
            if (mi >= mc) continue;
            const EntityKind ek = scene.kinds()[s];
            bool dyn = (scene.morphTag(eid) != nullptr) ||
                       (scene.physicsTag(eid) != nullptr) ||
                       (ek == EntityKind::SplinePatch) ||
                       (ek == EntityKind::Spline && scene.splineData(eid) && scene.splineData(eid)->isSurfacePatch) ||
                       (editMode != mesh_edit::EditMode::Object && (scene.flags()[s] & kEntitySelected) != 0u);
            if (!dyn && !scene.animation().pointTracks().empty()) {
                const Guid128 g = scene.guids()[s];
                for (const auto& pt : scene.animation().pointTracks()) {
                    if (pt.targetGuid == g) { dyn = true; break; }
                }
            }
            if (!dyn && scene.hasActivePhysics()) {
                if (ek == EntityKind::Extrude || ek == EntityKind::Lathe || ek == EntityKind::Sweep) {
                    dyn = true;
                }
            }
            if (dyn) allowUpdate[mi] = true;
        }
        pathTracer.syncMeshes(assets.meshlets, renderer, std::span<const bool>(allowUpdate.get(), mc), meshLiveMask);
        dxrBlasDirty = false;
    };

    auto syncGpuMeshes = [&]() {
        assets.collectGarbage(scene, meshRefMask, meshLiveMask);
        fileInstanceMgr.pruneDeadMeshSlots(meshRefMask);
        lastAssetGcStructRev = scene.structureRevision();
        lastAssetGcHistRev   = scene.historyEvictionRevision();
        for (size_t i = 0; i < assets.canonical.size() && i < assets.meshlets.size(); ++i) {
            assets.meshlets[i].materialTable = assets.canonical[i].materialPalette;
        }
        renderer.uploadMeshes(assets.meshlets, meshLiveMask);
        gpuMeshesDirty = false;
        if (pathTracer.isSupported()) dxrBlasDirty = true;
    };

    auto updateWindowTitle = [&]() {
        if (currentFilePath.empty()) {
            mainWin.setTitle(L"Frame");
        } else {
            mainWin.setTitle(L"Frame - " + currentFilePath.filename().wstring());
        }
    };

    auto ensureComponentTopology = [&](EntityId& outOwner, u32& outMeshIdx) -> bool {
        outOwner   = EntityId::invalid();
        outMeshIdx = kInvalidU32;
        if (editMode == mesh_edit::EditMode::Object) return false;
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return false;
        const u32 slot = scene.toDense(sel);
        if (scene.kinds()[slot] != EntityKind::Mesh) return false;
        const u32 mIdx = scene.meshIndices()[slot];
        if (mIdx >= assets.canonical.size()) return false;
        if (compTopoMeshIdx != mIdx) {
            compTopo = mesh_edit::LogicalMeshTopology::build(assets.canonical[mIdx]);
            compSel.clear();
            compSel.meshIndex = mIdx;
            compTopoMeshIdx   = mIdx;
            compTopoDirty     = false;
        } else if (compTopoDirty) {
            if (gizmo.isComponentDragging()) {
                // Keep logical vertex/alias partitioning frozen during live drag (e.g. zero-offset extrude);
                // sync displayed logicalPositions in place so overlays follow moving vertices smoothly.
                const auto& pos = assets.canonical[mIdx].positions;
                for (size_t lv = 0; lv < compTopo.logicalPositions.size() && lv < compTopo.logicalToAliases.size(); ++lv) {
                    if (!compTopo.logicalToAliases[lv].empty() && compTopo.logicalToAliases[lv][0] < pos.size()) {
                        compTopo.logicalPositions[lv] = pos[compTopo.logicalToAliases[lv][0]];
                    }
                }
            } else {
                compTopo        = mesh_edit::LogicalMeshTopology::build(assets.canonical[mIdx]);
                compTopoDirty   = false;
            }
        }
        outOwner   = sel;
        outMeshIdx = mIdx;
        return true;
    };

    auto applyMeshMutation = [&](u32 meshIdx, CanonicalMesh newMesh) {
        if (meshIdx >= assets.canonical.size()) return;
        assets.canonical[meshIdx] = std::move(newMesh);
        assets.rebuildMesh(meshIdx);
        for (u32 s = 0; s < scene.count(); ++s) {
            if (scene.meshIndices()[s] == meshIdx) {
                scene.setMeshIndex(scene.entityIds()[s], meshIdx, assets.spheres[meshIdx]);
            }
        }
        compTopoDirty  = true;
        gpuMeshesDirty = true;
    };

    scene.setAppendMeshCallback([&](CanonicalMesh cm) -> u32 {
        const u32 idx = assets.addMesh(std::move(cm));
        gpuMeshesDirty = true;
        return idx;
    });

    auto commitMeshMutationWithUndo = [&](u32 meshIdx, CanonicalMesh beforeMesh, const std::string& label,
                                          std::optional<mesh_edit::ComponentSelection> beforeSelOpt = std::nullopt,
                                          std::optional<std::pair<EntityId, MorphTag>> beforeMorphOpt = std::nullopt) {
        if (meshIdx >= assets.canonical.size()) return;
        assets.rebuildMesh(meshIdx);
        EntityId ownerEnt = EntityId::invalid();
        for (u32 s = 0; s < scene.count(); ++s) {
            if (scene.meshIndices()[s] == meshIdx) {
                scene.setMeshIndex(scene.entityIds()[s], meshIdx, assets.spheres[meshIdx]);
                if (!ownerEnt.isValid()) ownerEnt = scene.entityIds()[s];
            }
        }
        compTopoDirty  = true;
        gpuMeshesDirty = true;

        // Modelling-mode MorphTag reference adaptation in the same Undo entry!
        bool hasMorphSnap = false;
        Guid128 morphOwnerGuid{};
        MorphTag beforeMorphTag{};
        MorphTag afterMorphTag{};
        if (beforeMorphOpt.has_value() && beforeMorphOpt->first.isValid() && scene.isAlive(beforeMorphOpt->first)) {
            if (const auto* curM = scene.morphTag(beforeMorphOpt->first)) {
                hasMorphSnap   = true;
                morphOwnerGuid = scene.guids()[scene.toDense(beforeMorphOpt->first)];
                beforeMorphTag = beforeMorphOpt->second;
                afterMorphTag  = *curM;
            }
        } else if (ownerEnt.isValid() && scene.isAlive(ownerEnt)) {
            if (auto* mt = scene.morphTag(ownerEnt); mt && !mt->isSplineDomain && mt->mode == MorphMode::Modelling) {
                hasMorphSnap   = true;
                morphOwnerGuid = scene.guids()[scene.toDense(ownerEnt)];
                beforeMorphTag = *mt;
                mt->adaptPolygonReference(assets.canonical[meshIdx]);
                afterMorphTag  = *mt;
            }
        }

        // Remap masked MaterialFaceTag::faceIndices when single-vertex Auto-Weld dropped degenerate faces!
        const std::vector<u32> weldTriRemap = gizmo.takeLastWeldTriRemap();
        bool hasMatTagsSnap = false;
        std::vector<MaterialFaceTag> beforeMatTags, afterMatTags;
        if (!weldTriRemap.empty() && ownerEnt.isValid() && scene.isAlive(ownerEnt)) {
            if (const auto* curTags = scene.materialTags(ownerEnt); curTags && !curTags->empty()) {
                beforeMatTags = *curTags;
                const u32 newTriCount = static_cast<u32>(assets.canonical[meshIdx].indices.size() / 3u);
                if (scene.remapEntityMaterialFaceTags(ownerEnt, weldTriRemap, newTriCount)) {
                    hasMatTagsSnap = true;
                    if (const auto* updTags = scene.materialTags(ownerEnt)) afterMatTags = *updTags;
                }
            }
        }

        CanonicalMesh afterMesh = assets.canonical[meshIdx];
        const mesh_edit::ComponentSelection savedBeforeSel = beforeSelOpt.value_or(compSel);
        const mesh_edit::ComponentSelection savedAfterSel  = compSel;
        const mesh_edit::EditMode savedEditMode            = editMode;
        const Guid128 savedOwnerGuid = (ownerEnt.isValid() && scene.isAlive(ownerEnt)) ? scene.guids()[scene.toDense(ownerEnt)] : Guid128{};
        const auto savedPivotAfter   = gizmo.tempComponentPivotState();

        auto compSelBytes = [](const mesh_edit::ComponentSelection& s) -> u64 {
            return sizeof(mesh_edit::ComponentSelection) +
                   static_cast<u64>(s.vertices.capacity()) * sizeof(u32) +
                   static_cast<u64>(s.edges.capacity()) * sizeof(mesh_edit::EdgeKey) +
                   static_cast<u64>(s.faces.capacity()) * sizeof(u32);
        };
        auto matTagsBytes = [](const std::vector<MaterialFaceTag>& tags) -> u64 {
            u64 b = static_cast<u64>(tags.capacity()) * sizeof(MaterialFaceTag);
            for (const auto& t : tags) {
                b += static_cast<u64>(t.faceIndices.capacity()) * sizeof(u32) +
                     static_cast<u64>(t.cellIndices.capacity()) * sizeof(u32);
            }
            return b;
        };
        const u64 estBytes = sizeof(CanonicalMesh) * 2u +
                             canonicalMeshHeapBytes(beforeMesh) + canonicalMeshHeapBytes(afterMesh) +
                             compSelBytes(savedBeforeSel) + compSelBytes(savedAfterSel) +
                             sizeof(MorphTag) * 2u +
                             (hasMorphSnap ? (morphTagHeapBytes(beforeMorphTag) + morphTagHeapBytes(afterMorphTag)) : 0ull) +
                             (hasMatTagsSnap ? (matTagsBytes(beforeMatTags) + matTagsBytes(afterMatTags)) : 0ull) +
                             256u;

        auto restoreSelectionSafe = [&scene, &compSel, &compTopo, &compTopoMeshIdx, &compTopoDirty, &editMode, &gizmo, meshIdx, savedOwnerGuid, savedEditMode](
                                        const mesh_edit::ComponentSelection& srcSel,
                                        const CanonicalMesh& m,
                                        const editor::TransformGizmo::TempComponentPivotState& pivState) {
            if (savedOwnerGuid.isValid()) {
                if (EntityId e = scene.findByGuid(savedOwnerGuid); e.isValid() && scene.isAlive(e)) {
                    scene.selectSingle(e);
                }
            }
            if (savedEditMode != mesh_edit::EditMode::Object) editMode = savedEditMode;
            compSel = srcSel;
            compSel.meshIndex = meshIdx;
            const u32 tc = static_cast<u32>(m.indices.size() / 3u);
            std::erase_if(compSel.faces, [tc](u32 f) { return f >= tc; });
            compTopo        = mesh_edit::LogicalMeshTopology::build(m);
            compTopoMeshIdx = meshIdx;
            compTopoDirty   = false;
            const u32 nv = compTopo.logicalVertexCount();
            std::erase_if(compSel.vertices, [nv](u32 v) { return v >= nv; });
            std::erase_if(compSel.edges, [nv](mesh_edit::EdgeKey e) { return e.a >= nv || e.b >= nv; });
            gizmo.setTempComponentPivotState(pivState);
            gizmo.clearHover();
        };

        HistoryEntry he{};
        he.label = label;
        HistoryCustomOp op{};
        op.approxBytes = estBytes;
        op.meshLeases.push_back(meshIdx);
        op.undoFn = [&scene, &applyMeshMutation, restoreSelectionSafe, meshIdx, savedOwnerGuid,
                     b = std::move(beforeMesh), savedBeforeSel, savedPivotAfter,
                     hasMorphSnap, morphOwnerGuid, bm = std::move(beforeMorphTag),
                     hasMatTagsSnap, bTags = std::move(beforeMatTags)]() mutable {
            applyMeshMutation(meshIdx, b);
            if (hasMatTagsSnap && savedOwnerGuid.isValid()) {
                if (EntityId oe = scene.findByGuid(savedOwnerGuid); oe.isValid()) scene.setMaterialTags(oe, bTags);
            }
            if (hasMorphSnap) {
                if (EntityId me = scene.findByGuid(morphOwnerGuid); me.isValid()) {
                    if (auto* mt = scene.morphTag(me)) { *mt = bm; scene.markCadDirty(); }
                }
            }
            restoreSelectionSafe(savedBeforeSel, b, savedPivotAfter);
        };
        op.redoFn = [&scene, &applyMeshMutation, restoreSelectionSafe, meshIdx, savedOwnerGuid,
                     a = std::move(afterMesh), savedAfterSel, savedPivotAfter,
                     hasMorphSnap, morphOwnerGuid, am = std::move(afterMorphTag),
                     hasMatTagsSnap, aTags = std::move(afterMatTags)]() mutable {
            applyMeshMutation(meshIdx, a);
            if (hasMatTagsSnap && savedOwnerGuid.isValid()) {
                if (EntityId oe = scene.findByGuid(savedOwnerGuid); oe.isValid()) scene.setMaterialTags(oe, aTags);
            }
            if (hasMorphSnap) {
                if (EntityId me = scene.findByGuid(morphOwnerGuid); me.isValid()) {
                    if (auto* mt = scene.morphTag(me)) { *mt = am; scene.markCadDirty(); }
                }
            }
            restoreSelectionSafe(savedAfterSel, a, savedPivotAfter);
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
    };

    EntityId    lastSyncedEnvCam     = EntityId::invalid();
    std::string lastSyncedEnvModeStr{};
    std::string lastSyncedEnvPath{};
    std::function<void()> resetTransientTools;

    auto clearToNewScene = [&]() {
        scene.documentation().sealUndoBarrier();
        if (resetTransientTools) resetTransientTools();
        scene.clear();
        scene.ensureDefaultMaterial();
        fileInstanceMgr.clear();
        materials.clearTextures();
        materials.setEnvironmentMode(0u);
        lastSyncedEnvCam = EntityId::invalid();
        lastSyncedEnvModeStr.clear();
        lastSyncedEnvPath.clear();
        pathTracer.resetAccumulation();
        assets.clear();
        syncGpuMeshes();
        compSel.clear();
        compTopoDirty = true;
        editMode = mesh_edit::EditMode::Object;
        currentFilePath.clear();
        recordRootFileStamp({});
        updateWindowTitle();
        editorUi.resetForNewScene();
        stackPicker.reset();
        for (auto& p : panes) p.cam.resetSurfaceMemory();
        panes[0].cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.7853981633974483, 0.5235987755982988, 1.8);
        panes[1].cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.0);
        panes[2].cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.0);
        panes[3].cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.0);
        gizmo.resetOrthoQuantStep();
        statusBanner = "New empty scene";
    };

    // UI Preferences persistence (%LOCALAPPDATA%/Frame/ui_prefs.txt — e.g. Objects Browser split height)
    auto uiPrefsFilePath = []() -> std::filesystem::path {
        if (const char* appData = std::getenv("LOCALAPPDATA"); appData && *appData) {
            return std::filesystem::path(appData) / "Frame" / "ui_prefs.txt";
        }
        return std::filesystem::temp_directory_path() / "frame_ui_prefs.txt";
    };
    auto loadUiPrefs = [&]() {
        std::ifstream pf(uiPrefsFilePath());
        std::string line;
        while (std::getline(pf, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            constexpr std::string_view kTreePrefix   = "treeHeightDip=";
            constexpr std::string_view kCurvesPrefix = "curvesHeightDip=";
            if (line.starts_with(kTreePrefix)) {
                char* endP = nullptr;
                const f32 val = std::strtof(line.c_str() + kTreePrefix.size(), &endP);
                if (endP != line.c_str() + kTreePrefix.size() && std::isfinite(val) && val >= 40.0f && val <= 4096.0f) {
                    editorUi.setPreferredTreeHeightDip(val);
                }
            } else if (line.starts_with(kCurvesPrefix)) {
                char* endP = nullptr;
                const f32 val = std::strtof(line.c_str() + kCurvesPrefix.size(), &endP);
                if (endP != line.c_str() + kCurvesPrefix.size() && std::isfinite(val) && val >= 17.0f && val <= 4096.0f) {
                    editorUi.setPreferredCurvesHeightDip(val);
                }
            }
        }
    };
    auto saveUiPrefs = [&]() {
        std::error_code ec;
        const auto p = uiPrefsFilePath();
        std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream wf(p, std::ios::trunc);
        wf << "treeHeightDip=" << editorUi.preferredTreeHeightDip() << "\n";
        if (editorUi.preferredCurvesHeightDip() > 0.0f) {
            wf << "curvesHeightDip=" << editorUi.preferredCurvesHeightDip() << "\n";
        }
    };
    loadUiPrefs();

    // Recent Files MRU persistence (%LOCALAPPDATA%/Frame/recent.txt, max 10 entries)
    std::vector<std::filesystem::path> recentFiles;
    auto recentMruFilePath = []() -> std::filesystem::path {
        if (const char* appData = std::getenv("LOCALAPPDATA"); appData && *appData) {
            return std::filesystem::path(appData) / "Frame" / "recent.txt";
        }
        return std::filesystem::temp_directory_path() / "frame_recent.txt";
    };
    auto loadRecentFiles = [&]() {
        recentFiles.clear();
        std::ifstream rf(recentMruFilePath());
        std::string line;
        while (std::getline(rf, line) && recentFiles.size() < 10u) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::filesystem::path p = pathFromUtf8(line);
            std::error_code ec;
            if (std::filesystem::exists(p, ec)) recentFiles.push_back(std::move(p));
        }
        editorUi.setRecentFiles(recentFiles);
    };
    auto recordRecentFile = [&](const std::filesystem::path& path) {
        if (path.empty()) return;
        std::error_code ec;
        const std::filesystem::path absP = std::filesystem::weakly_canonical(path, ec);
        const std::filesystem::path storeP = ec ? path : absP;
        recentFiles.erase(std::remove(recentFiles.begin(), recentFiles.end(), storeP), recentFiles.end());
        recentFiles.insert(recentFiles.begin(), storeP);
        if (recentFiles.size() > 10u) recentFiles.resize(10u);
        editorUi.setRecentFiles(recentFiles);
        const auto mruPath = recentMruFilePath();
        std::filesystem::create_directories(mruPath.parent_path(), ec);
        std::ofstream wf(mruPath, std::ios::trunc);
        for (const auto& p : recentFiles) wf << pathToUtf8(p) << "\n";
    };
    loadRecentFiles();

    auto loadSceneFile = [&](const std::filesystem::path& path, bool merge, bool recordMergeUndo = true) -> bool {
        scene.documentation().sealUndoBarrier();
        const std::string ext = lowerExtension(path);
        const std::string pathUtf8 = pathToUtf8(path);
        const std::string fileUtf8 = pathToUtf8(path.filename());
        std::string err;

        if (ext == ".hash") {
            hash::HashDocument doc{};
            if (!hash::loadHashFile(path, doc, &err)) {
                statusBanner = "Open failed: " + err;
                std::fprintf(stderr, "[HASH] Failed to open %s: %s\n", pathUtf8.c_str(), err.c_str());
                return false;
            }
            hash::HashImportResult imp{};
            if (merge) {
                if (!hash::mergeHashToScene(doc, scene, assets.canonical, jobs, imp, 0.001, recordMergeUndo)) {
                    statusBanner = "Merge failed";
                    return false;
                }
                scene.ensureDefaultMaterial();
                if (gpuPatchFn && scene.hasCadGenerators()) {
                    scene.markSplinePatchesDirtyForGpu();
                    std::vector<u32> reb;
                    if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                        while (assets.meshlets.size() < assets.canonical.size()) {
                            const u32 idx = static_cast<u32>(assets.meshlets.size());
                            assets.spheres.push_back(assets.canonical[idx].sphere);
                            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                        }
                        for (u32 mi : reb) {
                            if (mi < assets.meshlets.size()) assets.rebuildMesh(mi);
                        }
                    }
                }
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                syncGpuMeshes();
                statusBanner = "Merged " + fileUtf8 + " (+" + std::to_string(imp.importedEntities) + " objs)";
            } else {
                std::vector<CanonicalMesh> hashMeshes;
                hash::importHashToScene(doc, scene, hashMeshes, jobs, imp, 0.001, &panes[0].cam);
                materials.clearTextures();
                materials.setEnvironmentMode(0u);
                lastSyncedEnvCam = EntityId::invalid();
                lastSyncedEnvModeStr.clear();
                lastSyncedEnvPath.clear();
                assets.clear();
                for (auto& cm : hashMeshes) assets.addMesh(std::move(cm));
                scene.setSurfaceClonerMeshes(assets.canonical);
                scene.ensureDefaultMaterial();
                if (gpuPatchFn && scene.hasCadGenerators()) {
                    scene.markSplinePatchesDirtyForGpu();
                    std::vector<u32> reb;
                    if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                        while (assets.meshlets.size() < assets.canonical.size()) {
                            const u32 idx = static_cast<u32>(assets.meshlets.size());
                            assets.spheres.push_back(assets.canonical[idx].sphere);
                            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                        }
                        for (u32 mi : reb) {
                            if (mi < assets.meshlets.size()) assets.rebuildMesh(mi);
                        }
                    }
                }
                syncGpuMeshes();

                currentFilePath = path;
                recordRootFileStamp(path);
                fileInstanceMgr.noteRootDocumentEvent(path, "opened", scene);
                recordRecentFile(path);
                updateWindowTitle();
                if (resetTransientTools) resetTransientTools();
                editorUi.resetForNewScene();
                stackPicker.reset();
                for (auto& p : panes) p.cam.resetSurfaceMemory();
                compSel.clear();
                compTopoDirty = true;
                editMode = mesh_edit::EditMode::Object;

                if (!imp.importedCamera) {
                    frameAllPanes(scene, panes);
                } else {
                    // Sync ortho panes to imported bounds while preserving imported Perspective camera!
                    Aabb3f box{};
                    if (computeSelectionOrSceneBounds(scene, box)) {
                        const Vec3f c = box.center();
                        const f32   r = std::max(box.radius() * 1.45f, 1e-4f);
                        for (u32 i = 1; i < 4; ++i) panes[i].cam.frameBounds({c.x, c.y, c.z}, r);
                    }
                }
                const bool hasCliShade = initialRenderI || initialRenderW || initialRender || initialIso ||
                                         initialWireSolid || initialWireOnly || initialSolid;
                if (!hasCliShade) {
                    auto mapSavedShade = [](u8 s) -> render::ShadingMode {
                        switch (s) {
                        case 0u: return render::ShadingMode::Solid;
                        case 1u: return render::ShadingMode::SolidWire;
                        case 2u: return render::ShadingMode::SolidIsoparms;
                        case 3u: return render::ShadingMode::Wireframe;
                        case 4u: return render::ShadingMode::IsoparmsOnly;
                        case 5u: return render::ShadingMode::Off;
                        case 6u: return render::ShadingMode::Render;
                        case 7u: return render::ShadingMode::RenderWire;
                        case 8u: return render::ShadingMode::RenderIsoparms;
                        default: return render::ShadingMode::SolidIsoparms;
                        }
                    };
                    const render::ShadingMode loadedMode = mapSavedShade(scene.savedShadingMode());
                    for (auto& p : panes) p.shadingMode = loadedMode;
                }
                statusBanner = "Opened " + fileUtf8 + " (" + std::to_string(imp.importedMaterials) + " mats, " +
                               std::to_string(imp.importedFaceMasks) + " masks)";
            }
            std::printf("[HASH] %s %s: %u entities, %u meshes (%u SplinePatches), %u mats, %u assets, %u masks\n",
                        merge ? "Merged" : "Loaded", pathUtf8.c_str(), imp.importedEntities, imp.importedMeshes,
                        imp.evaluatedSplines, imp.importedMaterials, imp.importedAssets, imp.importedFaceMasks);
            return true;
        }

        // Industry 3D & Vector formats: .glb, .gltf, .obj, .stl, .ply, .vtk, .3mf, .svg, .dxf
        io::MeshImportResult res{};
        bool ok = false;
        std::vector<CanonicalMesh> tempMeshes;
        std::vector<CanonicalMesh>& targetMeshes = merge ? assets.canonical : tempMeshes;

        if (ext == ".glb")      ok = io::loadGlbFile(path, scene, targetMeshes, jobs, res, merge, &err);
        else if (ext == ".obj") ok = io::loadObjFile(path, scene, targetMeshes, jobs, res, merge, 0.001, &err);
        else if (ext == ".stl") ok = io::loadStlFile(path, scene, targetMeshes, jobs, res, merge, 0.001, &err);
        else if (ext == ".step" || ext == ".stp") ok = io::importStepFile(path, scene, targetMeshes, jobs, res, merge, &err);
        else if (ext == ".ply" || ext == ".vtk" || ext == ".3mf" || ext == ".svg" || ext == ".dxf" || ext == ".gltf") {
            ok = io::loadExtraFormatFile(path, scene, targetMeshes, jobs, res, merge, 0.001, &err);
        } else {
            statusBanner = "Unsupported format: " + ext;
            return false;
        }

        if (!ok) {
            statusBanner = "Import failed: " + err;
            std::fprintf(stderr, "[IO] Failed to load %s: %s\n", pathUtf8.c_str(), err.c_str());
            return false;
        }

        if (merge) {
            scene.ensureDefaultMaterial();
            while (assets.meshlets.size() < assets.canonical.size()) {
                const u32 idx = static_cast<u32>(assets.meshlets.size());
                assets.spheres.push_back(assets.canonical[idx].sphere);
                assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
            }
            syncGpuMeshes();
            statusBanner = "Merged " + fileUtf8 + " (+" + std::to_string(res.importedEntities) + " objs)";
        } else {
            materials.clearTextures();
            materials.setEnvironmentMode(0u);
            lastSyncedEnvCam = EntityId::invalid();
            lastSyncedEnvModeStr.clear();
            lastSyncedEnvPath.clear();
            assets.clear();
            for (auto& cm : tempMeshes) assets.addMesh(std::move(cm));
            scene.setSurfaceClonerMeshes(assets.canonical);
            scene.ensureDefaultMaterial();
            syncGpuMeshes();
            currentFilePath = path;
            fileInstanceMgr.noteRootDocumentEvent(path, "opened", scene);
            recordRecentFile(path);
            updateWindowTitle();
            if (resetTransientTools) resetTransientTools();
            editorUi.resetForNewScene();
            stackPicker.reset();
            for (auto& p : panes) p.cam.resetSurfaceMemory();
            compSel.clear();
            compTopoDirty = true;
            editMode = mesh_edit::EditMode::Object;
            scene.evaluateHierarchy(jobs);
            frameAllPanes(scene, panes);
            statusBanner = "Opened " + fileUtf8 + " (" + std::to_string(res.importedEntities) + " objs, " +
                           std::to_string(res.importedMaterials) + " mats)";
        }
        std::printf("[IO] %s %s: %u entities, %u meshes, %u mats, %u assets\n",
                    merge ? "Merged" : "Loaded", pathUtf8.c_str(),
                    res.importedEntities, res.importedMeshes, res.importedMaterials, res.importedAssets);
        return true;
    };

    render::ViewportTargets mainTargets;
    mainTargets.resize(dx12, mainWin.width(), mainWin.height());

    auto exportSceneFile = [&](const std::filesystem::path& path) -> bool {
        scene.documentation().sealUndoBarrier();
        const std::string ext = lowerExtension(path);
        const std::string fileUtf8 = pathToUtf8(path.filename());
        std::string err;
        if (ext == ".hash" || ext.empty()) {
            scene.setSavedDisplayUnit(static_cast<u8>(editorUi.displayUnit()));
            std::vector<u8> bytes;
            if (!hash::exportSceneToHash(scene, assets.canonical, bytes, 1000.0, true, &panes[0].cam)) {
                statusBanner = "Save failed: HASH encode error";
                return false;
            }
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!out.good()) { statusBanner = "Save failed: IO error"; return false; }
            currentFilePath = path;
            recordRootFileStamp(path);
            fileInstanceMgr.noteRootDocumentEvent(path, "saved", scene);
            recordRecentFile(path);
            updateWindowTitle();
            statusBanner = "Saved " + fileUtf8 + " (" + std::to_string(bytes.size() / 1024) + " KB)";
            return true;
        }
        if (ext == ".glb") {
            if (!io::saveGlbFile(path, scene, assets.canonical, &err)) { statusBanner = "GLB export failed: " + err; return false; }
            statusBanner = "Exported " + fileUtf8;
            return true;
        }
        if (ext == ".obj") {
            if (!io::saveObjFile(path, scene, assets.canonical, 1000.0, &err)) { statusBanner = "OBJ export failed: " + err; return false; }
            statusBanner = "Exported " + fileUtf8;
            return true;
        }
        if (ext == ".stl") {
            if (!io::saveStlFile(path, scene, assets.canonical, 1000.0, &err)) { statusBanner = "STL export failed: " + err; return false; }
            statusBanner = "Exported " + fileUtf8;
            return true;
        }
        if (ext == ".html" || ext == ".htm") {
            std::vector<u8> htmlBytes;
            const std::filesystem::path htmlBaseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
            if (!io::exportSceneToHtmlPlayerBytes(scene, assets.canonical, htmlBytes, pathToUtf8(path.stem()), &panes[0].cam, htmlBaseDir, &err)) {
                statusBanner = "Export failed: " + err;
                return false;
            }
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(htmlBytes.data()), static_cast<std::streamsize>(htmlBytes.size()));
            if (!out.good()) { statusBanner = "Export failed: IO error"; return false; }
            statusBanner = "Exported " + fileUtf8;
            return true;
        }
        if (ext == ".exe") {
            auto mapShadeToCode = [](render::ShadingMode m) -> u8 {
                switch (m) {
                case render::ShadingMode::Solid:          return 0u;
                case render::ShadingMode::SolidWire:      return 1u;
                case render::ShadingMode::SolidIsoparms:  return 2u;
                case render::ShadingMode::Wireframe:      return 3u;
                case render::ShadingMode::IsoparmsOnly:   return 4u;
                case render::ShadingMode::Off:            return 5u;
                case render::ShadingMode::Render:         return 6u;
                case render::ShadingMode::RenderWire:     return 7u;
                case render::ShadingMode::RenderIsoparms: return 8u;
                default:                                  return 2u;
                }
            };
            scene.setSavedDisplayUnit(static_cast<u8>(editorUi.displayUnit()));
            scene.setSavedShadingMode(mapShadeToCode(panes[0].shadingMode));
            scene.setSavedActiveViewIndex(0u);
            io::ExePlayerExportOptions exeOpts{};
            exeOpts.hostExePath       = overlaySourceExePath;
            exeOpts.sceneBaseDir      = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
            exeOpts.title             = pathToUtf8(path.stem());
            exeOpts.perspectiveCamera = &panes[0].cam;
            if (!io::exportSceneToExePlayerFile(scene, assets.canonical, path, exeOpts, &err)) {
                statusBanner = "EXE export failed: " + err;
                return false;
            }
            std::error_code szEc;
            const auto outSz = std::filesystem::file_size(path, szEc);
            statusBanner = "Exported " + fileUtf8 + (szEc ? "" : (" (" + std::to_string(outSz / (1024u * 1024u)) + " MB)"));
            return true;
        }
        if (ext == ".ply" || ext == ".vtk" || ext == ".3mf" || ext == ".svg" || ext == ".dxf" ||
            ext == ".step" || ext == ".stp" || ext == ".gltf") {
            if (!io::saveExtraFormatFile(path, scene, assets.canonical, 1000.0, &err)) { statusBanner = "Export failed: " + err; return false; }
            statusBanner = "Exported " + fileUtf8;
            return true;
        }
        if (ext == ".png") {
            dx12.waitIdle();
            auto rgba = renderer.readbackColorRgbaSync(mainTargets);
            if (!render::VisBufRenderer::saveRgbaToPngFile(path, mainTargets.width, mainTargets.height, rgba)) {
                statusBanner = "PNG screenshot failed";
                return false;
            }
            statusBanner = "Saved PNG " + fileUtf8;
            return true;
        }
        statusBanner = "Unsupported export format: " + ext;
        return false;
    };

    auto spawnPrimitive = [&](const std::string& kind) {
        CanonicalMesh cm{};
        if (kind == "cube")          cm = primitives::makeCube(1.0f, 1.0f, 1.0f);
        else if (kind == "box")      cm = primitives::makeBeveledBox(1.2f, 1.2f, 1.2f, 0.1f);
        else if (kind == "sphere")   cm = primitives::makeSphere(0.65f, 28, 16);
        else if (kind == "cylinder") cm = primitives::makeCylinder(0.45f, 1.1f, 24);
        else if (kind == "tube")     cm = primitives::makeTube(0.50f, 0.32f, 1.0f, 28);
        else if (kind == "cone")     cm = primitives::makeCone(0.50f, 1.1f, 24);
        else if (kind == "torus")    cm = primitives::makeTorus(0.50f, 0.18f, 28, 16);
        else if (kind == "capsule")  cm = primitives::makeCapsule(0.35f, 0.8f, 24, 8);
        else if (kind == "plane")    cm = primitives::makePlane(2.0f, 2.0f, 4, 4);
        else if (kind == "patch") {
            SplinePatchOptions opt{};
            opt.subdiv = 6;
            evaluateSplinePatch(makeTestCurvedCubeCage(0.8f, 0.35f), opt, cm);
            cm.hasAuthoredUv = false;
            cm.name = "SplinePatch";
        } else {
            return;
        }
        const u32 mIdx = assets.addMesh(std::move(cm));
        syncGpuMeshes();

        EntityCreateDesc d{};
        d.kind        = EntityKind::Mesh;
        d.name        = assets.canonical[mIdx].name + "_" + std::to_string(scene.count() + 1);
        d.local       = Mat4d::translation(panes[activePaneIdx].cam.targetWorld());
        d.meshIndex   = mIdx;
        d.localSphere = assets.spheres[mIdx];
        d.materialId  = kInvalidU32;
        d.colorRgba8  = packRgba8(128, 128, 128, 255);
        const EntityId eid = scene.createEntityWithUndo(d, "Create " + assets.canonical[mIdx].name);
        scene.evaluateHierarchy(jobs);
        cmdBus.dispatch("scene.selectMany", {{"entities", std::vector<EntityId>{eid}}, {"mode", std::string("replace")}});
        editorUi.scrollToSelected(scene);
        statusBanner = "Created " + d.name;
    };

    std::vector<u32> selectedPatchCells;

    auto isMorphTopologyLocked = [&](EntityId id) -> bool {
        const EntityId owner = scene.resolveMorphOwner(id);
        if (!owner.isValid() || !scene.isAlive(owner)) return false;
        const auto* mt = scene.morphTag(owner);
        return mt && mt->enabled && mt->mode != MorphMode::Modelling;
    };

    auto performComponentExtrude = [&]() {
        // SplinePatch Polygon mode: extrude selected sourceCells into perimeter wall quad cells!
        if (editMode == mesh_edit::EditMode::Polygon && !selectedPatchCells.empty()) {
            const EntityId sel = scene.selectedEntity();
            if (isMorphTopologyLocked(sel)) {
                statusBanner = "Morph active: switch to Modelling mode for topology edits";
                return;
            }
            if (sel.isValid() && scene.isAlive(sel)) {
                const auto* sd = scene.splineData(sel);
                if (sd && !sd->cage.sourceCells.empty()) {
                    SplineNodeData next = *sd;
                    // Estimate average outward normal of selected cells
                    Vec3d avgN{0.0, 1.0, 0.0};
                    u32 mIdx = scene.meshIndices()[scene.toDense(sel)];
                    if (mIdx < assets.canonical.size() && !compSel.faces.empty()) {
                        Vec3d sumN{0, 0, 0};
                        const auto& cm = assets.canonical[mIdx];
                        for (u32 fi : compSel.faces) {
                            if (fi * 3u + 2u < cm.indices.size()) {
                                const Vec3f a = cm.positions[cm.indices[fi * 3 + 0]];
                                const Vec3f b = cm.positions[cm.indices[fi * 3 + 1]];
                                const Vec3f c = cm.positions[cm.indices[fi * 3 + 2]];
                                const Vec3f n = cross(b - a, c - a);
                                sumN = sumN + Vec3d{n.x, n.y, n.z};
                            }
                        }
                        if (length(sumN) > 1e-8) avgN = normalize(sumN);
                    }
                    std::vector<u32> newCapCells;
                    const u32 walls = spline_edit::extrudeSplinePatchCells(next.cage, selectedPatchCells, avgN * 0.25, newCapCells);
                    if (walls > 0) {
                        selectedPatchCells = std::move(newCapCells);
                        scene.setSplineData(sel, next, true);
                        statusBanner = "Extruded SplinePatch cells (+" + std::to_string(walls) + " wall cells)";
                        return;
                    }
                }
            }
        }
        EntityId owner{};
        u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (isMorphTopologyLocked(owner)) {
            statusBanner = "Morph active: switch to Modelling mode for topology edits";
            return;
        }
        if (compSel.empty(editMode)) {
            statusBanner = "Select faces or edges first to Extrude";
            return;
        }
        const mesh_edit::ComponentSelection beforeSel = compSel;
        CanonicalMesh before = assets.canonical[mIdx];
        u32 added = 0;
        if (editMode == mesh_edit::EditMode::Polygon) {
            added = mesh_edit::extrudeSelectedFaces(assets.canonical[mIdx], compSel, 0.25f);
        } else if (editMode == mesh_edit::EditMode::Edge) {
            added = mesh_edit::extrudeSelectedEdges(assets.canonical[mIdx], compSel, {0.0f, 0.25f, 0.0f});
        }
        if (added > 0) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Extrude", beforeSel);
            statusBanner = "Extruded (+" + std::to_string(added) + " tris)";
        }
    };

    auto performComponentDelete = [&]() {
        EntityId owner{};
        u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (isMorphTopologyLocked(owner)) {
            statusBanner = "Morph active: switch to Modelling mode for topology edits";
            return;
        }
        if (compSel.empty(editMode)) return;
        const mesh_edit::ComponentSelection beforeSel = compSel;
        CanonicalMesh before = assets.canonical[mIdx];
        const u32 removed = mesh_edit::deleteSelectedComponents(assets.canonical[mIdx], compSel, editMode);
        if (removed > 0) {
            gizmo.clearTempComponentPivot();
            gizmo.clearHover();
            commitMeshMutationWithUndo(mIdx, std::move(before), "Delete Components", beforeSel);
            statusBanner = "Deleted " + std::to_string(removed) + " tris";
        }
    };

    auto performConnectOrMakeEditable = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        for (EntityId sid : scene.selectedEntities()) {
            if (scene.resolveMorphOwner(sid).isValid()) {
                statusBanner = "Cannot convert object with Morph Tag (remove Morph Tag first)";
                editorUi.showToast(statusBanner);
                return;
            }
        }
        if (auto* qt = scene.quadPatchTag(sel)) {
            const u32 slot = scene.toDense(sel);
            const u32 mIdx = scene.meshIndices()[slot];
            if (mIdx < assets.canonical.size()) {
                const u32 cells  = std::clamp<u32>(qt->cells, 6u, 6000u);
                const u32 subdiv = (cells <= 200u) ? 6u : (cells <= 800u ? 5u : (cells <= 2500u ? 4u : 3u));
                const CanonicalMesh& srcMesh = (qt->hasSourceBackup && qt->sourceBackup) ? *qt->sourceBackup : assets.canonical[mIdx];
                SplineCageData bakedCage{};
                if (qt->liveCage && qt->appliedCells == cells) {
                    bakedCage = *qt->liveCage;
                } else {
                    cad::QuadSplinePatchParams qp{};
                    qp.targetCells    = cells;
                    qp.creaseAngleDeg = std::clamp(srcMesh.creaseAngleDeg, 5.0f, 175.0f);
                    qp.organicMode    = true;
                    qp.subdiv         = subdiv;
                    if (!cad::convertMeshToQuadSplinePatch(srcMesh, qp, bakedCage, &jobs, nullptr, nullptr,
                                                           quadPatchGpuFn, qt->cachedBvh.get())) {
                        statusBanner = "Quad Patch bake failed";
                        return;
                    }
                }
                if (qt->hasSourceBackup && qt->sourceBackup) {
                    assets.canonical[mIdx] = *qt->sourceBackup;
                    assets.rebuildMesh(mIdx);
                    gpuMeshesDirty = true;
                }
                EntityCreateDesc origDesc{};
                origDesc.name        = scene.names()[slot];
                origDesc.guid        = scene.guids()[slot];
                origDesc.kind        = scene.kinds()[slot];
                origDesc.parent      = scene.parentOf(sel);
                origDesc.local       = scene.localTransforms()[slot];
                origDesc.pivot       = scene.localPivots()[slot];
                origDesc.meshIndex   = mIdx;
                origDesc.materialId  = scene.materialIds()[slot];
                origDesc.localSphere = assets.spheres[mIdx];
                origDesc.colorRgba8  = scene.colors()[slot];
                origDesc.flags       = scene.flags()[slot];

                EntityCreateDesc patchDesc{};
                patchDesc.name                      = origDesc.name;
                patchDesc.guid                      = scene.allocateFreshGuid();
                patchDesc.kind                      = EntityKind::SplinePatch;
                patchDesc.parent                    = origDesc.parent;
                patchDesc.local                     = origDesc.local;
                patchDesc.pivot                     = origDesc.pivot;
                patchDesc.materialId                = origDesc.materialId;
                patchDesc.colorRgba8                = origDesc.colorRgba8;
                patchDesc.flags                     = origDesc.flags;
                patchDesc.splineData.cage           = std::move(bakedCage);
                patchDesc.splineData.isSurfacePatch = true;
                patchDesc.splineData.subdiv         = subdiv;
                patchDesc.splinePatchParams.mode    = SplinePatchMode::Organic;
                patchDesc.splinePatchParams.subdiv  = subdiv;
                patchDesc.splinePatchParams.autoLod = false;
                patchDesc.localSphere               = spline_edit::computeCageSphere(patchDesc.splineData.cage);

                const u32 savedCells = cells;
                const Guid128 origGuid  = origDesc.guid;
                const Guid128 patchGuid = patchDesc.guid;
                scene.destroyEntity(sel);
                const EntityId pid = scene.createEntity(patchDesc);
                scene.selectSingle(pid);
                scene.markCadDirty();

                HistoryEntry he{};
                he.label = "Bake Quad Patch";
                HistoryCustomOp op{};
                op.approxBytes = 4096u;
                if (origDesc.meshIndex != kInvalidU32)  op.meshLeases.push_back(origDesc.meshIndex);
                if (patchDesc.meshIndex != kInvalidU32) op.meshLeases.push_back(patchDesc.meshIndex);
                op.undoFn = [s = &scene, origDesc, patchGuid, savedCells]() {
                    if (EntityId p = s->findByGuid(patchGuid); p.isValid()) s->destroyEntity(p);
                    EntityId e = s->createEntity(origDesc);
                    auto& q = s->ensureQuadPatchTag(e);
                    q.cells = savedCells;
                    s->selectSingle(e);
                    s->markCadDirty();
                };
                op.redoFn = [s = &scene, patchDesc, origGuid]() {
                    if (EntityId e = s->findByGuid(origGuid); e.isValid()) s->destroyEntity(e);
                    EntityId p = s->createEntity(patchDesc);
                    s->selectSingle(p);
                    s->markCadDirty();
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                editorUi.scrollToSelected(scene);
                statusBanner = "Baked Quad Patch to editable Spline Patch";
                return;
            }
        }
        const auto sels = scene.selectedEntities();
        const EntityKind k = scene.kinds()[scene.toDense(sel)];
        // Single-selection generator / Group / FileInstance -> Make Editable or Connect Group
        if (sels.size() <= 1u) {
            if (k == EntityKind::Group) {
                auto r = cmdBus.dispatch("scene.connect", {{"ids", std::vector<EntityId>{sel}}});
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                syncGpuMeshes();
                scene.evaluateHierarchy(jobs);
                editorUi.scrollToSelected(scene);
                statusBanner = r.message;
                return;
            }
            if (k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner ||
                k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
                k == EntityKind::Boolean || k == EntityKind::SplinePatch || k == EntityKind::Unite ||
                k == EntityKind::ParamSolid || k == EntityKind::ParamSpline || k == EntityKind::Plant ||
                k == EntityKind::StockAsset ||
                (k == EntityKind::Spline && scene.meshIndices()[scene.toDense(sel)] != kInvalidU32)) {
                auto r = cmdBus.dispatch("scene.makeEditable", {{"entity", sel}});
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                syncGpuMeshes();
                statusBanner = r.message;
                editorUi.scrollToSelected(scene);
                return;
            }
        }
        // Connect >=2 selected polygon meshes or splines (consumes unreferenced sources, preserves UVs/masks/winding/parent in 1 Undo!)
        if (sels.size() >= 2u) {
            auto r = cmdBus.dispatch("scene.connect", {{"ids", sels}});
            if (r.ok) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                syncGpuMeshes();
                scene.evaluateHierarchy(jobs);
                editorUi.scrollToSelected(scene);
                statusBanner = r.message;
                return;
            }
        }
        statusBanner = "Select 2+ meshes/splines to Connect, or a generator/group to Make Editable";
    };

    auto performSplineToggleSmooth = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd) return;
        SplineNodeData next = *sd;
        auto verts = splineSel.affectedVertices(next.cage);
        if (verts.empty()) {
            for (u32 i = 0; i < next.cage.vertices.size(); ++i) verts.push_back(i);
        }
        bool any = false;
        // Context menu "Soft" always sets smooth collinear tangents (never flips already-soft vertices to hard!)
        for (u32 vi : verts) if (spline_edit::setVertexHandlesSoft(next.cage, vi)) any = true;
        if (any) {
            scene.setSplineData(sid, next, true);
            statusBanner = "Set spline smooth tangents";
        }
    };

    auto performSplineSubdivideSeg = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        if (isMorphTopologyLocked(sid)) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.segments.empty()) return;
        SplineNodeData next = *sd;
        std::vector<u32> segs = splineSel.segments;
        if (segs.empty()) segs.push_back(0u);
        u32 inserted = 0;
        for (u32 si : segs) {
            if (spline_edit::subdivideSegmentAt(next.cage, si, 0.5) != kInvalidU32) ++inserted;
        }
        if (inserted > 0) {
            splineSel.clear();
            scene.setSplineData(sid, next, true);
            statusBanner = "Split " + std::to_string(inserted) + " spline segment(s)";
        }
    };

    auto performSplineExtrudeSeg = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        if (isMorphTopologyLocked(sid)) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.segments.empty()) return;
        SplineNodeData next = *sd;
        std::vector<u32> segs = splineSel.segments;
        if (segs.empty()) {
            for (u32 i = 0; i < next.cage.segments.size(); ++i) segs.push_back(i);
        }
        const auto frontier = spline_edit::extrudeSplineSegments(next.cage, segs, {0.0, 0.5, 0.0});
        if (!frontier.empty()) {
            next.isSurfacePatch = true;
            splineSel.clear();
            splineSel.segments = frontier;
            scene.setSplineData(sid, next, true);
            statusBanner = "Extruded " + std::to_string(frontier.size()) + " spline quad(s)";
        }
    };

    auto performSplineDeleteSel = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid() || splineSel.empty()) return;
        if (isMorphTopologyLocked(sid)) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd) return;
        const spline_edit::SplineSelection beforeSpSel = splineSel;
        const std::vector<u32> beforeCells = selectedPatchCells;
        const mesh_edit::EditMode beforeMode = editMode;
        const Guid128 spGuid = scene.guids()[scene.toDense(sid)];
        const u32 undoStart = scene.undoDepth();
        SplineNodeData next = *sd;
        const u32 rem = spline_edit::deleteSplineSelection(next.cage, splineSel);
        if (rem > 0) {
            if (next.cage.segments.empty()) {
                // AGENTS.md: deleting the last spline segment removes its source owner in the same Undo transaction!
                splineSel.clear();
                selectedPatchCells.clear();
                scene.deleteEntitiesWithUndo(std::span<const EntityId>(&sid, 1), true);
                statusBanner = "Deleted last spline segment and owner";
            } else {
                scene.setSplineData(sid, next, true);
                statusBanner = "Deleted " + std::to_string(rem) + " spline element(s)";
            }
            const spline_edit::SplineSelection afterSpSel = splineSel;
            const std::vector<u32> afterCells = selectedPatchCells;
            HistoryEntry selHe{}; selHe.label = "Restore Spline Selection";
            HistoryCustomOp selOp{}; selOp.approxBytes = 256u;
            selOp.undoFn = [&scene, &splineSel, &splineSelOwner, &selectedPatchCells, &editMode, spGuid, beforeSpSel, beforeCells, beforeMode]() {
                if (EntityId e = scene.findByGuid(spGuid); e.isValid() && scene.isAlive(e)) {
                    splineSelOwner = e;
                    splineSel = beforeSpSel;
                    selectedPatchCells = beforeCells;
                    if (beforeMode != mesh_edit::EditMode::Object) editMode = beforeMode;
                }
            };
            selOp.redoFn = [&scene, &splineSel, &splineSelOwner, &selectedPatchCells, spGuid, afterSpSel, afterCells]() {
                if (EntityId e = scene.findByGuid(spGuid); e.isValid() && scene.isAlive(e)) {
                    splineSelOwner = e;
                    splineSel = afterSpSel;
                    selectedPatchCells = afterCells;
                } else {
                    splineSel.clear();
                    selectedPatchCells.clear();
                }
            };
            selHe.ops.push_back(std::move(selOp));
            scene.commitHistory(std::move(selHe));
            scene.coalesceUndoEntriesSince(undoStart, "Delete Spline Elements");
        }
    };

    auto resolveSelectedMeshIndex = [&](u32& outMeshIdx) -> bool {
        outMeshIdx = kInvalidU32;
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return false;
        const u32 mi = scene.meshIndices()[scene.toDense(sel)];
        if (mi >= assets.canonical.size()) return false;
        outMeshIdx = mi;
        return true;
    };

    auto resolveSelectedCreaseMeshes = [&](std::vector<u32>& outMeshIndices) -> bool {
        outMeshIndices.clear();
        auto addMesh = [&](u32 mi) {
            if (mi < assets.canonical.size() &&
                std::find(outMeshIndices.begin(), outMeshIndices.end(), mi) == outMeshIndices.end()) {
                outMeshIndices.push_back(mi);
            }
        };
        auto collectEntity = [&](EntityId eid) {
            if (!eid.isValid() || !scene.isAlive(eid)) return;
            const u32 slot = scene.toDense(eid);
            addMesh(scene.meshIndices()[slot]);
            if (scene.kinds()[slot] == EntityKind::StockAsset) {
                for (EntityId subId : scene.subtreeOf(eid)) {
                    if (scene.isAlive(subId)) addMesh(scene.meshIndices()[scene.toDense(subId)]);
                }
            }
        };
        collectEntity(scene.selectedEntity());
        for (EntityId e : scene.selectedEntities()) collectEntity(e);
        return !outMeshIndices.empty();
    };

    auto performMeshRetopo = [&](bool isotropic) {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) { statusBanner = "Select a mesh for Retopology"; return; }
        if (isMorphTopologyLocked(scene.selectedEntity())) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        const mesh_edit::ComponentSelection beforeSel = compSel;
        CanonicalMesh before = assets.canonical[mIdx];
        CanonicalMesh out{};
        bool ok = false;
        const bool selFacesOnly = (!isotropic && editMode == mesh_edit::EditMode::Polygon &&
                                   compSel.meshIndex == mIdx && !compSel.faces.empty());
        if (isotropic) {
            ok = cad::isotropicRemesh(before, 0.0f, 3u, true, out);
        } else {
            cad::RetopoParams rp{};
            rp.targetRatio = 0.5f;
            rp.curvatureWeight = 2.0f;
            ok = selFacesOnly ? cad::retopologizeSelectedFaces(before, compSel.faces, rp, out)
                              : cad::retopologizeQem(before, rp, out);
        }
        if (ok) {
            const size_t beforeT = before.indices.size() / 3;
            const size_t afterT  = out.indices.size() / 3;
            assets.canonical[mIdx] = std::move(out);
            commitMeshMutationWithUndo(mIdx, std::move(before),
                                       isotropic ? "Isotropic Remesh" : (selFacesOnly ? "Retopo Selected Faces" : "QEM Retopology"),
                                       beforeSel);
            statusBanner = (isotropic ? "Remesh: " : (selFacesOnly ? "Retopo (selected): " : "Retopo: ")) +
                           std::to_string(beforeT) + " -> " + std::to_string(afterT) + " tris";
        }
    };

    auto performMeshSubdivide = [&]() {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) return;
        if (isMorphTopologyLocked(scene.selectedEntity())) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        CanonicalMesh before = assets.canonical[mIdx];
        CanonicalMesh out{};
        if (cad::subdivideMesh(before, 1u, true, out)) {
            const size_t afterT = out.indices.size() / 3;
            assets.canonical[mIdx] = std::move(out);
            commitMeshMutationWithUndo(mIdx, std::move(before), "Loop Subdivide");
            statusBanner = "Subdivided -> " + std::to_string(afterT) + " tris";
        }
    };

    auto performMeshTaubinSmooth = [&]() {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) return;
        CanonicalMesh before = assets.canonical[mIdx];
        if (cad::smoothMeshTaubin(assets.canonical[mIdx], 3u)) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Taubin Smooth");
            statusBanner = "Applied Taubin volume-preserving smooth";
        }
    };

    auto performMeshSlicePlane = [&]() {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) return;
        if (isMorphTopologyLocked(scene.selectedEntity())) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        CanonicalMesh before = assets.canonical[mIdx];
        CanonicalMesh out{};
        const Vec3f c = before.bounds.center();
        if (cad::sliceMeshWithPlane(before, c, {0.0f, 1.0f, 0.0f}, true, true, out)) {
            assets.canonical[mIdx] = std::move(out);
            commitMeshMutationWithUndo(mIdx, std::move(before), "Plane Slice");
            statusBanner = "Sliced mesh with capped cross-section";
        }
    };

    auto performUvProjection = [&](uv_tools::UvProjectionKind kind) {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) { statusBanner = "Select a mesh to unwrap UVs"; return; }
        CanonicalMesh before = assets.canonical[mIdx];
        if (uv_tools::applyUvProjection(assets.canonical[mIdx], kind)) {
            const auto diag = uv_tools::computeUvDiagnostics(assets.canonical[mIdx]);
            commitMeshMutationWithUndo(mIdx, std::move(before), std::string("UV ") + uv_tools::uvProjectionLabel(kind));
            statusBanner = std::string("UV ") + uv_tools::uvProjectionLabel(kind) + ": " +
                           std::to_string(diag.islandCount) + " islands (" +
                           std::to_string(static_cast<int>(diag.uvCoverage * 100.0f)) + "% cov)";
        }
    };

    bool               softSelectionEnabled = false;
    f32                softSelectionRadius   = 0.1f; // Exact HTML default: 100 mm = 0.1 m
    u32                softHeatmapMeshIdx    = kInvalidU32;
    u64                softHeatmapSig        = 0;
    std::vector<render::WorldLineVertex> worldSplineLines;
    bool               bgDragCacheActive     = false;
    render::ShadingMode bgDragCacheMode      = render::ShadingMode::Solid;
    u32                bgDragCachePane       = 0;
    Mat4f              bgDragCacheViewProj{};
    bool               splinePartialDragActive = false;
    struct MeshLineCutPoint {
        Vec2f screenPx{};
        bool  hasSurface = false;
        Vec3f localPos{};
        u32   paneIdx  = 0u;
        u32   windowId = 0u;
    };
    bool               meshLineCutActive     = false;
    bool               meshLineCutVisibleOnly = true; // Visible-Only toggle (V key)
    std::vector<MeshLineCutPoint> meshLineCutPts;
    bool               meshLineCutDragging   = false;
    MeshLineCutPoint   meshLineCutDragStart{};
    u32                meshLineCutWindowId   = 0u;
    u32                meshLineCutPaneIdx    = 0u;
    bool               meshBridgeActive      = false;
    bool               meshBridgeHasEdgeA    = false;
    bool               meshBridgeDragging    = false;
    u32                meshBridgeWindowId    = 0u;
    mesh_edit::EdgeKey meshBridgeEdgeA{};
    std::vector<mesh_edit::EdgeKey> meshBridgeHoverEdges;
    bool               meshCloseHoleActive   = false;
    std::vector<mesh_edit::EdgeKey> meshCloseHoleHoverEdges;
    bool               meshLoopSelectActive  = false;
    std::vector<mesh_edit::EdgeKey> meshLoopSelectHoverEdges;
    // Per-entity crease-angle scrub snapshots so multi-select live scrub + Undo/Escape restores each entity's exact prior angle
    bool creaseScrubCacheValid = false;
    std::vector<std::pair<u32, CanonicalMesh>> creaseBeforeMeshes;
    struct CreaseEntityMetaBefore {
        Guid128                            guid;
        std::optional<plants::PlantParams> plant;
        std::optional<StockAssetParams>    stock;
    };
    std::vector<CreaseEntityMetaBefore> creaseBeforeMeta;
    // HUD Coordinate Manager component-mode scrub snapshot
    bool hudCompScrubActive = false;
    u32  hudCompScrubMeshIdx = kInvalidU32;
    CanonicalMesh hudCompBeforeMesh{};
    mesh_edit::ComponentSelection hudCompBeforeSel{};
    std::vector<u32> hudCompAffLogVerts;
    bool               splineDrawActive      = false;
    bool               splineDrawDraggingH   = false; // Interactive Bezier handle pull during LMB drag!
    bool               splineDrawIsDraft     = false; // Deferred Undo: 1st lone point is draft until 1st segment placed!
    EntityId           splineDrawEntity      = EntityId::invalid();
    u32                splineDrawLastVert    = kInvalidU32;
    bool               splineDrawHasPendingOut = false;
    Vec3d              splineDrawPendingOutH{};
    // W3.4: Direct spline handle drag (any view) & first-press ortho spline vertex drag (HTML FrameSpline parity!)
    bool               splineDirectDragActive   = false;
    bool               splineDirectDragIsHandle = false;
    EntityId           splineDirectDragEntity   = EntityId::invalid();
    spline_edit::SplineHandleRef splineDirectDragHandle{};
    u32                splineDirectDragVert     = kInvalidU32;
    SplineNodeData     splineDirectDragBefore{};
    Vec3d              splineDirectDragPlaneN{};
    Vec3d              splineDirectDragAnchorW{};
    Vec3d              splineDirectDragStartHitL{};
    bool               splineDirectDragModified = false;
    MeshComponentHover meshCompHover{};
    SplineControlHover splineCtrlHover{};
    ui::MultiPaneOverlays mainMultiPaneOverlays{};
    Vec2f              mainLeftPressPx{};
    bool               splineLineCutActive   = false;
    bool               splineLineCutHasStart = false;
    Vec2f              splineLineCutStartPx{};
    // Live interactive viewport drag for Spline Outline (1) and Spline Bevel (2)
    u8                 splineDragToolMode    = 0u; // 0=none, 1=outline, 2=bevel
    EntityId           splineDragToolEntity  = EntityId::invalid();
    SplineNodeData     splineDragToolBefore{};
    std::vector<u32>   splineDragToolSegs;
    std::vector<u32>   splineDragToolVerts;
    f32                splineDragToolStartX  = 0.0f;
    f32                splineDragToolStartY  = 0.0f;
    f64                splineDragToolVal     = 0.0;
    bool               splineDrawHasPendingUndo = false;
    bool               splineDrawPendingWasDraft = false;
    SplineNodeData     splineDrawUndoBefore{};
    bool               splineDirectDragWasBroken = false;
    SplineNodeData     splineDirectDragLatch{};
    Vec3d              splineDirectDragLatchVec{};
    // Interactive 3D Motion Path keyframe & spatial Bezier handle dragging + PointDeform evaluation cache
    bool                         motionKeyDragging   = false;
    bool                         motionKeyDragMoved  = false;
    u8                           motionKeyDragPart   = 0u; // 0=keyframe pos, 1=inTangent, 2=outTangent
    EntityId                     motionKeyEntity     = EntityId::invalid();
    f64                          motionKeyFrame      = 0.0;
    Vec3d                        motionKeyPlaneN{};
    Vec3d                        motionKeyStartW{};
    Vec3d                        motionKeyAnchorW{};
    f64                          motionKeyDragOppLen = 0.0;
    Vec2f                        motionKeyPressPx{};
    std::vector<AnimationTrack>  motionKeyBeforeTracks;
    // MorphMode::Solve interactive drag snapshot (for unified 1-Undo + Escape rollback!)
    bool                         morphSolveDragActive = false;
    EntityId                     morphSolveDragOwner  = EntityId::invalid();
    MorphTag                     morphSolveDragBefore{};
    // Bridge pre-selection & Line Cut polyline coalescing
    mesh_edit::ComponentSelection meshBridgePreSel{};
    bool                          meshBridgeHasPreSel       = false;
    u32                           meshLineCutSessionUndoDep = 0u;
    bool                          meshLineCutHasSessionUndo = false;
    u64                          lastPointDeformRev   = 0;
    f64                          lastPointDeformFrame = -1e30;
    bool               lookThroughCamera         = false;
    EntityId           activeCameraEntity        = EntityId::invalid();
    bool               uvProjectionMode          = false;
    EntityId           uvProjectionTarget        = EntityId::invalid();
    u64                lookThroughSyncedTransRev = 0;
    Mat4d              lookThroughSyncedWorld    = Mat4d::identity();
    bool               lookThroughSyncedValid    = false;
    bool               lookThroughNavActive      = false;
    Mat4d              lookThroughNavBeforeLocal = Mat4d::identity();
    std::unordered_map<u32, f64> cameraPivotDistMap;
    f64                lastFilePollSec      = 0.0;
    std::vector<std::filesystem::path> pendingDroppedFiles;

    auto cancelPolygonTools = [&]() {
        if (meshLineCutHasSessionUndo && scene.undoDepth() > meshLineCutSessionUndoDep + 1u) {
            scene.coalesceUndoEntriesSince(meshLineCutSessionUndoDep, "Line Cut");
        }
        meshLineCutHasSessionUndo = false;
        meshLineCutActive         = false;
        meshLineCutPts.clear();
        meshLineCutDragging       = false;
        if (meshBridgeActive && meshBridgeHasPreSel) {
            compSel = meshBridgePreSel;
        }
        meshBridgeHasPreSel      = false;
        meshBridgeActive         = false;
        meshBridgeHasEdgeA       = false;
        meshBridgeDragging       = false;
        meshBridgeHoverEdges.clear();
        meshCloseHoleActive      = false;
        meshCloseHoleHoverEdges.clear();
        meshLoopSelectActive     = false;
        meshLoopSelectHoverEdges.clear();
    };

    auto isBoundaryEdgeInTopo = [](const mesh_edit::LogicalMeshTopology& topo, mesh_edit::EdgeKey ek) -> bool {
        auto it = std::lower_bound(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek);
        if (it == topo.uniqueEdges.end() || !(*it == ek)) return false;
        const size_t idx = static_cast<size_t>(it - topo.uniqueEdges.begin());
        return idx < topo.edgeIncidentTris.size() && topo.edgeIncidentTris[idx].size() == 1u;
    };

    auto buildCutPlaneSegment = [&](EntityId owner,
                                    const ViewportCamera& cam,
                                    u32 viewW,
                                    u32 viewH,
                                    const MeshLineCutPoint& ptA,
                                    const MeshLineCutPoint& ptB,
                                    mesh_edit::CutPlaneSegment& outSeg) -> bool {
        if (!owner.isValid() || !scene.isAlive(owner)) return false;
        if (std::hypot(ptB.screenPx.x - ptA.screenPx.x, ptB.screenPx.y - ptA.screenPx.y) < 1.0f) return false;
        const Mat4d invW = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(owner)]);
        Vec3d roAw{}, rdAw{}, roBw{}, rdBw{};
        cam.screenToWorldRay(ptA.screenPx.x, ptA.screenPx.y, std::max(viewW, 1u), std::max(viewH, 1u), roAw, rdAw);
        cam.screenToWorldRay(ptB.screenPx.x, ptB.screenPx.y, std::max(viewW, 1u), std::max(viewH, 1u), roBw, rdBw);
        const Vec3d roA = invW.transformPoint(roAw);
        const Vec3d roB = invW.transformPoint(roBw);
        const Vec3d rdA = normalize(invW.transformVector(rdAw));
        const Vec3d rdB = normalize(invW.transformVector(rdBw));
        const Vec3f cf = cam.forward();
        const Vec3d vd = normalize(invW.transformVector({cf.x, cf.y, cf.z}));
        outSeg = mesh_edit::CutPlaneSegment{};
        outSeg.viewDirLocal = {static_cast<f32>(vd.x), static_cast<f32>(vd.y), static_cast<f32>(vd.z)};
        if (!cam.isOrtho()) {
            Vec3d pn = cross(rdA, rdB);
            if (length(pn) < 1e-10) return false;
            pn = normalize(pn);
            Vec3d sn = cross(pn, rdA);
            if (length(sn) < 1e-10) return false;
            sn = normalize(sn);
            if (dot(rdB, sn) < 0.0) sn = sn * -1.0;
            Vec3d en = cross(rdB, pn);
            if (length(en) < 1e-10) return false;
            en = normalize(en);
            if (dot(rdA, en) < 0.0) en = en * -1.0;
            const Vec3f eyeL{static_cast<f32>(roA.x), static_cast<f32>(roA.y), static_cast<f32>(roA.z)};
            outSeg.planeOrigin = eyeL;
            outSeg.planeNormal = {static_cast<f32>(pn.x), static_cast<f32>(pn.y), static_cast<f32>(pn.z)};
            outSeg.startOrigin = eyeL;
            outSeg.startNormal = {static_cast<f32>(sn.x), static_cast<f32>(sn.y), static_cast<f32>(sn.z)};
            outSeg.endOrigin   = eyeL;
            outSeg.endNormal   = {static_cast<f32>(en.x), static_cast<f32>(en.y), static_cast<f32>(en.z)};
            outSeg.perspective = true;
            outSeg.eyeLocal    = eyeL;
        } else {
            const Vec3d ab = roB - roA;
            if (length(ab) < 1e-10) return false;
            Vec3d pn = cross(ab, vd);
            if (length(pn) < 1e-10) return false;
            pn = normalize(pn);
            const Vec3d abDir = normalize(ab);
            outSeg.planeOrigin = {static_cast<f32>(roA.x), static_cast<f32>(roA.y), static_cast<f32>(roA.z)};
            outSeg.planeNormal = {static_cast<f32>(pn.x), static_cast<f32>(pn.y), static_cast<f32>(pn.z)};
            outSeg.startOrigin = {static_cast<f32>(roA.x), static_cast<f32>(roA.y), static_cast<f32>(roA.z)};
            outSeg.startNormal = {static_cast<f32>(abDir.x), static_cast<f32>(abDir.y), static_cast<f32>(abDir.z)};
            outSeg.endOrigin   = {static_cast<f32>(roB.x), static_cast<f32>(roB.y), static_cast<f32>(roB.z)};
            outSeg.endNormal   = {static_cast<f32>(-abDir.x), static_cast<f32>(-abDir.y), static_cast<f32>(-abDir.z)};
            outSeg.perspective = false;
            outSeg.eyeLocal    = {static_cast<f32>(roA.x), static_cast<f32>(roA.y), static_cast<f32>(roA.z)};
        }
        outSeg.hasStartPt   = ptA.hasSurface;
        outSeg.startPtLocal = ptA.localPos;
        outSeg.hasEndPt     = ptB.hasSurface;
        outSeg.endPtLocal   = ptB.localPos;
        return true;
    };

    auto executeMeshLineCutSegment = [&](EntityId owner,
                                         u32 mIdx,
                                         const ViewportCamera& cam,
                                         u32 viewW,
                                         u32 viewH,
                                         const MeshLineCutPoint& ptA,
                                         const MeshLineCutPoint& ptB) -> u32 {
        if (isMorphTopologyLocked(owner)) {
            statusBanner = "Morph active: switch to Modelling mode for topology edits";
            return 0u;
        }
        mesh_edit::CutPlaneSegment seg{};
        if (!buildCutPlaneSegment(owner, cam, viewW, viewH, ptA, ptB, seg)) return 0u;
        const mesh_edit::ComponentSelection beforeSel = compSel;
        CanonicalMesh before = assets.canonical[mIdx];
        std::span<const u32> allowedFaces{};
        std::span<const mesh_edit::EdgeKey> allowedEdges{};
        if (editMode == mesh_edit::EditMode::Polygon && !compSel.faces.empty()) {
            allowedFaces = compSel.faces;
        } else if (editMode == mesh_edit::EditMode::Edge && !compSel.edges.empty()) {
            allowedEdges = compSel.edges;
        }
        const u32 added = mesh_edit::meshLineCutPlanes(assets.canonical[mIdx], {&seg, 1}, meshLineCutVisibleOnly, allowedFaces, allowedEdges);
        if (added > 0) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Mesh Line Cut", beforeSel);
            statusBanner = "Line Cut (+" + std::to_string(added) + " tris" +
                           (meshLineCutVisibleOnly ? ", visible only)" : ", cut through)");
        } else {
            statusBanner = "Line Cut: no triangles intersected";
        }
        return added;
    };

    auto sampleLineCutPoint = [&](EntityId owner,
                                  u32 mIdx,
                                  const ViewportCamera& cam,
                                  u32 viewW,
                                  u32 viewH,
                                  f32 uiSc,
                                  f32 lx,
                                  f32 ly,
                                  bool hasSurfHit,
                                  const render::PickResultCpu& pk,
                                  bool checkOcc,
                                  u32 winId,
                                  u32 pIdx) -> MeshLineCutPoint {
        MeshLineCutPoint pt{};
        pt.screenPx = {lx, ly};
        pt.windowId = winId;
        pt.paneIdx  = pIdx;
        if (!owner.isValid() || !scene.isAlive(owner) || mIdx >= assets.canonical.size()) return pt;
        const Mat4d& mw   = scene.worldTransforms()[scene.toDense(owner)];
        const Mat4d invMw = Mat4d::inverseAffine(mw);
        const auto& cm    = assets.canonical[mIdx];
        // 1. Snap to hovered vertex (10.5px)
        const MeshComponentHover vHit = pickMeshComponentScreen(
            scene, assets, owner, compTopo, mesh_edit::EditMode::Vertex, cam, viewW, viewH, uiSc, lx, ly, hasSurfHit, pk, checkOcc);
        if (vHit.valid && vHit.logicalVert < compTopo.logicalPositions.size()) {
            pt.hasSurface = true;
            pt.localPos   = compTopo.logicalPositions[vHit.logicalVert];
            Vec2f sp{};
            if (cam.projectWorldToScreen(mw.transformPoint({pt.localPos.x, pt.localPos.y, pt.localPos.z}), viewW, viewH, sp)) {
                pt.screenPx = sp;
            }
            return pt;
        }
        // 2. Snap to hovered edge (9.5px)
        const MeshComponentHover eHit = pickMeshComponentScreen(
            scene, assets, owner, compTopo, mesh_edit::EditMode::Edge, cam, viewW, viewH, uiSc, lx, ly, hasSurfHit, pk, checkOcc);
        if (eHit.valid && eHit.edge.a < compTopo.logicalPositions.size() && eHit.edge.b < compTopo.logicalPositions.size()) {
            const Vec3f pa = compTopo.logicalPositions[eHit.edge.a];
            const Vec3f pb = compTopo.logicalPositions[eHit.edge.b];
            Vec2f s0{}, s1{};
            if (cam.projectWorldToScreen(mw.transformPoint({pa.x, pa.y, pa.z}), viewW, viewH, s0) &&
                cam.projectWorldToScreen(mw.transformPoint({pb.x, pb.y, pb.z}), viewW, viewH, s1)) {
                const f32 abx = s1.x - s0.x, aby = s1.y - s0.y;
                const f32 l2 = abx * abx + aby * aby;
                const f32 tScr = l2 > 1e-6f ? std::clamp(((lx - s0.x) * abx + (ly - s0.y) * aby) / l2, 0.0f, 1.0f) : 0.5f;
                // Compute closest 3D point on edge to perspective ray
                Vec3d roW{}, rdW{};
                cam.screenToWorldRay(lx, ly, viewW, viewH, roW, rdW);
                const Vec3d roL = invMw.transformPoint(roW);
                const Vec3d rdL = normalize(invMw.transformVector(rdW));
                const Vec3d p0{pa.x, pa.y, pa.z}, eDir = Vec3d{pb.x - pa.x, pb.y - pa.y, pb.z - pa.z};
                const Vec3d w0 = p0 - roL;
                const f64 a = dot(eDir, eDir), b = dot(eDir, rdL), c = dot(rdL, rdL);
                const f64 d = dot(eDir, w0), e = dot(rdL, w0);
                const f64 den = a * c - b * b;
                const f32 t3d = (std::abs(den) > 1e-12) ? static_cast<f32>(std::clamp((b * e - c * d) / den, 0.0, 1.0)) : tScr;
                pt.hasSurface = true;
                pt.localPos   = pa + (pb - pa) * t3d;
                Vec2f sp{};
                if (cam.projectWorldToScreen(mw.transformPoint({pt.localPos.x, pt.localPos.y, pt.localPos.z}), viewW, viewH, sp)) {
                    pt.screenPx = sp;
                }
                return pt;
            }
        }
        // 3. Surface hit (VisBuf or CPU raycast fallback)
        if (hasSurfHit && pk.hitValid != 0u && pk.entityRaw == owner.raw) {
            const Vec3d pwHit = cam.positionWorld() + Vec3d{pk.hitPosCamRel.x, pk.hitPosCamRel.y, pk.hitPosCamRel.z};
            const Vec3d lhD = invMw.transformPoint(pwHit);
            pt.hasSurface = true;
            pt.localPos   = {static_cast<f32>(lhD.x), static_cast<f32>(lhD.y), static_cast<f32>(lhD.z)};
            return pt;
        }
        if (cm.indices.size() <= 300000u) {
            Vec3d roW{}, rdW{};
            cam.screenToWorldRay(lx, ly, viewW, viewH, roW, rdW);
            const Vec3d roL = invMw.transformPoint(roW);
            const Vec3d rdL = invMw.transformVector(rdW);
            f64 bestT = 1e30;
            bool hitAny = false;
            const size_t tc = cm.indices.size() / 3u;
            for (size_t ti = 0; ti < tc; ++ti) {
                const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                f64 hitT = 0.0;
                if (rayTriangleHitLocalDist(roL, rdL, {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, hitT) && hitT < bestT) {
                    bestT = hitT;
                    hitAny = true;
                }
            }
            if (hitAny) {
                const Vec3d lhD = roL + rdL * bestT;
                pt.hasSurface = true;
                pt.localPos   = {static_cast<f32>(lhD.x), static_cast<f32>(lhD.y), static_cast<f32>(lhD.z)};
            }
        }
        return pt;
    };

    auto updatePolygonToolHover = [&](EntityId owner,
                                      u32 mIdx,
                                      const ViewportCamera& cam,
                                      u32 viewW,
                                      u32 viewH,
                                      f32 uiSc,
                                      f32 lx,
                                      f32 ly,
                                      bool hasSurfHit,
                                      const render::PickResultCpu& pk,
                                      bool checkOcc) {
        meshBridgeHoverEdges.clear();
        meshCloseHoleHoverEdges.clear();
        meshLoopSelectHoverEdges.clear();
        if (!owner.isValid() || !scene.isAlive(owner) || mIdx >= assets.canonical.size()) return;
        if (meshBridgeActive) {
            if (meshBridgeHasEdgeA) meshBridgeHoverEdges.push_back(meshBridgeEdgeA);
            const MeshComponentHover eHit = pickMeshComponentScreen(
                scene, assets, owner, compTopo, mesh_edit::EditMode::Edge, cam, viewW, viewH, uiSc, lx, ly, hasSurfHit, pk, checkOcc);
            if (eHit.valid && isBoundaryEdgeInTopo(compTopo, eHit.edge)) {
                if (!meshBridgeHasEdgeA || !(eHit.edge == meshBridgeEdgeA)) {
                    meshBridgeHoverEdges.push_back(eHit.edge);
                }
            }
        } else if (meshCloseHoleActive) {
            const MeshComponentHover eHit = pickMeshComponentScreen(
                scene, assets, owner, compTopo, mesh_edit::EditMode::Edge, cam, viewW, viewH, uiSc, lx, ly, hasSurfHit, pk, checkOcc);
            if (eHit.valid && isBoundaryEdgeInTopo(compTopo, eHit.edge)) {
                std::vector<u32> loopVerts;
                if (mesh_edit::findSimpleBoundaryLoop(assets.canonical[mIdx], compTopo, eHit.edge, loopVerts) && loopVerts.size() >= 3u) {
                    for (size_t i = 0; i < loopVerts.size(); ++i) {
                        meshCloseHoleHoverEdges.push_back(mesh_edit::EdgeKey::make(loopVerts[i], loopVerts[(i + 1) % loopVerts.size()]));
                    }
                }
            }
        } else if (meshLoopSelectActive) {
            const MeshComponentHover eHit = pickMeshComponentScreen(
                scene, assets, owner, compTopo, mesh_edit::EditMode::Edge, cam, viewW, viewH, uiSc, lx, ly, hasSurfHit, pk, checkOcc);
            if (eHit.valid) {
                meshLoopSelectHoverEdges = mesh_edit::selectEdgeLoop(assets.canonical[mIdx], compTopo, eHit.edge);
            }
        }
    };

    auto performCtrlInsertVertex = [&](EntityId owner,
                                       u32 mIdx,
                                       const ViewportCamera& cam,
                                       u32 viewW,
                                       u32 viewH,
                                       f32 uiSc,
                                       f32 lx,
                                       f32 ly,
                                       bool hasSurfHit,
                                       const render::PickResultCpu& pk,
                                       bool checkOcc,
                                       bool shiftDown) -> bool {
        if (!owner.isValid() || !scene.isAlive(owner) || mIdx >= assets.canonical.size()) return false;
        // OP-10.05: Existing vertex within capture radius ALWAYS wins and toggles selection instead of inserting!
        const MeshComponentHover existingV = pickMeshComponentScreen(
            scene, assets, owner, compTopo, mesh_edit::EditMode::Vertex, cam, viewW, viewH, uiSc, lx, ly, hasSurfHit, pk, checkOcc);
        if (existingV.valid) {
            compSel.selectVertex(existingV.logicalVert, shiftDown, true);
            return true;
        }
        const Mat4d& mw   = scene.worldTransforms()[scene.toDense(owner)];
        const Mat4d invMw = Mat4d::inverseAffine(mw);
        const auto& cm    = assets.canonical[mIdx];
        u32 canonTri = kInvalidU32;
        Vec3f localHit{};
        if (hasSurfHit && pk.hitValid != 0u && pk.entityRaw == owner.raw) {
            canonTri = assets.meshlets[mIdx].resolveCanonicalTriangle(pk.meshletAndTri >> 8u, pk.meshletAndTri & 0xFFu);
            const Vec3d pwHit = cam.positionWorld() + Vec3d{pk.hitPosCamRel.x, pk.hitPosCamRel.y, pk.hitPosCamRel.z};
            const Vec3d lhD = invMw.transformPoint(pwHit);
            localHit = {static_cast<f32>(lhD.x), static_cast<f32>(lhD.y), static_cast<f32>(lhD.z)};
        } else if (cm.indices.size() <= 300000u) {
            Vec3d roW{}, rdW{};
            cam.screenToWorldRay(lx, ly, viewW, viewH, roW, rdW);
            const Vec3d roL = invMw.transformPoint(roW);
            const Vec3d rdL = invMw.transformVector(rdW);
            f64 bestT = 1e30;
            const size_t tc = cm.indices.size() / 3u;
            for (size_t ti = 0; ti < tc; ++ti) {
                const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                f64 hitT = 0.0;
                if (rayTriangleHitLocalDist(roL, rdL, {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, hitT) && hitT < bestT) {
                    bestT    = hitT;
                    canonTri = static_cast<u32>(ti);
                }
            }
            if (canonTri != kInvalidU32) {
                const Vec3d lhD = roL + rdL * bestT;
                localHit = {static_cast<f32>(lhD.x), static_cast<f32>(lhD.y), static_cast<f32>(lhD.z)};
            }
        }
        if (canonTri == kInvalidU32 || static_cast<size_t>(canonTri) * 3u + 2u >= cm.indices.size()) return false;
        if (isMorphTopologyLocked(owner)) {
            statusBanner = "Morph active: switch to Modelling mode for topology edits";
            return true;
        }
        const u32 ci[3] = {cm.indices[canonTri * 3 + 0], cm.indices[canonTri * 3 + 1], cm.indices[canonTri * 3 + 2]};
        const u32 lv[3] = {compTopo.vertToLogical[ci[0]], compTopo.vertToLogical[ci[1]], compTopo.vertToLogical[ci[2]]};
        const f32 edgeSnapPx = 10.0f * std::max(uiSc, 1.0f);
        int bestEdge = -1;
        f32 bestEdgePx = edgeSnapPx;
        f32 bestEdgeT  = 0.5f;
        for (int e = 0; e < 3; ++e) {
            const Vec3f pa = cm.positions[ci[e]];
            const Vec3f pb = cm.positions[ci[(e + 1) % 3]];
            Vec2f s0{}, s1{};
            if (!cam.projectWorldToScreen(mw.transformPoint({pa.x, pa.y, pa.z}), viewW, viewH, s0)) continue;
            if (!cam.projectWorldToScreen(mw.transformPoint({pb.x, pb.y, pb.z}), viewW, viewH, s1)) continue;
            const f32 abx = s1.x - s0.x, aby = s1.y - s0.y;
            const f32 l2  = abx * abx + aby * aby;
            const f32 tScr = l2 > 1e-6f ? std::clamp(((lx - s0.x) * abx + (ly - s0.y) * aby) / l2, 0.0f, 1.0f) : 0.5f;
            const f32 dPx  = std::hypot(lx - (s0.x + abx * tScr), ly - (s0.y + aby * tScr));
            if (dPx < bestEdgePx) {
                bestEdgePx = dPx;
                bestEdge   = e;
                const Vec3f ab = pb - pa;
                const f32 abL2 = dot(ab, ab);
                bestEdgeT = abL2 > 1e-12f ? std::clamp(dot(localHit - pa, ab) / abL2, 0.02f, 0.98f) : std::clamp(tScr, 0.02f, 0.98f);
            }
        }
        const mesh_edit::ComponentSelection beforeSel = compSel;
        CanonicalMesh before = assets.canonical[mIdx];
        u32 newV = kInvalidU32;
        bool ok = false;
        if (bestEdge >= 0) {
            ok = mesh_edit::insertVertexOnEdge(assets.canonical[mIdx], lv[bestEdge], lv[(bestEdge + 1) % 3], bestEdgeT, newV);
        } else {
            ok = mesh_edit::insertVertexOnTriangleOrEdge(assets.canonical[mIdx], canonTri, localHit, false, newV);
        }
        if (ok) {
            compSel.selectVertex(newV, false, false);
            commitMeshMutationWithUndo(mIdx, std::move(before), "Insert Vertex", beforeSel);
            statusBanner = "Inserted vertex #" + std::to_string(newV);
        }
        return true;
    };

    resetTransientTools = [&]() {
        cancelPolygonTools();
        creaseScrubCacheValid    = false;
        creaseBeforeMeshes.clear();
        creaseBeforeMeta.clear();
        hudCompScrubActive       = false;
        hudCompScrubMeshIdx      = kInvalidU32;
        if (splineDrawIsDraft && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
            scene.destroyEntity(splineDrawEntity);
        }
        splineDrawActive         = false;
        splineDrawDraggingH      = false;
        splineDrawHasPendingUndo = false;
        splineDrawPendingWasDraft = false;
        splineDrawIsDraft        = false;
        splineDrawEntity         = EntityId::invalid();
        splineDrawLastVert       = kInvalidU32;
        splineDrawHasPendingOut  = false;
        splineDirectDragActive   = false;
        splineLineCutActive      = false;
        splineLineCutHasStart    = false;
        splineDragToolMode       = 0u;
        splineDragToolEntity     = EntityId::invalid();
        splineSel.clear();
        selectedPatchCells.clear();
        uvProjectionMode         = false;
        uvProjectionTarget       = EntityId::invalid();
        lookThroughCamera        = false;
        activeCameraEntity       = EntityId::invalid();
        lookThroughSyncedValid   = false;
        lookThroughNavActive     = false;
        motionKeyDragging        = false;
        pendingDroppedFiles.clear();
    };

    auto performConvertToSplinePatch = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        const u32 slot = scene.toDense(sel);
        const u32 mIdx = scene.meshIndices()[slot];
        if (mIdx >= assets.canonical.size()) { statusBanner = "Select a polygon mesh for To Spline Patch"; return; }
        SplineCageData cage{};
        if (!spline_edit::convertMeshToSplinePatch(assets.canonical[mIdx], cage, assets.canonical[mIdx].creaseAngleDeg)) {
            statusBanner = "Could not convert mesh to Spline Patch";
            return;
        }
        EntityCreateDesc d{};
        d.name               = scene.names()[slot] + "_Patch";
        d.kind               = EntityKind::SplinePatch;
        d.parent             = scene.parentOf(sel);
        d.local              = scene.localTransforms()[slot];
        d.pivot              = scene.localPivots()[slot];
        d.materialId         = scene.materialIds()[slot];
        d.colorRgba8         = scene.colors()[slot];
        d.splineData.cage    = std::move(cage);
        d.splineData.isSurfacePatch = true;
        d.splinePatchParams.mode    = SplinePatchMode::Cad;
        d.splinePatchParams.subdiv  = 6;
        d.localSphere        = spline_edit::computeCageSphere(d.splineData.cage);
        const EntityId pid = scene.createEntityWithUndo(d, "To Spline Patch");
        scene.markCadDirty();
        scene.selectSingle(pid);
        editorUi.scrollToSelected(scene);
        statusBanner = "Converted mesh to editable Spline Patch (" +
                       std::to_string(scene.splineData(pid)->cage.sourceCells.size()) + " cells)";
    };

    auto attachQuadPatchTagWithUndo = [&](EntityId target) {
        if (!target.isValid() || !scene.isAlive(target)) return;
        if (scene.quadPatchTag(target)) {
            scene.selectSingle(target);
            editorUi.selectQuadPatchTag(target);
            return;
        }
        const Guid128 g = scene.guids()[scene.toDense(target)];
        auto& qt = scene.ensureQuadPatchTag(target);
        qt.cells = 64u;
        scene.selectSingle(target);
        editorUi.selectQuadPatchTag(target);
        HistoryEntry he{};
        he.label = "Add Quad Patch";
        HistoryCustomOp op{};
        op.approxBytes = 64u;
        op.undoFn = [s = &scene, g]() {
            if (EntityId e = s->findByGuid(g); e.isValid()) s->removeQuadPatchTag(e);
        };
        op.redoFn = [s = &scene, g]() {
            if (EntityId e = s->findByGuid(g); e.isValid()) { auto& q = s->ensureQuadPatchTag(e); q.cells = 64u; }
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        statusBanner = "Applied Quad Patch to " + scene.names()[scene.toDense(target)];
    };

    auto performMeshCloseHole = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (isMorphTopologyLocked(owner)) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        std::vector<mesh_edit::EdgeKey> seedEdges;
        for (const auto& ek : compSel.edges) {
            if (isBoundaryEdgeInTopo(compTopo, ek)) seedEdges.push_back(ek);
        }
        if (seedEdges.empty()) {
            const auto& cm = assets.canonical[mIdx];
            const size_t tc = cm.indices.size() / 3;
            if (!compSel.faces.empty()) {
                for (u32 f : compSel.faces) {
                    if (f >= tc) continue;
                    const u32 lv[3] = {
                        compTopo.vertToLogical[cm.indices[f * 3 + 0]],
                        compTopo.vertToLogical[cm.indices[f * 3 + 1]],
                        compTopo.vertToLogical[cm.indices[f * 3 + 2]]
                    };
                    for (int e = 0; e < 3; ++e) {
                        const auto ek = mesh_edit::EdgeKey::make(lv[e], lv[(e + 1) % 3]);
                        if (isBoundaryEdgeInTopo(compTopo, ek)) seedEdges.push_back(ek);
                    }
                }
            } else if (!compSel.vertices.empty()) {
                std::unordered_set<u32> vs(compSel.vertices.begin(), compSel.vertices.end());
                for (size_t ei = 0; ei < compTopo.uniqueEdges.size(); ++ei) {
                    if (compTopo.edgeIncidentTris[ei].size() == 1u) {
                        const auto ek = compTopo.uniqueEdges[ei];
                        if (vs.contains(ek.a) || vs.contains(ek.b)) seedEdges.push_back(ek);
                    }
                }
            }
        }
        if (!seedEdges.empty()) {
            const mesh_edit::ComponentSelection beforeSel = compSel;
            CanonicalMesh before = assets.canonical[mIdx];
            u32 totalAdded = 0u;
            for (const auto& ek : seedEdges) {
                totalAdded += mesh_edit::closeBoundaryHole(assets.canonical[mIdx], ek);
            }
            if (totalAdded > 0) {
                cancelPolygonTools();
                commitMeshMutationWithUndo(mIdx, std::move(before), "Close Hole", beforeSel);
                statusBanner = "Closed hole (+" + std::to_string(totalAdded) + " tris)";
                return;
            }
        }
        // Interactive Close Hole mode (matching HTML: hover highlights candidate boundary rim, click closes it!)
        const bool nextOn = !meshCloseHoleActive;
        cancelPolygonTools();
        meshCloseHoleActive = nextOn;
        statusBanner = meshCloseHoleActive
                           ? "Close Hole: hover and click a boundary rim (Esc/RMB cancels)"
                           : "Close Hole OFF";
    };

    auto commitMeshLineCut = [&]() {
        if (meshLineCutHasSessionUndo && scene.undoDepth() > meshLineCutSessionUndoDep + 1u) {
            scene.coalesceUndoEntriesSince(meshLineCutSessionUndoDep, "Line Cut");
        }
        meshLineCutHasSessionUndo = false;
        if (meshLineCutPts.size() < 2) {
            meshLineCutPts.clear();
            meshLineCutDragging = false;
            meshLineCutActive   = false;
            return;
        }
        // Segments are already cut incrementally on each click/drag; Enter finishes & coalesces the polyline session!
        meshLineCutPts.clear();
        meshLineCutDragging = false;
        meshLineCutActive   = false;
        statusBanner        = "Line Cut finished";
    };

    auto performMeshBridge = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (isMorphTopologyLocked(owner)) { statusBanner = "Morph active: switch to Modelling mode for topology edits"; return; }
        if (compSel.edges.size() >= 2) {
            const mesh_edit::ComponentSelection beforeSel = compSel;
            CanonicalMesh before = assets.canonical[mIdx];
            const u32 added = mesh_edit::bridgeEdgeChains(assets.canonical[mIdx], compSel.edges);
            if (added > 0) {
                meshBridgeHasPreSel = false;
                cancelPolygonTools();
                commitMeshMutationWithUndo(mIdx, std::move(before), "Bridge Edges", beforeSel);
                statusBanner = "Bridged edges (+" + std::to_string(added) + " tris)";
                return;
            }
            statusBanner = "Bridge failed: select matching open boundary edges";
            return;
        }
        // Interactive Bridge mode (2-click OR drag A->B; pre-arm edge A only if 1 boundary edge is selected!)
        const bool nextOn = !meshBridgeActive;
        cancelPolygonTools();
        if (nextOn) {
            editMode            = mesh_edit::EditMode::Edge;
            meshBridgePreSel    = compSel;
            meshBridgeHasPreSel = true;
            meshBridgeActive    = true;
            meshBridgeHasEdgeA  = (compSel.edges.size() == 1 && isBoundaryEdgeInTopo(compTopo, compSel.edges[0]));
            if (meshBridgeHasEdgeA) meshBridgeEdgeA = compSel.edges[0];
            statusBanner = meshBridgeHasEdgeA
                               ? "Bridge: click second boundary edge to connect (Esc/RMB cancels)"
                               : "Bridge: click or drag between two boundary edges (Esc/RMB cancels)";
        } else {
            statusBanner = "Bridge OFF";
        }
    };

    auto performMeshSelectLoop = [&]() {
        if (editMode != mesh_edit::EditMode::Object) {
            if (const EntityId sid = syncSplineSelOwner(); sid.isValid()) {
                if (const auto* sd = scene.splineData(sid); sd && !sd->cage.segments.empty()) {
                    const auto& cage = sd->cage;
                    std::vector<u32> seeds = splineSel.segments;
                    if (seeds.empty()) {
                        for (u32 v : splineSel.vertices) {
                            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                if (cage.segments[si].a == v || cage.segments[si].b == v) seeds.push_back(si);
                            }
                        }
                    }
                    if (seeds.empty()) seeds.push_back(0u);
                    std::unordered_map<u32, std::vector<u32>> adjSegs;
                    for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                        adjSegs[cage.segments[si].a].push_back(si);
                        adjSegs[cage.segments[si].b].push_back(si);
                    }
                    std::unordered_set<u32> visSegs;
                    std::vector<u32> q = seeds;
                    for (u32 s : q) visSegs.insert(s);
                    while (!q.empty()) {
                        const u32 cur = q.back(); q.pop_back();
                        if (cur >= cage.segments.size()) continue;
                        const auto& seg = cage.segments[cur];
                        for (u32 ep : {seg.a, seg.b}) {
                            const auto& inc = adjSegs[ep];
                            if (inc.size() == 2u) {
                                for (u32 nb : inc) {
                                    if (visSegs.insert(nb).second) q.push_back(nb);
                                }
                            }
                        }
                    }
                    splineSel.clear();
                    for (u32 si : visSegs) {
                        splineSel.selectSegment(si, true, false);
                        if (si < cage.segments.size()) {
                            splineSel.selectVertex(cage.segments[si].a, true, false);
                            splineSel.selectVertex(cage.segments[si].b, true, false);
                        }
                    }
                    statusBanner = "Selected spline loop (" + std::to_string(splineSel.segments.size()) + " segs)";
                    return;
                }
            }
        }
        if (editMode != mesh_edit::EditMode::Vertex && editMode != mesh_edit::EditMode::Edge) return;
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        mesh_edit::EdgeKey seedEdge{};
        bool hasSeed = false;
        if (editMode == mesh_edit::EditMode::Edge && !compSel.edges.empty()) {
            seedEdge = compSel.edges.back();
            hasSeed  = true;
        } else if (editMode == mesh_edit::EditMode::Vertex && !compSel.vertices.empty()) {
            std::unordered_set<u32> vSet(compSel.vertices.begin(), compSel.vertices.end());
            for (const auto& e : compTopo.uniqueEdges) {
                if (vSet.contains(e.a) && vSet.contains(e.b)) { seedEdge = e; hasSeed = true; break; }
            }
            if (!hasSeed && compSel.vertices.size() == 1) {
                const u32 sv = compSel.vertices[0];
                for (const auto& e : compTopo.uniqueEdges) {
                    if (e.a == sv || e.b == sv) { seedEdge = e; hasSeed = true; break; }
                }
            }
        }
        if (hasSeed) {
            auto loop = mesh_edit::selectEdgeLoop(assets.canonical[mIdx], compTopo, seedEdge);
            if (!loop.empty()) {
                cancelPolygonTools();
                if (editMode == mesh_edit::EditMode::Vertex) {
                    compSel.vertices.clear();
                    for (const auto& e : loop) {
                        compSel.selectVertex(e.a, true, false);
                        compSel.selectVertex(e.b, true, false);
                    }
                    statusBanner = "Selected vertex loop (" + std::to_string(compSel.vertices.size()) + " verts)";
                } else {
                    compSel.edges = std::move(loop);
                    statusBanner = "Selected edge loop (" + std::to_string(compSel.edges.size()) + " edges)";
                }
                return;
            }
        }
        // Enter interactive Loop Selection mode (hover previews loop in #8affab, click selects, Shift adds, Esc/RMB cancels)
        const bool nextOn = !meshLoopSelectActive;
        cancelPolygonTools();
        meshLoopSelectActive = nextOn;
        statusBanner = meshLoopSelectActive
                           ? "Loop Selection: hover and click an edge (Shift adds, Esc/RMB cancels)"
                           : "Loop Selection OFF";
    };

    auto performMeshSelectIsland = [&](const ViewportCamera* overrideCam = nullptr,
                                       f32 overrideLx = -1.0f, f32 overrideLy = -1.0f,
                                       u32 overrideW = 0u, u32 overrideH = 0u, f32 overrideDpi = 0.0f,
                                       bool add = false) {
        const auto& pane = panes[activePaneIdx];
        const ViewportCamera& useCam = overrideCam ? *overrideCam : pane.cam;
        const f32 mx = mainWin.input().mouseX;
        const f32 my = mainWin.input().mouseY;
        const bool mouseInPane = overrideCam
            ? (overrideLx >= 0.0f && overrideLy >= 0.0f && overrideLx < static_cast<f32>(overrideW) && overrideLy < static_cast<f32>(overrideH))
            : (mx >= pane.rectPx.x && mx < pane.rectPx.z && my >= pane.rectPx.y && my < pane.rectPx.w);
        const f32 lx = overrideCam ? overrideLx : (mx - pane.rectPx.x);
        const f32 ly = overrideCam ? overrideLy : (my - pane.rectPx.y);
        const u32 pw = overrideCam ? std::max(1u, overrideW) : static_cast<u32>(std::max(1.0f, pane.rectPx.z - pane.rectPx.x));
        const u32 ph = overrideCam ? std::max(1u, overrideH) : static_cast<u32>(std::max(1.0f, pane.rectPx.w - pane.rectPx.y));
        const f32 useDpi = (overrideDpi > 0.0f) ? overrideDpi : mainWin.dpiScale();
        if (editMode != mesh_edit::EditMode::Object) {
            if (const EntityId sid = syncSplineSelOwner(); sid.isValid()) {
                if (const auto* sd = scene.splineData(sid); sd && !sd->cage.vertices.empty()) {
                    const auto& cage = sd->cage;
                    std::vector<u32> q;
                    if (mouseInPane) {
                        const Mat4d& sw = scene.worldTransforms()[scene.toDense(sid)];
                        auto projFn = [&](Vec3d wp, Vec2f& outPx) -> bool {
                            return useCam.projectWorldToScreen(wp, pw, ph, outPx);
                        };
                        const u8 mask = (editMode == mesh_edit::EditMode::Edge) ? 0x5u : 0x7u;
                        const auto hit = spline_edit::pickSplineControl(cage, splineSel, sw, projFn, lx, ly, 12.0f * useDpi, mask);
                        if (hit.kind == spline_edit::SplinePickKind::Vertex && hit.index < cage.vertices.size()) {
                            q.push_back(hit.index);
                        } else if (hit.kind == spline_edit::SplinePickKind::Segment && hit.index < cage.segments.size()) {
                            q.push_back(cage.segments[hit.index].a);
                            q.push_back(cage.segments[hit.index].b);
                        } else if (hit.kind == spline_edit::SplinePickKind::Handle && hit.index < cage.segments.size()) {
                            q.push_back(hit.handleIsStart ? cage.segments[hit.index].a : cage.segments[hit.index].b);
                        }
                    }
                    if (q.empty()) {
                        q = splineSel.vertices;
                        for (u32 si : splineSel.segments) {
                            if (si < cage.segments.size()) {
                                q.push_back(cage.segments[si].a);
                                q.push_back(cage.segments[si].b);
                            }
                        }
                        if (q.empty() && splineSel.activeHandle.isValid() && splineSel.activeHandle.segIdx < cage.segments.size()) {
                            const auto& s = cage.segments[splineSel.activeHandle.segIdx];
                            q.push_back(splineSel.activeHandle.isStart ? s.a : s.b);
                        }
                    }
                    if (q.empty()) return; // Do not blindly select vertex 0 when nothing is hovered or selected!
                    std::unordered_set<u32> visV(q.begin(), q.end());
                    std::unordered_set<u32> visS;
                    while (!q.empty()) {
                        const u32 cur = q.back(); q.pop_back();
                        for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                            const auto& seg = cage.segments[si];
                            if (seg.a == cur || seg.b == cur) {
                                visS.insert(si);
                                const u32 nb = (seg.a == cur) ? seg.b : seg.a;
                                if (visV.insert(nb).second) q.push_back(nb);
                            }
                        }
                    }
                    if (!add) splineSel.clear();
                    // Mode-pure selection matching HTML: Vertex -> vertices only, Edge -> segments only!
                    if (editMode == mesh_edit::EditMode::Vertex) {
                        for (u32 v : visV) splineSel.selectVertex(v, true, false);
                        statusBanner = "Selected spline component (" + std::to_string(splineSel.vertices.size()) + " verts)";
                    } else {
                        for (u32 si : visS) splineSel.selectSegment(si, true, false);
                        statusBanner = "Selected spline component (" + std::to_string(splineSel.segments.size()) + " segs)";
                    }
                    return;
                }
            }
        }
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        const auto& cm = assets.canonical[mIdx];
        u32 seedTri = kInvalidU32;
        const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
        // First try screen-space component pick under cursor (works on silhouette vertices/edges, wireframe, & detached views!)
        if (mouseInPane) {
            const render::PickResultCpu emptyPk{};
            const bool checkOcc = overrideCam ? false
                : (pane.shadingMode != render::ShadingMode::Wireframe &&
                   pane.shadingMode != render::ShadingMode::IsoparmsOnly &&
                   pane.shadingMode != render::ShadingMode::Off);
            const MeshComponentHover cHit = pickMeshComponentScreen(
                scene, assets, owner, compTopo, editMode, useCam, pw, ph, useDpi, lx, ly, false, emptyPk, checkOcc);
            if (cHit.valid) {
                if (editMode == mesh_edit::EditMode::Polygon && cHit.triIndex < tc) {
                    seedTri = cHit.triIndex;
                } else if (editMode == mesh_edit::EditMode::Edge) {
                    auto itE = std::lower_bound(compTopo.uniqueEdges.begin(), compTopo.uniqueEdges.end(), cHit.edge);
                    if (itE != compTopo.uniqueEdges.end() && *itE == cHit.edge) {
                        const size_t ei = static_cast<size_t>(itE - compTopo.uniqueEdges.begin());
                        if (ei < compTopo.edgeIncidentTris.size() && !compTopo.edgeIncidentTris[ei].empty()) {
                            seedTri = compTopo.edgeIncidentTris[ei][0];
                        }
                    }
                } else if (editMode == mesh_edit::EditMode::Vertex) {
                    for (u32 t = 0; t < tc; ++t) {
                        if (compTopo.vertToLogical[cm.indices[t * 3 + 0]] == cHit.logicalVert ||
                            compTopo.vertToLogical[cm.indices[t * 3 + 1]] == cHit.logicalVert ||
                            compTopo.vertToLogical[cm.indices[t * 3 + 2]] == cHit.logicalVert) {
                            seedTri = t; break;
                        }
                    }
                }
            }
        }
        // Fallback: direct raycast using `useCam` (not hardcoded `pane.cam`!)
        if (seedTri == kInvalidU32 && mouseInPane) {
            Vec3d rayO{}, rayD{};
            useCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
            const Mat4d invW = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(owner)]);
            const Vec3d rOL = invW.transformPoint(rayO);
            const Vec3d rDL = normalize(invW.transformVector(rayD));
            f64 bestT = 1e30;
            for (u32 t = 0; t < tc; ++t) {
                const Vec3f& pa = cm.positions[cm.indices[t * 3 + 0]];
                const Vec3f& pb = cm.positions[cm.indices[t * 3 + 1]];
                const Vec3f& pc = cm.positions[cm.indices[t * 3 + 2]];
                const Vec3d a{pa.x, pa.y, pa.z}, b{pb.x, pb.y, pb.z}, c{pc.x, pc.y, pc.z};
                const Vec3d e1 = b - a, e2 = c - a;
                const Vec3d h = cross(rDL, e2);
                const f64 det = dot(e1, h);
                if (std::abs(det) < 1e-12) continue;
                const f64 invDet = 1.0 / det;
                const Vec3d s = rOL - a;
                const f64 u = dot(s, h) * invDet;
                if (u < -1e-5 || u > 1.0 + 1e-5) continue;
                const Vec3d qv = cross(s, e1);
                const f64 v = dot(rDL, qv) * invDet;
                if (v < -1e-5 || u + v > 1.0 + 1e-5) continue;
                const f64 th = dot(e2, qv) * invDet;
                if (th > 1e-6 && th < bestT) { bestT = th; seedTri = t; }
            }
        }
        if (seedTri == kInvalidU32 && editMode == mesh_edit::EditMode::Polygon && !compSel.faces.empty()) {
            seedTri = compSel.faces.back();
        } else if (seedTri == kInvalidU32 && editMode == mesh_edit::EditMode::Edge && !compSel.edges.empty()) {
            const auto ek = compSel.edges.back();
            auto itE = std::lower_bound(compTopo.uniqueEdges.begin(), compTopo.uniqueEdges.end(), ek);
            if (itE != compTopo.uniqueEdges.end() && *itE == ek) {
                const size_t ei = static_cast<size_t>(itE - compTopo.uniqueEdges.begin());
                if (ei < compTopo.edgeIncidentTris.size() && !compTopo.edgeIncidentTris[ei].empty()) {
                    seedTri = compTopo.edgeIncidentTris[ei][0];
                }
            }
        } else if (seedTri == kInvalidU32 && editMode == mesh_edit::EditMode::Vertex && !compSel.vertices.empty()) {
            const u32 lvTarget = compSel.vertices.back();
            for (u32 t = 0; t < tc; ++t) {
                if (compTopo.vertToLogical[cm.indices[t * 3 + 0]] == lvTarget ||
                    compTopo.vertToLogical[cm.indices[t * 3 + 1]] == lvTarget ||
                    compTopo.vertToLogical[cm.indices[t * 3 + 2]] == lvTarget) {
                    seedTri = t; break;
                }
            }
        }
        if (seedTri == kInvalidU32) { statusBanner = "Hover or select a face/edge/vertex first for Select Connected"; return; }
        auto isl = mesh_edit::selectConnectedIsland(cm, compTopo, seedTri);
        if (!isl.empty()) {
            if (editMode == mesh_edit::EditMode::Vertex) {
                if (!add) compSel.vertices.clear();
                for (u32 t : isl) {
                    for (int k = 0; k < 3; ++k) compSel.selectVertex(compTopo.vertToLogical[cm.indices[t * 3 + k]], true, false);
                }
                statusBanner = "Selected connected (" + std::to_string(compSel.vertices.size()) + " verts)";
            } else if (editMode == mesh_edit::EditMode::Edge) {
                if (!add) compSel.edges.clear();
                for (u32 t : isl) {
                    const u32 lv[3] = {
                        compTopo.vertToLogical[cm.indices[t * 3 + 0]],
                        compTopo.vertToLogical[cm.indices[t * 3 + 1]],
                        compTopo.vertToLogical[cm.indices[t * 3 + 2]]
                    };
                    for (int e = 0; e < 3; ++e) compSel.selectEdge(mesh_edit::EdgeKey::make(lv[e], lv[(e + 1) % 3]), true, false);
                }
                statusBanner = "Selected connected (" + std::to_string(compSel.edges.size()) + " edges)";
            } else {
                if (!add) compSel.faces.clear();
                for (u32 t : isl) compSel.selectFace(t, true, false);
                statusBanner = "Selected connected (" + std::to_string(compSel.faces.size()) + " faces)";
            }
        }
    };

    auto performMeshInvertSelection = [&]() {
        if (editMode != mesh_edit::EditMode::Object) {
            if (const EntityId sid = syncSplineSelOwner(); sid.isValid()) {
                if (const auto* sd = scene.splineData(sid)) {
                    const auto& cage = sd->cage;
                    if (editMode == mesh_edit::EditMode::Vertex) {
                        std::unordered_set<u32> cur(splineSel.vertices.begin(), splineSel.vertices.end());
                        splineSel.clear();
                        for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                            if (!cur.contains(vi)) splineSel.selectVertex(vi, true, false);
                        }
                    } else {
                        std::unordered_set<u32> cur(splineSel.segments.begin(), splineSel.segments.end());
                        splineSel.clear();
                        for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                            if (!cur.contains(si)) splineSel.selectSegment(si, true, false);
                        }
                    }
                    statusBanner = "Inverted spline selection";
                    return;
                }
            }
        }
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (ensureComponentTopology(owner, mIdx)) {
            if (editMode == mesh_edit::EditMode::Vertex) {
                std::vector<u32> inv;
                for (u32 v = 0; v < compTopo.logicalVertexCount(); ++v) {
                    if (!std::binary_search(compSel.vertices.begin(), compSel.vertices.end(), v)) inv.push_back(v);
                }
                compSel.vertices = std::move(inv);
            } else if (editMode == mesh_edit::EditMode::Edge) {
                std::vector<mesh_edit::EdgeKey> inv;
                for (const auto& e : compTopo.uniqueEdges) {
                    if (!std::binary_search(compSel.edges.begin(), compSel.edges.end(), e)) inv.push_back(e);
                }
                compSel.edges = std::move(inv);
            } else if (editMode == mesh_edit::EditMode::Polygon) {
                const u32 tc = static_cast<u32>(assets.canonical[mIdx].indices.size() / 3);
                std::vector<u32> inv;
                for (u32 t = 0; t < tc; ++t) {
                    if (!std::binary_search(compSel.faces.begin(), compSel.faces.end(), t)) inv.push_back(t);
                }
                compSel.faces = std::move(inv);
            }
            statusBanner = "Inverted component selection";
        }
    };

    auto performMeshAssignFaceMaterial = [&]() {
        if (scene.materials().empty()) return;
        const u32 matId = std::min(editorUi.activeMaterialIndex(), static_cast<u32>(scene.materials().size()) - 1u);
        // SplinePatch Polygon mode: persist cell-indexed MaterialFaceTag so painted cells survive rebuilds & Undo!
        const EntityId selEnt = scene.selectedEntity();
        if (selEnt.isValid() && scene.isAlive(selEnt) && !selectedPatchCells.empty()) {
            const EntityKind sk = scene.kinds()[scene.toDense(selEnt)];
            const auto* sd = scene.splineData(selEnt);
            if (sk == EntityKind::SplinePatch || (sk == EntityKind::Spline && sd && sd->isSurfacePatch)) {
                auto prevTags = scene.materialTags(selEnt) ? *scene.materialTags(selEnt) : std::vector<MaterialFaceTag>{};
                auto nextTags = prevTags;
                // Remove painted cells from prior cell tags and append/update tag for matId
                std::unordered_set<u32> paintedSet(selectedPatchCells.begin(), selectedPatchCells.end());
                for (auto& t : nextTags) {
                    std::erase_if(t.cellIndices, [&](u32 c) { return paintedSet.contains(c); });
                }
                std::erase_if(nextTags, [](const MaterialFaceTag& t) { return t.cellIndices.empty() && t.faceIndices.empty(); });
                MaterialFaceTag newTag{};
                newTag.tagUid      = Guid128{};
                newTag.materialId  = matId;
                newTag.cellIndices = selectedPatchCells;
                nextTags.push_back(std::move(newTag));
                const Guid128 g = scene.guids()[scene.toDense(selEnt)];
                scene.setMaterialTags(selEnt, nextTags);
                scene.markCadDirty();
                HistoryCustomOp op{};
                op.undoFn = [&scene, g, prevTags]() {
                    if (EntityId e = scene.findByGuid(g); e.isValid()) { scene.setMaterialTags(e, prevTags); scene.markCadDirty(); }
                };
                op.redoFn = [&scene, g, nextTags]() {
                    if (EntityId e = scene.findByGuid(g); e.isValid()) { scene.setMaterialTags(e, nextTags); scene.markCadDirty(); }
                };
                scene.commitHistory(HistoryEntry{"Paint SplinePatch Cell Material", {std::move(op)}});
                statusBanner = "Painted " + std::to_string(selectedPatchCells.size()) + " patch cell(s) with " + scene.materials()[matId].name;
                return;
            }
        }
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.faces.empty()) { statusBanner = "Select polygon faces to paint"; return; }
        if (scene.assignMaskedMaterialWithUndo(owner, matId, compSel.faces, {})) {
            statusBanner = "Painted " + std::to_string(compSel.faces.size()) + " face(s) with " + scene.materials()[matId].name;
        }
    };

    auto performSplineOutline = [&](f64 explicitOffset = -1.0, bool interactiveDrag = false) {
        if (splineDragToolMode != 0 && splineDragToolEntity.isValid() && scene.isAlive(splineDragToolEntity)) {
            scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
            splineDragToolMode = 0u;
        }
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.segments.empty()) return;
        std::vector<u32> segs = splineSel.segments;
        if (segs.empty() && splineSel.vertices.size() >= 2) {
            std::unordered_set<u32> vSet(splineSel.vertices.begin(), splineSel.vertices.end());
            for (u32 i = 0; i < sd->cage.segments.size(); ++i) {
                if (vSet.contains(sd->cage.segments[i].a) && vSet.contains(sd->cage.segments[i].b)) segs.push_back(i);
            }
        }
        if (segs.empty()) { for (u32 i = 0; i < sd->cage.segments.size(); ++i) segs.push_back(i); }
        if (interactiveDrag) {
            splineDragToolMode   = 1u; // Outline
            splineDragToolEntity = sid;
            splineDragToolBefore = *sd;
            splineDragToolSegs   = std::move(segs);
            splineDragToolStartX = mainWin.input().mouseX;
            splineDragToolStartY = mainWin.input().mouseY;
            splineDragToolVal    = 0.0;
            statusBanner         = "Spline Outline: move diagonally for offset (Shift connects rings), Click apply, Esc cancel";
            return;
        }
        SplineNodeData next = *sd;
        const f64 dist = (explicitOffset >= 0.0) ? explicitOffset : 0.15;
        auto created = spline_edit::outlineSplineSelection(next.cage, segs, dist, mainWin.input().shiftDown);
        if (!created.empty()) {
            splineSel.clear();
            splineSel.segments = std::move(created);
            scene.setSplineData(sid, next, true);
            statusBanner = "Outlined spline (+" + std::to_string(splineSel.segments.size()) + " segs)";
        }
    };

    auto performSplineBevel = [&](f64 explicitRadius = -1.0, bool interactiveDrag = false) {
        if (splineDragToolMode != 0 && splineDragToolEntity.isValid() && scene.isAlive(splineDragToolEntity)) {
            scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
            splineDragToolMode = 0u;
        }
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.vertices.empty()) return;
        std::vector<u32> verts = splineSel.vertices;
        if (verts.empty()) { for (u32 i = 0; i < sd->cage.vertices.size(); ++i) verts.push_back(i); }
        if (interactiveDrag) {
            splineDragToolMode   = 2u; // Bevel
            splineDragToolEntity = sid;
            splineDragToolBefore = *sd;
            splineDragToolVerts  = std::move(verts);
            splineDragToolStartX = mainWin.input().mouseX;
            splineDragToolStartY = mainWin.input().mouseY;
            splineDragToolVal    = 0.0;
            statusBanner         = "Spline Bevel: move diagonally to set size, Click apply, Esc cancel";
            return;
        }
        SplineNodeData next = *sd;
        const f64 rad = (explicitRadius >= 0.0) ? explicitRadius : 0.15;
        const u32 cnt = spline_edit::bevelSplineVertices(next.cage, verts, rad);
        if (cnt > 0) {
            splineSel.clear();
            scene.setSplineData(sid, next, true);
            statusBanner = "Beveled " + std::to_string(cnt) + " spline corner(s)";
        }
    };

    auto performSplineToggleBorder = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.segments.empty()) return;
        SplineNodeData next = *sd;
        std::vector<u32> segs = splineSel.segments;
        if (segs.empty()) { for (u32 i = 0; i < next.cage.segments.size(); ++i) segs.push_back(i); }
        if (spline_edit::toggleBorderOnSegments(next.cage, segs)) {
            scene.setSplineData(sid, next, true);
            statusBanner = "Toggled SplinePatch border constraint";
        }
    };

    auto performSplineHandlesMode = [&](bool equal) {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd) return;
        SplineNodeData next = *sd;
        auto verts = splineSel.affectedVertices(next.cage);
        if (verts.empty()) { for (u32 i = 0; i < next.cage.vertices.size(); ++i) verts.push_back(i); }
        bool any = false;
        for (u32 vi : verts) {
            if (equal ? spline_edit::equalizeVertexHandles(next.cage, vi) : spline_edit::setVertexHandlesHard(next.cage, vi)) any = true;
        }
        if (any) {
            scene.setSplineData(sid, next, true);
            statusBanner = equal ? "Equalized spline handles" : "Set hard spline corners";
        }
    };

    auto toggleCurvatureTagWithUndo = [&](EntityId target, bool fromViewport) {
        if (!target.isValid() || !scene.isAlive(target)) return;
        const Guid128 g = scene.guids()[scene.toDense(target)];
        const auto* beforePtr = scene.curvatureTags(target);
        const bool hadBefore = (beforePtr != nullptr && !beforePtr->empty());
        const std::vector<CurvatureTag> beforeTags = hadBefore ? *beforePtr : std::vector<CurvatureTag>{};
        if (hadBefore) {
            scene.removeCurvatureTag(target);
            statusBanner = fromViewport
                               ? ("Removed Curvature from " + scene.names()[scene.toDense(target)])
                               : "Removed Curvature tag";
        } else {
            scene.ensureCurvatureTag(target);
            statusBanner = fromViewport
                               ? ("Applied Curvature to " + scene.names()[scene.toDense(target)])
                               : "Attached Curvature tag";
        }
        const auto* afterPtr = scene.curvatureTags(target);
        const std::vector<CurvatureTag> afterTags = afterPtr ? *afterPtr : std::vector<CurvatureTag>{};
        scene.markCadDirty();
        HistoryEntry he{};
        he.label = hadBefore ? "Remove Curvature Tag" : "Add Curvature Tag";
        HistoryCustomOp op{};
        op.approxBytes = 128u;
        op.undoFn = [s = &scene, g, hadBefore, beforeTags]() {
            if (EntityId e = s->findByGuid(g); e.isValid()) {
                s->removeCurvatureTag(e);
                if (hadBefore) {
                    for (const auto& t : beforeTags) s->addCurvatureTag(e, t);
                }
                s->markCadDirty();
            }
        };
        op.redoFn = [s = &scene, g, hadBefore, afterTags]() {
            if (EntityId e = s->findByGuid(g); e.isValid()) {
                s->removeCurvatureTag(e);
                if (!hadBefore) {
                    for (const auto& t : afterTags) s->addCurvatureTag(e, t);
                }
                s->markCadDirty();
            }
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
        editorUi.showToast(statusBanner);
    };

    auto performMorphAddTag = [&](bool recordUndo = true) {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        const u32 slot = scene.toDense(sel);
        const Guid128 g = scene.guids()[slot];
        const bool hadBefore = (scene.morphTag(sel) != nullptr);
        const MorphTag beforeMt = hadBefore ? *scene.morphTag(sel) : MorphTag{};
        auto& mt = scene.ensureMorphTag(sel);
        bool bound = false;
        bool isPoly = false;
        const EntityId spSrc = scene.resolveSplineSource(sel);
        if (const auto* sd = spSrc.isValid() ? scene.splineData(spSrc) : nullptr) {
            mt.isSplineDomain = true;
            mt.captureSplineRest(sd->cage);
            statusBanner = "MorphTag bound to Spline cage";
            bound = true;
        } else if (scene.meshIndices()[slot] < assets.canonical.size()) {
            mt.isSplineDomain = false;
            mt.capturePolygonRest(assets.canonical[scene.meshIndices()[slot]]);
            gpuMeshesDirty = true; // Ensures DXR BLAS is rebuilt with ALLOW_UPDATE for 0.096ms refit!
            statusBanner = "MorphTag bound to Polygon mesh";
            bound = true;
            isPoly = true;
        }
        if (bound && recordUndo) {
            const MorphTag afterMt = mt;
            HistoryEntry he{};
            he.label = "Add Morph Tag";
            HistoryCustomOp op{};
            op.approxBytes = afterMt.restCage.vertices.size() * 24u + afterMt.restPositions.size() * 12u + 256u;
            op.undoFn = [s = &scene, &gpuMeshesDirty, g, hadBefore, beforeMt, isPoly]() {
                if (EntityId e = s->findByGuid(g); e.isValid()) {
                    if (hadBefore) s->ensureMorphTag(e) = beforeMt;
                    else s->removeMorphTag(e);
                    s->markCadDirty();
                    if (isPoly) gpuMeshesDirty = true;
                }
            };
            op.redoFn = [s = &scene, &gpuMeshesDirty, g, afterMt, isPoly]() {
                if (EntityId e = s->findByGuid(g); e.isValid()) {
                    s->ensureMorphTag(e) = afterMt;
                    s->markCadDirty();
                    if (isPoly) gpuMeshesDirty = true;
                }
            };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
        }
    };

    auto performMorphCapturePose = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        const bool hadBefore = (scene.morphTag(sel) != nullptr);
        auto* mt = scene.morphTag(sel);
        if (!mt) { performMorphAddTag(false); mt = scene.morphTag(sel); }
        if (!mt) return;
        const MorphTag before = *mt;
        const std::string poseName = "Pose " + std::to_string(mt->poses.size() + 1u);
        bool captured = false;
        if (mt->isSplineDomain) {
            const EntityId spSrc = scene.resolveSplineSource(sel);
            if (const auto* sd = spSrc.isValid() ? scene.splineData(spSrc) : nullptr) {
                mt->addPoseFromSpline(sd->cage, poseName, MorphInterp::Linear);
                statusBanner = "Captured Spline Morph " + poseName;
                captured = true;
            }
        } else {
            const u32 mi = scene.meshIndices()[scene.toDense(sel)];
            if (mi < assets.canonical.size()) {
                mt->addPoseFromPolygon(assets.canonical[mi], poseName, MorphInterp::Linear);
                statusBanner = "Captured Mesh Morph " + poseName;
                captured = true;
            }
        }
        if (captured) {
            const MorphTag after = *mt;
            const Guid128 g = scene.guids()[scene.toDense(sel)];
            HistoryEntry he{}; he.label = "Capture Morph Pose";
            HistoryCustomOp op{}; op.approxBytes = after.poses.size() * 2048u + 256u;
            op.undoFn = [&scene, g, hadBefore, before]() {
                if (EntityId e = scene.findByGuid(g); e.isValid()) {
                    if (hadBefore) { if (auto* m = scene.morphTag(e)) *m = before; }
                    else { scene.removeMorphTag(e); }
                    scene.markCadDirty();
                }
            };
            op.redoFn = [&scene, g, after]() {
                if (EntityId e = scene.findByGuid(g); e.isValid()) {
                    scene.ensureMorphTag(e) = after;
                    scene.markCadDirty();
                }
            };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
        }
    };

    auto performMorphUpdateActivePose = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        auto* mt = scene.morphTag(sel);
        if (!mt || mt->poses.empty() || mt->activePoseIndex >= mt->poses.size()) return;
        const MorphTag before = *mt;
        bool updated = false;
        if (mt->isSplineDomain) {
            const EntityId spSrc = scene.resolveSplineSource(sel);
            if (const auto* sd = spSrc.isValid() ? scene.splineData(spSrc) : nullptr) {
                updated = mt->commitEditedPoseFromSpline(sd->cage);
            }
        } else {
            const u32 mi = scene.meshIndices()[scene.toDense(sel)];
            if (mi < assets.canonical.size()) {
                updated = mt->commitEditedPoseFromPolygon(assets.canonical[mi]);
            }
        }
        if (updated) {
            const MorphTag after = *mt;
            const Guid128 g = scene.guids()[scene.toDense(sel)];
            HistoryEntry he{}; he.label = "Update Morph Pose";
            HistoryCustomOp op{}; op.approxBytes = after.poses.size() * 2048u + 256u;
            op.undoFn = [&scene, g, before]() { if (EntityId e = scene.findByGuid(g); e.isValid()) if (auto* m = scene.morphTag(e)) { *m = before; scene.markCadDirty(); } };
            op.redoFn = [&scene, g, after]()  { if (EntityId e = scene.findByGuid(g); e.isValid()) if (auto* m = scene.morphTag(e)) { *m = after;  scene.markCadDirty(); } };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
            statusBanner = "Committed Morph pose '" + mt->poses[mt->activePoseIndex].name + "'";
            editorUi.showToast(statusBanner);
        }
    };

    auto resolveStockRelPath = [](const StockAssetParams& sap) -> std::string {
        if (sap.kind == "human") {
            const bool isWoman = (sap.preset == "woman" || sap.preset == "female");
            const std::string sex  = isWoman ? "female" : "male";
            const std::string pose = (sap.pose == "sit" || sap.pose == "sitting") ? "sitting"
                                   : ((sap.pose == "walk" || sap.pose == "walking") ? "walking" : "standing");
            return "models/human-" + sex + "-1-" + pose + ".hash";
        }
        return "models/car.hash";
    };

    auto findStockFile = [&](const std::string& rel) -> std::filesystem::path {
        const std::filesystem::path candidates[] = {
            std::filesystem::path(rel),
            exeDir / rel,
            exeDir / ".." / ".." / ".." / rel,
            embeddedAssetsDir.empty() ? std::filesystem::path{} : (embeddedAssetsDir / rel),
            std::filesystem::path("c:/Framge_gimini") / rel,
        };
        for (const auto& cand : candidates) {
            if (!cand.empty() && std::filesystem::exists(cand)) return cand;
        }
        return {};
    };

    auto spawnStockAsset = [&](const std::string& kind, const std::string& optPreset = "", const std::string& optPose = "", const std::string& optName = "") {
        StockAssetParams sap{};
        sap.kind = (kind == "human") ? "human" : "car";
        if (sap.kind == "human") {
            // Canonical HTML default: type='man', pose='stand' (models/human-male-1-standing.hash)
            sap.preset = (optPreset == "woman" || optPreset == "female") ? "woman" : "man";
            sap.pose   = (optPose == "sit" || optPose == "sitting") ? "sit"
                       : ((optPose == "walk" || optPose == "walking") ? "walk" : "stand");
        } else {
            sap.preset = optPreset.empty() ? "blue" : optPreset;
            sap.pose   = "stand";
        }
        const std::string rel = resolveStockRelPath(sap);
        const auto cand = findStockFile(rel);
        if (cand.empty()) { statusBanner = "Stock asset not found: " + rel; return; }

        // P1-12: Stage stock HASH import without intermediate Undo, then commit ONE unified HistoryEntry!
        std::unordered_set<u32> beforeIds;
        for (u32 i = 0; i < scene.count(); ++i) beforeIds.insert(scene.entityIds()[i].raw);
        if (!loadSceneFile(cand, true, false)) return;

        // Wrap newly imported root(s) under a single EntityKind::StockAsset parent so Car color & Human pose stay live!
        std::vector<EntityId> newRoots;
        for (u32 i = 0; i < scene.count(); ++i) {
            const EntityId eid = scene.entityIds()[i];
            if (!beforeIds.contains(eid.raw) && !scene.parentOf(eid).isValid()) {
                newRoots.push_back(eid);
            }
        }
        EntityCreateDesc sd{};
        sd.name             = !optName.empty() ? optName : ((sap.kind == "human") ? "Human" : "Car");
        sd.kind             = EntityKind::StockAsset;
        sd.stockAssetParams = sap;
        const EntityId rootId = scene.createEntity(sd);
        for (EntityId nr : newRoots) {
            scene.reparentEntity(nr, rootId, true, false);
        }
        if (sap.kind == "car" && sap.preset != "blue") {
            scene.applyStockCarColorPreset(rootId, sap.preset, false);
        }
        scene.evaluateHierarchy(jobs);
        scene.selectSingle(rootId);
        {
            HistoryEntry he{};
            he.label = "Add Stock " + sd.name;
            const auto tree = scene.subtreeOf(rootId);
            for (EntityId eid : tree) {
                if (scene.isAlive(eid)) {
                    he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
                }
            }
            if (!he.ops.empty()) scene.commitHistory(std::move(he));
        }
        statusBanner = "Added Stock " + sd.name;
        editorUi.scrollToSelected(scene);
    };

    auto reloadStockAsset = [&](EntityId stockId) {
        const auto* sap = scene.stockAssetParams(stockId);
        if (!sap) return;
        const StockAssetParams paramsCopy = *sap;
        StockAssetParams beforeParams = paramsCopy;
        const bool hasBeforeParams = editorUi.consumePendingStockBefore(beforeParams);
        const std::string rel = resolveStockRelPath(paramsCopy);
        const auto cand = findStockFile(rel);
        if (cand.empty()) { statusBanner = "Stock asset not found: " + rel; return; }

        // Remove old child hierarchy under stockId while preserving stockId's world transform & pivot!
        std::vector<EntitySnapshot> oldSnaps;
        const auto oldChildren = scene.childrenOf(stockId);
        for (EntityId ch : oldChildren) {
            const auto sub = scene.subtreeOf(ch);
            for (EntityId eid : sub) {
                if (scene.isAlive(eid)) oldSnaps.push_back(scene.snapshotEntity(eid));
            }
            for (auto it = sub.rbegin(); it != sub.rend(); ++it) scene.destroyEntity(*it);
        }
        std::unordered_set<u32> beforeIds;
        for (u32 i = 0; i < scene.count(); ++i) beforeIds.insert(scene.entityIds()[i].raw);
        if (!loadSceneFile(cand, true, false)) return;

        for (u32 i = 0; i < scene.count(); ++i) {
            const EntityId eid = scene.entityIds()[i];
            if (!beforeIds.contains(eid.raw) && !scene.parentOf(eid).isValid()) {
                scene.reparentEntity(eid, stockId, false, false);
            }
        }
        if (std::abs(paramsCopy.creaseAngleDeg - 44.0f) > 1e-4f) {
            for (EntityId subId : scene.subtreeOf(stockId)) {
                if (!scene.isAlive(subId)) continue;
                const u32 smi = scene.meshIndices()[scene.toDense(subId)];
                if (smi < assets.canonical.size()) {
                    assets.canonical[smi].creaseAngleDeg = paramsCopy.creaseAngleDeg;
                    mesh_edit::recomputeCreaseNormalsPreservingUvs(assets.canonical[smi]);
                    assets.rebuildMesh(smi);
                    gpuMeshesDirty = true;
                }
            }
        }
        scene.evaluateHierarchy(jobs);
        scene.selectSingle(stockId);
        {
            HistoryEntry he{};
            he.label = "Update Stock " + paramsCopy.kind;
            if (hasBeforeParams) {
                const Guid128 sg = scene.guids()[scene.toDense(stockId)];
                HistoryCustomOp pop{}; pop.approxBytes = 256u;
                pop.undoFn = [&scene, sg, beforeParams]() {
                    if (EntityId e = scene.findByGuid(sg); e.isValid()) scene.setStockAssetParams(e, beforeParams, false);
                };
                pop.redoFn = [&scene, sg, paramsCopy]() {
                    if (EntityId e = scene.findByGuid(sg); e.isValid()) scene.setStockAssetParams(e, paramsCopy, false);
                };
                he.ops.push_back(std::move(pop));
            }
            for (auto it = oldSnaps.rbegin(); it != oldSnaps.rend(); ++it) {
                he.ops.push_back(HistoryEntityDeleteOp{*it, {}});
            }
            const auto newChildren = scene.childrenOf(stockId);
            for (EntityId ch : newChildren) {
                const auto sub = scene.subtreeOf(ch);
                for (EntityId eid : sub) {
                    if (scene.isAlive(eid)) he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
                }
            }
            if (!he.ops.empty()) scene.commitHistory(std::move(he));
        }
        statusBanner = "Updated " + paramsCopy.kind + " (" + paramsCopy.preset + " / " + paramsCopy.pose + ")";
    };

    auto applyTextureFileToMaterial = [&](const std::filesystem::path& imgPath, u32 mapSlot, u32 requestedMatId, bool createIfDefault = true, bool assignSelectedOnSplit = true) -> u32 {
        if (mapSlot >= kMapSlotCount) mapSlot = kMapColor;
        std::ifstream f(imgPath, std::ios::binary | std::ios::ate);
        if (!f.is_open()) { statusBanner = "Failed to open texture image"; return kInvalidU32; }
        const std::streamsize sz = f.tellg();
        if (sz <= 0 || sz > 64 * 1024 * 1024) { statusBanner = "Invalid texture file size"; return kInvalidU32; }
        f.seekg(0, std::ios::beg);
        TextureAssetRecord rec{};
        rec.uid  = Guid128{};
        rec.path = imgPath.string();
        rec.encodedBytes.resize(static_cast<size_t>(sz));
        f.read(reinterpret_cast<char*>(rec.encodedBytes.data()), sz);

        // Detect RGBA alpha transparency on color maps & _orm/_arm packed textures!
        bool colorHasAlpha = false;
        if (mapSlot == kMapColor) {
            render::DecodedImageRgba8 img{};
            if (render::MaterialSystem::decodeImageBytes(rec.encodedBytes, img) && img.pixels.size() >= 4u) {
                const size_t pxCount = img.pixels.size() / 4u;
                const size_t step = std::max<size_t>(1u, pxCount / 16384u);
                for (size_t i = 0; i < pxCount; i += step) {
                    if (img.pixels[i * 4u + 3u] < 250u) { colorHasAlpha = true; break; }
                }
            }
        }
        std::string lowerStem = imgPath.stem().string();
        for (char& ch : lowerStem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const bool isOrmFile = (lowerStem.ends_with("_orm") || lowerStem.ends_with("-orm") ||
                                lowerStem.ends_with("_arm") || lowerStem.ends_with("-arm") ||
                                lowerStem.find("_orm_") != std::string::npos || lowerStem.find("_arm_") != std::string::npos);

        const u32 assetIdx = scene.deduplicateOrAddTextureAsset(std::move(rec));
        if (scene.materials().empty()) cmdBus.dispatch("material.create");

        const u32 startDepth = scene.undoDepth();
        u32 matId = std::min(requestedMatId, static_cast<u32>(scene.materials().size()) - 1u);
        const bool wasDefault = scene.isDefaultMaterial(matId);
        if (createIfDefault && wasDefault) {
            MaterialRecord cloned = scene.materials()[0];
            cloned.uid  = Guid128{};
            cloned.name = imgPath.stem().string();
            if (mapSlot == kMapColor) { cloned.h = 0.0; cloned.s = 0.0; cloned.l = 100.0; }
            matId = scene.addMaterialWithUndo(std::move(cloned));
            editorUi.setActiveMaterialIndex(matId);
            if (assignSelectedOnSplit) {
                const auto selEnts = scene.selectedEntities();
                if (!selEnts.empty()) scene.setEntityMaterialWithUndo(selEnts, matId);
            }
        }

        if (isOrmFile && (mapSlot == kMapRough || mapSlot == kMapMetal || mapSlot == kMapAo || mapSlot == kMapMetalRough)) {
            const MaterialRecord before = scene.materials()[matId];
            MaterialRecord after = before;
            const Guid128 aGuid = scene.textureAssets()[assetIdx].uid;
            bool hasUvForMat = false;
            for (u32 si = 0; si < scene.count() && !hasUvForMat; ++si) {
                const u32 mi = scene.meshIndices()[si];
                if (mi < assets.canonical.size() && assets.canonical[mi].hasAuthoredUv && !assets.canonical[mi].uvs.empty()) {
                    if (scene.effectiveMaterialId(scene.entityIds()[si]) == matId) hasUvForMat = true;
                }
            }
            if (hasUvForMat) { after.mapAssets[kMapAo] = assetIdx; after.mapGuids[kMapAo] = aGuid; after.aoChannel = 0u; }
            after.mapAssets[kMapRough]      = assetIdx; after.mapGuids[kMapRough] = aGuid; after.roughChannel = 1u;
            after.mapAssets[kMapMetal]      = assetIdx; after.mapGuids[kMapMetal] = aGuid; after.metalChannel = 2u;
            after.mapAssets[kMapMetalRough] = kInvalidU32; after.mapGuids[kMapMetalRough] = Guid128{};
            scene.updateMaterialWithUndo(matId, before, after);
        } else {
            scene.setMaterialMapAssetWithUndo(matId, mapSlot, assetIdx);
            if (mapSlot == kMapColor && colorHasAlpha && matId < scene.materials().size()) {
                const MaterialRecord before = scene.materials()[matId];
                MaterialRecord after = before;
                after.mapAssets[kMapOpacity] = assetIdx;
                after.mapGuids[kMapOpacity]  = scene.textureAssets()[assetIdx].uid;
                after.opacityChannel         = 3u;
                after.alphaMode              = 0u;
                scene.updateMaterialWithUndo(matId, before, after);
            }
        }
        scene.coalesceUndoEntriesSince(startDepth, "Assign Texture");
        materials.syncFromScene(scene, imgPath.parent_path());
        static const char* kSlotNames[8] = {"Color", "Opacity", "Emission", "MetalRough", "Rough", "Metal", "Normal", "AO"};
        statusBanner = std::string("Loaded ") + kSlotNames[mapSlot] + " map: " + imgPath.filename().string();
        return matId;
    };

    // Live non-destructive 3D Cubic UV Projection updater (GPU in-place, never moves 3D object, 1 atomic Undo!)
    auto applyUvProjectionLiveOrUndo = [&](EntityId ent, bool beforeHad, const Mat4d& beforeMat, bool afterHad, const Mat4d& afterMat, bool recordUndo) {
        if (!ent.isValid() || !scene.isAlive(ent)) return;
        const u32 sl = scene.toDense(ent);
        const u32 mi = scene.meshIndices()[sl];
        auto setProjNow = [&](EntityId targetE, bool had, const Mat4d& mat) {
            if (!targetE.isValid() || !scene.isAlive(targetE)) return;
            const u32 tsl = scene.toDense(targetE);
            const u32 tmi = scene.meshIndices()[tsl];
            if (tmi < assets.canonical.size()) {
                assets.canonical[tmi].hasCustomUvProjection = had;
                assets.canonical[tmi].uvProjectionMatrix    = mat;
                if (tmi < assets.meshlets.size()) {
                    assets.meshlets[tmi].hasCustomUvProjection = had;
                    assets.meshlets[tmi].uvProjectionMatrix    = mat;
                }
                renderer.updateMeshUvProjectionInPlace(tmi, had, mat);
            }
            if (const auto* sp = scene.splinePatchParams(targetE)) {
                SplinePatchParams next = *sp;
                next.hasCustomUvProjection = had;
                next.uvProjectionMatrix    = mat;
                scene.setSplinePatchParams(targetE, next, false);
            }
            pathTracer.resetAccumulation();
        };
        setProjNow(ent, afterHad, afterMat);
        if (recordUndo) {
            const Guid128 g = scene.guids()[sl];
            HistoryCustomOp cop{};
            cop.approxBytes = sizeof(Mat4d) * 2u + 64u;
            cop.undoFn = [&scene, &assets, &renderer, &pathTracer, g, beforeHad, beforeMat]() {
                if (EntityId e = scene.findByGuid(g); e.isValid() && scene.isAlive(e)) {
                    const u32 esl = scene.toDense(e);
                    const u32 emi = scene.meshIndices()[esl];
                    if (emi < assets.canonical.size()) {
                        assets.canonical[emi].hasCustomUvProjection = beforeHad;
                        assets.canonical[emi].uvProjectionMatrix    = beforeMat;
                        if (emi < assets.meshlets.size()) {
                            assets.meshlets[emi].hasCustomUvProjection = beforeHad;
                            assets.meshlets[emi].uvProjectionMatrix    = beforeMat;
                        }
                        renderer.updateMeshUvProjectionInPlace(emi, beforeHad, beforeMat);
                    }
                    if (const auto* sp = scene.splinePatchParams(e)) {
                        SplinePatchParams next = *sp;
                        next.hasCustomUvProjection = beforeHad;
                        next.uvProjectionMatrix    = beforeMat;
                        scene.setSplinePatchParams(e, next, false);
                    }
                    pathTracer.resetAccumulation();
                }
            };
            cop.redoFn = [&scene, &assets, &renderer, &pathTracer, g, afterHad, afterMat]() {
                if (EntityId e = scene.findByGuid(g); e.isValid() && scene.isAlive(e)) {
                    const u32 esl = scene.toDense(e);
                    const u32 emi = scene.meshIndices()[esl];
                    if (emi < assets.canonical.size()) {
                        assets.canonical[emi].hasCustomUvProjection = afterHad;
                        assets.canonical[emi].uvProjectionMatrix    = afterMat;
                        if (emi < assets.meshlets.size()) {
                            assets.meshlets[emi].hasCustomUvProjection = afterHad;
                            assets.meshlets[emi].uvProjectionMatrix    = afterMat;
                        }
                        renderer.updateMeshUvProjectionInPlace(emi, afterHad, afterMat);
                    }
                    if (const auto* sp = scene.splinePatchParams(e)) {
                        SplinePatchParams next = *sp;
                        next.hasCustomUvProjection = afterHad;
                        next.uvProjectionMatrix    = afterMat;
                        scene.setSplinePatchParams(e, next, false);
                    }
                    pathTracer.resetAccumulation();
                }
            };
            scene.commitHistory(HistoryEntry{"Edit UV Projection", {std::move(cop)}});
        }
        (void)mi;
    };
    bool uvProjDragBeforeHad = false;

    auto loadMaterialTexture = [&](u32 mapSlot) {
        std::filesystem::path imgPath;
        if (!gpu::Win32Window::showOpenTextureDialog(mainWin.hwnd(), imgPath)) return;
        applyTextureFileToMaterial(imgPath, mapSlot, editorUi.activeMaterialIndex(), true);
    };

    auto saveIncrementalHash = [&]() {
        std::filesystem::path base = currentFilePath;
        if (base.empty() || lowerExtension(base) != ".hash") {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene_001.hash" : (currentFilePath.stem().wstring() + L"_001.hash");
            if (!gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) return;
            exportSceneFile(chosen);
            return;
        }
        std::string stem = base.stem().string();
        u32 num = 1;
        size_t cut = stem.size();
        while (cut > 0 && std::isdigit(static_cast<unsigned char>(stem[cut - 1]))) --cut;
        if (cut < stem.size()) {
            num = static_cast<u32>(std::strtoul(stem.substr(cut).c_str(), nullptr, 10)) + 1u;
            if (cut > 0 && stem[cut - 1] == '_') --cut;
            stem.resize(cut);
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "_%03u", num);
        std::filesystem::path nextPath = base.parent_path() / (stem + buf + ".hash");
        while (std::filesystem::exists(nextPath) && num < 9999u) {
            ++num;
            std::snprintf(buf, sizeof(buf), "_%03u", num);
            nextPath = base.parent_path() / (stem + buf + ".hash");
        }
        if (exportSceneFile(nextPath)) {
            editorUi.showToast("Saved " + nextPath.filename().string());
        }
    };

    auto syncViewportFromCameraEntity = [&](EntityId camId, ViewportCamera& dstCam) -> bool {
        if (!camId.isValid() || !scene.isAlive(camId)) return false;
        const u32 s = scene.toDense(camId);
        if (scene.kinds()[s] != EntityKind::Camera) return false;
        const Mat4d& w = scene.worldTransforms()[s];
        const Vec3d pos = w.translationVec();
        // Canonical Web Camera axes (index.html cameraPlacement/syncCameraView, BUG-P039 & BUG-D007):
        // col0 (+X) = forward, col1 (+Y) = up, col2 (+Z) = -screenRight (det = +1 proper rigid frame)
        Vec3d fwd = normalize(Vec3d{w.m[0], w.m[1], w.m[2]});
        if (length(fwd) < 1e-6) fwd = {0.0, 0.0, -1.0};
        Vec3d camUp = normalize(Vec3d{w.m[4], w.m[5], w.m[6]});
        if (length(camUp) < 1e-6) camUp = {0.0, 1.0, 0.0};
        auto itDist = cameraPivotDistMap.find(camId.raw);
        const f64 dist = (itDist != cameraPivotDistMap.end() && itDist->second > 0.05)
                             ? itDist->second
                             : std::clamp(length(pos), 0.1, 10000.0);
        const Vec3d tgt = pos + fwd * dist;
        const Vec3d toEye = pos - tgt;
        const f64 horiz = std::sqrt(toEye.x * toEye.x + toEye.z * toEye.z);
        const f64 pitch = std::atan2(toEye.y, horiz);
        // Pole-safe yaw & roll extraction: when looking straight up/down, derive yaw from authored camUp hemisphere.
        f64 yaw = 0.0;
        if (horiz > 1e-5) {
            yaw = std::atan2(toEye.x, toEye.z);
        } else {
            const f64 sign = (toEye.y >= 0.0) ? -1.0 : 1.0;
            yaw = std::atan2(sign * camUp.x, sign * camUp.z);
        }
        // Compute exact camera roll angle relative to Frame Perspective's Z-reflected basis (right = -cross(fwd, +Y), up = cross(fwd, right))
        Vec3d baseRight = -cross(fwd, Vec3d{0.0, 1.0, 0.0});
        f64 roll = 0.0;
        if (length(baseRight) > 1e-5) {
            baseRight = normalize(baseRight);
            const Vec3d baseUp = cross(fwd, baseRight);
            roll = std::atan2(dot(camUp, -baseRight), dot(camUp, baseUp));
        }
        dstCam.setViewKind(ViewKind::Perspective);
        if (const auto* cp = scene.cameraParams(camId)) dstCam.setFovDeg(static_cast<f32>(cp->fovDeg));
        dstCam.setTargetAndAngles(tgt, yaw, pitch, dist);
        dstCam.setRollRad(roll);
        lookThroughSyncedTransRev = scene.transformRevision();
        lookThroughSyncedWorld    = w;
        lookThroughSyncedValid    = true;
        return true;
    };

    auto syncEnabledCameraOnDocumentLoad = [&]() {
        const EntityId enabledCam = scene.firstEnabledCamera();
        if (enabledCam.isValid()) {
            activeCameraEntity = enabledCam;
            lookThroughCamera  = true;
            syncViewportFromCameraEntity(enabledCam, panes[0].cam);
        } else {
            activeCameraEntity = EntityId::invalid();
            lookThroughCamera  = false;
        }
    };
    u64 lastCameraSyncDocGen = scene.documentGeneration();
    bool lastActiveCamLiveRt = false;
    EntityId lastActiveCamRtEnt = EntityId::invalid();

    auto promoteSolidToRender = [](render::ShadingMode m) -> render::ShadingMode {
        if (m == render::ShadingMode::Solid)         return render::ShadingMode::Render;
        if (m == render::ShadingMode::SolidWire)     return render::ShadingMode::RenderWire;
        if (m == render::ShadingMode::SolidIsoparms) return render::ShadingMode::RenderIsoparms;
        return m;
    };
    auto demoteRenderToSolid = [](render::ShadingMode m) -> render::ShadingMode {
        if (m == render::ShadingMode::Render)         return render::ShadingMode::Solid;
        if (m == render::ShadingMode::RenderWire)     return render::ShadingMode::SolidWire;
        if (m == render::ShadingMode::RenderIsoparms) return render::ShadingMode::SolidIsoparms;
        return m;
    };
    auto syncActiveCameraContinuously = [&]() {
        const EntityId enabledCam = scene.firstEnabledCamera();
        if (enabledCam != activeCameraEntity) {
            activeCameraEntity = enabledCam;
            lookThroughCamera  = enabledCam.isValid();
            if (enabledCam.isValid()) {
                syncViewportFromCameraEntity(enabledCam, panes[0].cam);
            } else {
                panes[0].cam.setRollRad(0.0);
            }
        }
        const CameraParams* cp = (enabledCam.isValid() && scene.isAlive(enabledCam)) ? scene.cameraParams(enabledCam) : nullptr;
        const bool wantLiveRt = (cp != nullptr && cp->usePathTracer && cp->realtime && pathTracer.isSupported());
        if (enabledCam == lastActiveCamRtEnt && wantLiveRt != lastActiveCamLiveRt) {
            panes[0].shadingMode = wantLiveRt ? promoteSolidToRender(panes[0].shadingMode)
                                              : demoteRenderToSolid(panes[0].shadingMode);
        }
        lastActiveCamRtEnt  = enabledCam;
        lastActiveCamLiveRt = wantLiveRt;
    };

    // P1-19: Sync renderer environment dome from authoritative CameraParams (honoring Undo/Redo, Load & New!)
    auto syncEnvironmentFromActiveCamera = [&]() {
        EntityId envCam = EntityId::invalid();
        if (lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity) &&
            scene.kinds()[scene.toDense(activeCameraEntity)] == EntityKind::Camera) {
            envCam = activeCameraEntity;
        } else if (const EntityId sel = scene.selectedEntity();
                   sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Camera) {
            envCam = sel;
        } else if (activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity) &&
                   scene.kinds()[scene.toDense(activeCameraEntity)] == EntityKind::Camera) {
            envCam = activeCameraEntity;
        } else {
            envCam = scene.firstEnabledCamera();
        }
        if (!envCam.isValid()) return;
        const auto* cp = scene.cameraParams(envCam);
        if (!cp) return;
        if (envCam == lastSyncedEnvCam && cp->environment == lastSyncedEnvModeStr && cp->envImagePath == lastSyncedEnvPath) {
            return;
        }
        lastSyncedEnvCam     = envCam;
        lastSyncedEnvModeStr = cp->environment;
        lastSyncedEnvPath    = cp->envImagePath;
        if (cp->environment == "off") {
            materials.setEnvironmentMode(1u);
        } else if (cp->environment == "image" && !cp->envImagePath.empty()) {
            const std::filesystem::path key = pathFromUtf8(cp->envImagePath);
            if (materials.envImagePath() != key) {
                bool loadedEmbedded = false;
                if (auto g = Guid128::fromHex(cp->envImagePath)) {
                    const u32 ai = scene.findTextureAssetByGuid(*g);
                    if (ai < scene.textureAssets().size() && !scene.textureAssets()[ai].encodedBytes.empty()) {
                        loadedEmbedded = materials.loadEnvironmentImageFromMemory(scene.textureAssets()[ai].encodedBytes, key);
                    }
                }
                if (!loadedEmbedded) {
                    std::filesystem::path envDiskPath = key;
                    std::error_code eec;
                    if (envDiskPath.is_relative()) {
                        const std::filesystem::path envBase = exePlayerMode
                            ? exePlayerFilesRoot
                            : (currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path());
                        if (!envBase.empty() && std::filesystem::is_regular_file(envBase / envDiskPath, eec) && !eec) {
                            envDiskPath = envBase / envDiskPath;
                        } else if (!embeddedAssetsDir.empty() &&
                                   std::filesystem::is_regular_file(embeddedAssetsDir / envDiskPath, eec) && !eec) {
                            envDiskPath = embeddedAssetsDir / envDiskPath;
                        }
                    }
                    materials.loadEnvironmentImage(envDiskPath);
                }
            }
            materials.setEnvironmentMode(2u);
        } else {
            materials.setEnvironmentMode(0u);
        }
        pathTracer.resetAccumulation();
    };

    auto syncCameraEntityFromViewport = [&](EntityId camId, const ViewportCamera& srcCam, bool commitUndo, const Mat4d* beforeLocalOpt = nullptr) {
        if (!camId.isValid() || !scene.isAlive(camId)) return;
        const u32 s = scene.toDense(camId);
        if (scene.kinds()[s] != EntityKind::Camera) return;
        const Vec3f rF = srcCam.right();
        const Vec3f uF = srcCam.up();
        const Vec3f fF = srcCam.forward();
        const Vec3d pos = srcCam.positionWorld();
        Mat4d camW = Mat4d::identity();
        // Canonical Web Camera axes: col0 = +forward, col1 = +up, col2 = -right (det = +1)
        camW.m[0] = fF.x;  camW.m[1] = fF.y;  camW.m[2] = fF.z;  camW.m[3] = 0.0;
        camW.m[4] = uF.x;  camW.m[5] = uF.y;  camW.m[6] = uF.z;  camW.m[7] = 0.0;
        camW.m[8] = -rF.x; camW.m[9] = -rF.y; camW.m[10] = -rF.z; camW.m[11] = 0.0;
        camW.m[12] = pos.x; camW.m[13] = pos.y; camW.m[14] = pos.z; camW.m[15] = 1.0;

        Mat4d newLocal = camW;
        const u32 pSlot = scene.parentSlots()[s];
        if (pSlot != kInvalidU32) {
            newLocal = Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[pSlot]), camW);
        }
        const Mat4d prevLocal = beforeLocalOpt ? *beforeLocalOpt : scene.localTransforms()[s];
        cameraPivotDistMap[camId.raw] = std::max(srcCam.distance(), 0.05);
        scene.setLocalTransform(camId, newLocal);
        if (commitUndo) {
            f64 maxDiff = 0.0;
            for (int k = 0; k < 16; ++k) maxDiff = std::max(maxDiff, std::abs(newLocal.m[k] - prevLocal.m[k]));
            if (maxDiff > 1e-7) {
                TransformDeltaEntry entry{};
                TransformDeltaEntry::Item item{};
                item.id          = camId;
                item.guid        = scene.guids()[s];
                item.beforeLocal = prevLocal;
                item.afterLocal  = newLocal;
                item.beforePivot = scene.localPivots()[s];
                item.afterPivot  = scene.localPivots()[s];
                entry.items.push_back(item);
                scene.commitTransformDelta(std::move(entry));
            }
        }
        lookThroughSyncedTransRev = scene.transformRevision();
        lookThroughSyncedWorld    = camW;
        lookThroughSyncedValid    = true;
    };

    // Uncompressed 24-bit BGR RIFF AVI 1.0 writer (zero external deps, plays natively on Windows / VLC / FFmpeg)
    auto writeUncompressedAvi24 = [](const std::filesystem::path& path,
                                     u32 w,
                                     u32 h,
                                     u32 fps,
                                     const std::vector<std::vector<u8>>& rgbaFrames) -> bool {
        if (w == 0 || h == 0 || rgbaFrames.empty()) return false;
        const u32 stride = ((w * 3u) + 3u) & ~3u;
        const u32 frameBytes = stride * h;
        const u32 numFrames  = static_cast<u32>(rgbaFrames.size());
        const u32 safeFps    = std::clamp(fps, 1u, 240u);
        const u32 usPerFrame = 1000000u / safeFps;

        std::ofstream f(path, std::ios::binary);
        if (!f) return false;
        auto writeU32 = [&](u32 v) { f.write(reinterpret_cast<const char*>(&v), 4); };
        auto writeU16 = [&](u16 v) { f.write(reinterpret_cast<const char*>(&v), 2); };
        auto write4cc = [&](const char s[4]) { f.write(s, 4); };

        const u32 avihSize = 56u;
        const u32 strhSize = 56u;
        const u32 strfSize = 40u;
        const u32 strlSize = 4u + (8u + strhSize) + (8u + strfSize);
        const u32 hdrlSize = 4u + (8u + avihSize) + (8u + strlSize);
        const u32 moviSize = 4u + numFrames * (8u + frameBytes);
        const u32 idx1Size = numFrames * 16u;
        const u32 riffSize = 4u + (8u + hdrlSize) + (8u + moviSize) + (8u + idx1Size);

        write4cc("RIFF"); writeU32(riffSize); write4cc("AVI ");
        write4cc("LIST"); writeU32(hdrlSize); write4cc("hdrl");

        // avih (MainAVIHeader, 56 bytes)
        write4cc("avih"); writeU32(avihSize);
        writeU32(usPerFrame);
        writeU32(frameBytes * safeFps);
        writeU32(0u);
        writeU32(0x10u); // AVIF_HASINDEX
        writeU32(numFrames);
        writeU32(0u);
        writeU32(1u); // 1 video stream
        writeU32(frameBytes);
        writeU32(w);
        writeU32(h);
        writeU32(0u); writeU32(0u); writeU32(0u); writeU32(0u);

        // strl
        write4cc("LIST"); writeU32(strlSize); write4cc("strl");
        // strh (AVIStreamHeader, 56 bytes)
        write4cc("strh"); writeU32(strhSize);
        write4cc("vids"); write4cc("DIB ");
        writeU32(0u); // flags
        writeU16(0u); writeU16(0u); // priority, language
        writeU32(0u); // initialFrames
        writeU32(1u); writeU32(safeFps); // scale, rate
        writeU32(0u); // start
        writeU32(numFrames); // length
        writeU32(frameBytes); // suggestedBufferSize
        writeU32(0xFFFFFFFFu); // quality
        writeU32(0u); // sampleSize
        writeU16(0u); writeU16(0u); writeU16(static_cast<u16>(w)); writeU16(static_cast<u16>(h));

        // strf (BITMAPINFOHEADER, 40 bytes)
        write4cc("strf"); writeU32(strfSize);
        writeU32(40u);
        writeU32(w);
        writeU32(h); // bottom-up DIB
        writeU16(1u); // planes
        writeU16(24u); // 24-bit BGR
        writeU32(0u); // BI_RGB
        writeU32(frameBytes);
        writeU32(0u); writeU32(0u); writeU32(0u); writeU32(0u);

        // movi
        write4cc("LIST"); writeU32(moviSize); write4cc("movi");
        std::vector<u8> rowBgr(stride, 0u);
        for (const auto& rgba : rgbaFrames) {
            write4cc("00db");
            writeU32(frameBytes);
            for (u32 y = 0; y < h; ++y) {
                const u32 srcY = h - 1u - y; // Bottom-up DIB
                const u8* srcRow = rgba.data() + static_cast<size_t>(srcY) * w * 4u;
                for (u32 x = 0; x < w; ++x) {
                    rowBgr[x * 3u + 0u] = srcRow[x * 4u + 2u];
                    rowBgr[x * 3u + 1u] = srcRow[x * 4u + 1u];
                    rowBgr[x * 3u + 2u] = srcRow[x * 4u + 0u];
                }
                f.write(reinterpret_cast<const char*>(rowBgr.data()), stride);
            }
        }

        // idx1
        write4cc("idx1"); writeU32(idx1Size);
        u32 offset = 4u;
        for (u32 i = 0; i < numFrames; ++i) {
            write4cc("00db");
            writeU32(0x10u); // AVIIF_KEYFRAME
            writeU32(offset);
            writeU32(frameBytes);
            offset += 8u + frameBytes;
        }
        return f.good();
    };

    // Multi-frame full-sample Camera offline renderer (isolated viewport ID, unbounded samples, live cancel + 2x SSAA Viewport mode!)
    bool exportCancelRequested = false;
    u8   activeExportKind      = 0u;
    u32  activeExportPct       = 0u;

    auto pumpExportCancelEvents = [&]() -> bool {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { exportCancelRequested = true; PostQuitMessage(static_cast<int>(msg.wParam)); break; }
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) exportCancelRequested = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return !exportCancelRequested;
    };

    auto renderCameraFrameSync = [&](EntityId camEnt,
                                     u32 rw,
                                     u32 rh,
                                     const CameraParams& cp,
                                     u32 instCount,
                                     render::PathTracerDenoiser denoiserPref,
                                     gpu::DlssQuality dlssQualPref,
                                     std::vector<u8>& outRgba,
                                     const std::function<void(u32, u32)>& progressFn = {}) -> bool {
        if (!camEnt.isValid() || !scene.isAlive(camEnt) || rw < 8u || rh < 8u) return false;
        ViewportCamera renderCam{};
        if (!syncViewportFromCameraEntity(camEnt, renderCam)) return false;
        renderCam.updateMatrices(static_cast<f32>(rw) / static_cast<f32>(rh), scene.gpuOrigin());
        dx12.waitIdle();

        constexpr u32 kOfflinePtViewportId = 0x70000000u;
        const bool doDxr = cp.usePathTracer && pathTracer.isSupported() && instCount > 0u;
        // Viewport renderer uses 2x SSAA downsample when within 4K scratch budget (matching HTML OP-14.05!).
        const u32 ssaaScale = (!doDxr && rw <= 4096u && rh <= 4096u) ? 2u : 1u;
        const u32 targetW   = rw * ssaaScale;
        const u32 targetH   = rh * ssaaScale;

        render::ViewportTargets offTargets;
        offTargets.resize(dx12, targetW, targetH);

        const u32 targetSamples = std::max<u32>(cp.samples, 1u);
        const u32 batchSpp = doDxr ? std::min<u32>(targetSamples, 8u) : 1u;
        const u32 batches  = doDxr ? ((targetSamples + batchSpp - 1u) / batchSpp) : 1u;
        if (doDxr) {
            if (dxrBlasDirty) syncDxrBlas();
            pathTracer.freeViewport(kOfflinePtViewportId);
        }

        bool cancelled = false;
        u32 doneSpp = 0u;
        for (u32 b = 0; b < batches; ++b) {
            if (!pumpExportCancelEvents()) { cancelled = true; break; }
            const u32 remaining = targetSamples - doneSpp;
            const u32 curSpp = std::min(batchSpp, remaining);
            auto* rcmd = dx12.beginFrameCommands(0u);
            renderer.renderViewport(rcmd, 0u, offTargets, nullptr, renderCam, scene.gpuOrigin(),
                                    instCount,
                                    doDxr ? render::ShadingMode::Render : render::ShadingMode::Solid,
                                    true, targetW / 2, targetH / 2, static_cast<f32>(Clock::nowSeconds()),
                                    false, &materials, doDxr, false);
            if (doDxr) {
                render::PathTracerSettings ptCfg{};
                ptCfg.denoiser        = (targetSamples > 16u) ? render::PathTracerDenoiser::Progressive : denoiserPref;
                ptCfg.dlssQuality     = dlssQualPref;
                ptCfg.sppPerFrame     = curSpp;
                ptCfg.maxAccumSamples = targetSamples;
                ptCfg.maxBounces      = 6u;
                ptCfg.enableGround    = false;
                ptCfg.showGrid        = false;
                ptCfg.enableAtrous    = (targetSamples <= 16u);
                ptCfg.envRevision     = materials.envRevision();
                if (!pathTracer.render(rcmd, 0u, offTargets, renderer, scene, renderCam, ptCfg, kOfflinePtViewportId)) {
                    const float clearBg[4] = {30.0f / 255.0f, 30.0f / 255.0f, 30.0f / 255.0f, 1.0f};
                    rcmd->ClearRenderTargetView(dx12.rtvHeap().cpu(offTargets.colorTex.rtvIndex), clearBg, 0, nullptr);
                }
            }
            dx12.submitFrameCommands(0u);
            dx12.waitIdle();
            doneSpp += curSpp;
            if (progressFn) progressFn(doneSpp, targetSamples);
        }
        if (doDxr) pathTracer.freeViewport(kOfflinePtViewportId);
        if (cancelled) {
            offTargets.destroy(dx12);
            return false;
        }
        std::vector<u8> rawRgba = renderer.readbackColorRgbaSync(offTargets);
        offTargets.destroy(dx12);
        if (rawRgba.size() < static_cast<size_t>(targetW) * targetH * 4u) return false;
        if (ssaaScale == 2u) {
            outRgba.resize(static_cast<size_t>(rw) * rh * 4u);
            for (u32 y = 0; y < rh; ++y) {
                for (u32 x = 0; x < rw; ++x) {
                    u32 acc[4] = {0, 0, 0, 0};
                    for (u32 dy = 0; dy < 2u; ++dy) {
                        for (u32 dx = 0; dx < 2u; ++dx) {
                            const size_t si = (static_cast<size_t>(y * 2u + dy) * targetW + (x * 2u + dx)) * 4u;
                            acc[0] += rawRgba[si + 0]; acc[1] += rawRgba[si + 1];
                            acc[2] += rawRgba[si + 2]; acc[3] += rawRgba[si + 3];
                        }
                    }
                    const size_t di = (static_cast<size_t>(y) * rw + x) * 4u;
                    outRgba[di + 0] = static_cast<u8>((acc[0] + 2u) >> 2u);
                    outRgba[di + 1] = static_cast<u8>((acc[1] + 2u) >> 2u);
                    outRgba[di + 2] = static_cast<u8>((acc[2] + 2u) >> 2u);
                    outRgba[di + 3] = static_cast<u8>((acc[3] + 2u) >> 2u);
                }
            }
        } else {
            outRgba = std::move(rawRgba);
        }
        return outRgba.size() >= static_cast<size_t>(rw) * rh * 4u;
    };

    auto cycleSurfaceMode = [](render::ShadingMode m) -> render::ShadingMode {
        const bool isIso  = (m == render::ShadingMode::SolidIsoparms || m == render::ShadingMode::IsoparmsOnly || m == render::ShadingMode::RenderIsoparms);
        const bool isWire = (m == render::ShadingMode::SolidWire || m == render::ShadingMode::Wireframe || m == render::ShadingMode::RenderWire);
        if (render::isRenderShadingMode(m)) {
            return isIso ? render::ShadingMode::IsoparmsOnly : (isWire ? render::ShadingMode::Wireframe : render::ShadingMode::Off);
        }
        if (m == render::ShadingMode::Wireframe || m == render::ShadingMode::IsoparmsOnly || m == render::ShadingMode::Off) {
            return isIso ? render::ShadingMode::SolidIsoparms : (isWire ? render::ShadingMode::SolidWire : render::ShadingMode::Solid);
        }
        return isIso ? render::ShadingMode::RenderIsoparms : (isWire ? render::ShadingMode::RenderWire : render::ShadingMode::Render);
    };

    auto cycleLinesMode = [](render::ShadingMode m) -> render::ShadingMode {
        const bool isRnd = render::isRenderShadingMode(m);
        const bool isOff = (m == render::ShadingMode::Wireframe || m == render::ShadingMode::IsoparmsOnly || m == render::ShadingMode::Off);
        const bool isIso = (m == render::ShadingMode::SolidIsoparms || m == render::ShadingMode::IsoparmsOnly || m == render::ShadingMode::RenderIsoparms);
        const bool isWir = (m == render::ShadingMode::SolidWire || m == render::ShadingMode::Wireframe || m == render::ShadingMode::RenderWire);
        // Cycle: Isoparms -> Wire -> Off -> Isoparms
        if (isIso) return isRnd ? render::ShadingMode::RenderWire : (isOff ? render::ShadingMode::Wireframe : render::ShadingMode::SolidWire);
        if (isWir) return isRnd ? render::ShadingMode::Render     : (isOff ? render::ShadingMode::Off       : render::ShadingMode::Solid);
        return isRnd ? render::ShadingMode::RenderIsoparms : (isOff ? render::ShadingMode::IsoparmsOnly : render::ShadingMode::SolidIsoparms);
    };

    // Register host commands on CommandBus (accessible to UI, hotkeys, plugins & AI!)
    cmdBus.registerCommand({"file.new", "Clear scene and start a new document", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { clearToNewScene(); return {true, statusBanner}; });
    cmdBus.registerCommand({"file.open", "Open .hash, .glb, .obj or .stl scene", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {loadSceneFile(std::filesystem::path(p), false), statusBanner};
        });
    cmdBus.registerCommand({"file.openHash", "Open a Frame binary .hash scene", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {loadSceneFile(std::filesystem::path(p), false), statusBanner};
        });
    cmdBus.registerCommand({"file.merge", "Merge .hash, .glb, .obj or .stl into current scene", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {loadSceneFile(std::filesystem::path(p), true), statusBanner};
        });
    cmdBus.registerCommand({"file.saveHash", "Save current scene to binary .hash", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {exportSceneFile(std::filesystem::path(p)), statusBanner};
        });
    cmdBus.registerCommand({"file.export", "Export scene to .hash, .glb, .obj, .stl or .png", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {exportSceneFile(std::filesystem::path(p)), statusBanner};
        });
    cmdBus.registerCommand({"scene.createPrimitive", "Create an authored primitive or SplinePatch", {{"kind", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            spawnPrimitive(*editor::CommandBus::getArg<std::string>(args, "kind"));
            return {true, statusBanner, scene.selectedEntity()};
        });
    cmdBus.registerCommand({"view.frameSelection", "Frame active viewport camera around selection or scene", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            frameSelectionOrScene(scene, panes[activePaneIdx].cam);
            return {true, "Camera framed"};
        });
    cmdBus.registerCommand({"view.setQuad", "Enable or disable 4-pane Quad-View", {{"enabled", editor::ArgType::Bool, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            quadView = *editor::CommandBus::getArg<bool>(args, "enabled");
            return {true, quadView ? "Quad-View enabled" : "Single-View enabled"};
        });
    cmdBus.registerCommand({"modeling.extrude", "Extrude selected polygon faces or edges", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performComponentExtrude(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.connect", "Connect selected meshes or bake selected generator", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performConnectOrMakeEditable(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.retopologize", "Curvature-guided QEM retopology on selected mesh (1 Undo)", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshRetopo(false); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.isotropicRemesh", "Isotropic BVH-reprojected remeshing on selected mesh (1 Undo)", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshRetopo(true); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.subdivide", "Loop 1-to-4 subdivision on selected mesh (1 Undo)", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshSubdivide(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.smooth", "Volume-preserving Taubin smooth on selected mesh (1 Undo)", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshTaubinSmooth(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.slicePlane", "Plane slice with watertight cross-section cap on selected mesh (1 Undo)", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshSlicePlane(); return {true, statusBanner}; });
    cmdBus.registerCommand({"uv.unwrapSmart", "Angle-based Smart UV Unwrap & shelf packing into [0,1]^2 (1 Undo)", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performUvProjection(uv_tools::UvProjectionKind::SmartUnwrap); return {true, statusBanner}; });
    cmdBus.registerCommand({"uv.project", "Apply UV projection (0=Smart,1=Box,5=Planar,6=Cyl,7=Sph) in 1 Undo",
                            {{"kind", editor::ArgType::UInt32, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const u32 k = std::min(*editor::CommandBus::getArg<u32>(args, "kind"), 7u);
            performUvProjection(static_cast<uv_tools::UvProjectionKind>(k));
            return {true, statusBanner};
        });
    cmdBus.registerCommand({"modeling.closeHole", "Close boundary hole containing selected edge", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshCloseHole(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.bridge", "Bridge two selected boundary edges with a quad", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshBridge(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.selectLoop", "Select continuous edge loop from selected edge", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshSelectLoop(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.selectIsland", "Select edge-connected polygon island", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshSelectIsland(); return {true, statusBanner}; });
    cmdBus.registerCommand({"modeling.paintFaces", "Assign active material to selected polygon faces via K.faces", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMeshAssignFaceMaterial(); return {true, statusBanner}; });
    cmdBus.registerCommand({"spline.outlineSelected", "Offset selected spline segments with optional connecting ring", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performSplineOutline(); return {true, statusBanner}; });
    cmdBus.registerCommand({"spline.bevel", "Bevel selected spline corners into smooth Bezier fillets", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performSplineBevel(); return {true, statusBanner}; });
    cmdBus.registerCommand({"spline.toggleBorder", "Toggle SplinePatch border constraint on selected spline segments", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performSplineToggleBorder(); return {true, statusBanner}; });
    cmdBus.registerCommand({"spline.equalHandles", "Equalize opposite Bezier handle directions and lengths", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performSplineHandlesMode(true); return {true, statusBanner}; });
    cmdBus.registerCommand({"spline.hardHandles", "Convert selected spline vertices to hard corners", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performSplineHandlesMode(false); return {true, statusBanner}; });
    cmdBus.registerCommand({"morph.addTag", "Attach MorphTag and capture rest pose on selected mesh or spline", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMorphAddTag(); return {true, statusBanner}; });
    cmdBus.registerCommand({"morph.capturePose", "Capture current deformed geometry as a new MorphTag pose", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { performMorphCapturePose(); return {true, statusBanner}; });
    cmdBus.registerCommand({"stock.create", "Load stock library asset (car/human) into scene",
        {{"type", editor::ArgType::String, false}, {"kind", editor::ArgType::String, false},
         {"name", editor::ArgType::String, false}, {"preset", editor::ArgType::String, false},
         {"pose", editor::ArgType::String, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            std::string k;
            if (const auto* t = editor::CommandBus::getArg<std::string>(args, "type"); t && !t->empty()) k = *t;
            else if (const auto* ka = editor::CommandBus::getArg<std::string>(args, "kind"); ka && !ka->empty()) k = *ka;
            if (k != "car" && k != "human") return {false, "Unknown stock asset type (expected car|human): " + k};
            const std::string pr = editor::CommandBus::getArg<std::string>(args, "preset") ? *editor::CommandBus::getArg<std::string>(args, "preset") : "";
            const std::string po = editor::CommandBus::getArg<std::string>(args, "pose") ? *editor::CommandBus::getArg<std::string>(args, "pose") : "";
            const std::string nm = editor::CommandBus::getArg<std::string>(args, "name") ? *editor::CommandBus::getArg<std::string>(args, "name") : "";
            spawnStockAsset(k, pr, po, nm);
            return {scene.selectedEntity().isValid(), statusBanner, scene.selectedEntity()};
        });
    cmdBus.registerCommand({"io.export", "Export scene to any supported format (.hash/.stl/.obj/.glb/.gltf/.ply/.vtk/.3mf/.step/.svg/.dxf/.html/.exe)",
        {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const std::filesystem::path p = pathFromUtf8(*editor::CommandBus::getArg<std::string>(args, "path"));
            const bool ok = exportSceneFile(p);
            return {ok, statusBanner};
        });
    cmdBus.registerCommand({"io.import", "Open or merge any supported 3D/CAD/vector file into scene",
        {{"path", editor::ArgType::String, true}, {"merge", editor::ArgType::Bool, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const std::filesystem::path p = pathFromUtf8(*editor::CommandBus::getArg<std::string>(args, "path"));
            const bool m = editor::CommandBus::getArg<bool>(args, "merge") ? *editor::CommandBus::getArg<bool>(args, "merge") : false;
            const bool ok = loadSceneFile(p, m);
            return {ok, statusBanner};
        });
    // Live GUI/DX12 host overrides for canonical web window.frameAI tools (exact Web canonical schemas!)
    cmdBus.registerCommand({"scene.new", "Clear scene to an empty document", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult { clearToNewScene(); return {true, statusBanner}; });
    cmdBus.registerCommand({"scene.open", "Open scene file, URL, or base64 payload",
        {{"path", editor::ArgType::String, false}, {"url", editor::ArgType::String, false},
         {"base64", editor::ArgType::String, false}, {"name", editor::ArgType::String, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            std::string p;
            if (const auto* pa = editor::CommandBus::getArg<std::string>(args, "path"); pa && !pa->empty()) p = *pa;
            else if (const auto* ua = editor::CommandBus::getArg<std::string>(args, "url"); ua && !ua->empty()) p = *ua;
            else if (const auto* b64 = editor::CommandBus::getArg<std::string>(args, "base64"); b64 && !b64->empty()) {
                std::vector<u8> bytes;
                if (!hash::decodeBase64Url(*b64, bytes) || bytes.empty()) return {false, "Invalid base64 payload"};
                const auto* nm = editor::CommandBus::getArg<std::string>(args, "name");
                const std::string fileName = (nm && !nm->empty()) ? *nm : "scene.hash";
                std::string ext = pathToUtf8(pathFromUtf8(fileName).extension());
                for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".hash" || ext.empty()) {
                    hash::HashDocument doc{};
                    hash::HashImportResult imp{};
                    std::vector<CanonicalMesh> hashMeshes;
                    std::string err;
                    if (!hash::decodeHashBytes(bytes, doc, &err) || !hash::importHashToScene(doc, scene, hashMeshes, jobs, imp, 0.001, &panes[0].cam)) {
                        return {false, err.empty() ? "Invalid HASH payload" : err};
                    }
                    materials.clearTextures();
                    assets.clear();
                    for (auto& cm : hashMeshes) assets.addMesh(std::move(cm));
                    scene.setSurfaceClonerMeshes(assets.canonical);
                    syncGpuMeshes();
                    currentFilePath.clear();
                    recordRootFileStamp({});
                    editorUi.resetForNewScene();
                    if (!imp.importedCamera) frameAllPanes(scene, panes);
                    return {true, "Opened base64 HASH (" + std::to_string(imp.importedEntities) + " entities)"};
                }
                const auto tmpPath = std::filesystem::temp_directory_path() /
                                     ("frame_desktop_open_" + scene.allocateFreshGuid().toHex() + ext);
                struct TempGuard {
                    std::filesystem::path path;
                    ~TempGuard() { std::error_code ec; std::filesystem::remove(path, ec); }
                } guard{tmpPath};
                {
                    std::ofstream ofs(tmpPath, std::ios::binary);
                    if (!ofs.is_open()) return {false, "Failed to stage base64 import"};
                    ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                }
                const bool loaded = loadSceneFile(tmpPath, false);
                if (!loaded) return {false, statusBanner.empty() ? ("Failed to open " + fileName) : statusBanner};
                currentFilePath.clear();
                recordRootFileStamp({});
                return {true, "Opened " + fileName};
            }
            if (p.empty()) return {false, "Provide path, url, or base64"};
            if (p.find("#scene=") != std::string::npos || p.find("#hash=") != std::string::npos) {
                hash::HashImportResult imp{};
                std::vector<CanonicalMesh> hashMeshes;
                if (!hash::importShareUrlToScene(p, scene, hashMeshes, jobs, imp, 0.001, &panes[0].cam)) {
                    return {false, "Invalid share URL"};
                }
                materials.clearTextures();
                materials.setEnvironmentMode(0u);
                lastSyncedEnvCam = EntityId::invalid();
                lastSyncedEnvModeStr.clear();
                lastSyncedEnvPath.clear();
                assets.clear();
                for (auto& cm : hashMeshes) assets.addMesh(std::move(cm));
                scene.setSurfaceClonerMeshes(assets.canonical);
                syncGpuMeshes();
                currentFilePath.clear();
                recordRootFileStamp({});
                editorUi.resetForNewScene();
                if (!imp.importedCamera) frameAllPanes(scene, panes);
                return {true, "Loaded share URL (" + std::to_string(imp.importedEntities) + " entities)"};
            }
            return {loadSceneFile(pathFromUtf8(p), false), statusBanner};
        });
    cmdBus.registerCommand({"scene.merge", "Merge external file or URL into current scene (1 Undo)",
        {{"url", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& u = *editor::CommandBus::getArg<std::string>(args, "url");
            if (u.empty()) return {false, "url must not be empty"};
            return {loadSceneFile(pathFromUtf8(u), true), statusBanner};
        });
    cmdBus.registerCommand({"scene.save", "Save current scene to active .hash file (or specified path)",
        {{"path", editor::ArgType::String, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const std::filesystem::path target = editor::CommandBus::getArg<std::string>(args, "path")
                                                     ? pathFromUtf8(*editor::CommandBus::getArg<std::string>(args, "path"))
                                                     : currentFilePath;
            if (target.empty()) return {false, "No active file path; use scene.saveAs"};
            return {exportSceneFile(target), statusBanner};
        });
    cmdBus.registerCommand({"scene.saveAs", "Save current scene to a new binary .hash path or return encoded payload",
        {{"path", editor::ArgType::String, false}, {"name", editor::ArgType::String, false},
         {"ids", editor::ArgType::EntityList, false}, {"includeData", editor::ArgType::Bool, false},
         {"download", editor::ArgType::Bool, false}, {"createOnly", editor::ArgType::Bool, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            if (const auto* p = editor::CommandBus::getArg<std::string>(args, "path"); p && !p->empty()) {
                return {exportSceneFile(pathFromUtf8(*p)), statusBanner};
            }
            std::vector<u8> bytes;
            if (!hash::exportSceneToHash(scene, assets.canonical, bytes, 1000.0, true, &panes[0].cam)) {
                return {false, "HASH export failed"};
            }
            const bool inc = editor::CommandBus::getArg<bool>(args, "includeData") ? *editor::CommandBus::getArg<bool>(args, "includeData") : false;
            std::string msg = "{\"bytes\":" + std::to_string(bytes.size());
            if (inc) msg += ",\"base64\":\"" + hash::encodeBase64Url(bytes) + "\"";
            msg += "}";
            return {true, msg};
        });
    auto performMakeEditableTarget = [&](EntityId target) -> editor::CommandResult {
        if (!target.isValid() || !scene.isAlive(target)) return {false, "No entity selected"};
        const u32 slot = scene.toDense(target);
        if (auto* qt = scene.quadPatchTag(target)) {
            const u32 mIdx = scene.meshIndices()[slot];
            if (mIdx < assets.canonical.size()) {
                const u32 cells  = std::clamp<u32>(qt->cells, 6u, 6000u);
                const u32 subdiv = (cells <= 200u) ? 6u : (cells <= 800u ? 5u : (cells <= 2500u ? 4u : 3u));
                const CanonicalMesh& srcMesh = (qt->hasSourceBackup && qt->sourceBackup) ? *qt->sourceBackup : assets.canonical[mIdx];
                SplineCageData bakedCage{};
                if (qt->liveCage && qt->appliedCells == cells) {
                    bakedCage = *qt->liveCage;
                } else {
                    cad::QuadSplinePatchParams qp{};
                    qp.targetCells    = cells;
                    qp.creaseAngleDeg = std::clamp(srcMesh.creaseAngleDeg, 5.0f, 175.0f);
                    qp.organicMode    = true;
                    qp.subdiv         = subdiv;
                    if (!cad::convertMeshToQuadSplinePatch(srcMesh, qp, bakedCage, &jobs, nullptr, nullptr,
                                                           quadPatchGpuFn, qt->cachedBvh.get())) {
                        return {false, "Quad Patch bake failed"};
                    }
                }
                if (qt->hasSourceBackup && qt->sourceBackup) {
                    assets.canonical[mIdx] = *qt->sourceBackup;
                    assets.rebuildMesh(mIdx);
                    gpuMeshesDirty = true;
                }
                EntityCreateDesc origDesc{};
                origDesc.name        = scene.names()[slot];
                origDesc.guid        = scene.guids()[slot];
                origDesc.kind        = scene.kinds()[slot];
                origDesc.parent      = scene.parentOf(target);
                origDesc.local       = scene.localTransforms()[slot];
                origDesc.pivot       = scene.localPivots()[slot];
                origDesc.meshIndex   = mIdx;
                origDesc.materialId  = scene.materialIds()[slot];
                origDesc.localSphere = assets.spheres[mIdx];
                origDesc.colorRgba8  = scene.colors()[slot];
                origDesc.flags       = scene.flags()[slot];

                EntityCreateDesc patchDesc{};
                patchDesc.name                      = origDesc.name;
                patchDesc.guid                      = scene.allocateFreshGuid();
                patchDesc.kind                      = EntityKind::SplinePatch;
                patchDesc.parent                    = origDesc.parent;
                patchDesc.local                     = origDesc.local;
                patchDesc.pivot                     = origDesc.pivot;
                patchDesc.materialId                = origDesc.materialId;
                patchDesc.colorRgba8                = origDesc.colorRgba8;
                patchDesc.flags                     = origDesc.flags;
                patchDesc.splineData.cage           = std::move(bakedCage);
                patchDesc.splineData.isSurfacePatch = true;
                patchDesc.splineData.subdiv         = subdiv;
                patchDesc.splinePatchParams.mode    = SplinePatchMode::Organic;
                patchDesc.splinePatchParams.subdiv  = subdiv;
                patchDesc.splinePatchParams.autoLod = false;
                patchDesc.localSphere               = spline_edit::computeCageSphere(patchDesc.splineData.cage);

                const u32 savedCells   = cells;
                const Guid128 origGuid = origDesc.guid;
                const Guid128 patchGuid = patchDesc.guid;
                scene.destroyEntity(target);
                const EntityId pid = scene.createEntity(patchDesc);
                scene.selectSingle(pid);
                scene.markCadDirty();

                HistoryEntry he{};
                he.label = "Bake Quad Patch";
                HistoryCustomOp op{};
                op.approxBytes = 4096u;
                if (origDesc.meshIndex != kInvalidU32)  op.meshLeases.push_back(origDesc.meshIndex);
                if (patchDesc.meshIndex != kInvalidU32) op.meshLeases.push_back(patchDesc.meshIndex);
                op.undoFn = [s = &scene, origDesc, patchGuid, savedCells]() {
                    if (EntityId p = s->findByGuid(patchGuid); p.isValid()) s->destroyEntity(p);
                    EntityId e = s->createEntity(origDesc);
                    auto& q = s->ensureQuadPatchTag(e);
                    q.cells = savedCells;
                    s->selectSingle(e);
                    s->markCadDirty();
                };
                op.redoFn = [s = &scene, patchDesc, origGuid]() {
                    if (EntityId e = s->findByGuid(origGuid); e.isValid()) s->destroyEntity(e);
                    EntityId p = s->createEntity(patchDesc);
                    s->selectSingle(p);
                    s->markCadDirty();
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                return {true, "Baked Quad Patch to editable SplinePatch", pid};
            }
        }
        if (scene.kinds()[slot] == EntityKind::Instance) {
            if (const auto* ip = scene.instanceParams(target); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                fileInstanceMgr.setRootScenePath(currentFilePath);
                std::vector<EntityId> created;
                std::string err;
                if (!fileInstanceMgr.localizeFileInstance(scene, assets.canonical, jobs, baseDir, target, true, created, &err)) {
                    return {false, err.empty() ? "Failed to localize File Instance" : err};
                }
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                gpuMeshesDirty = true;
                return {true, "Localized " + std::to_string(created.size()) + " entity(s)",
                        created.empty() ? EntityId::invalid() : created[0]};
            }
        }
        const auto baked = scene.bakeGeneratorToEntities(target, true);
        if (baked.empty()) return {false, "Selected entity is not an active generator"};
        return {true, "Baked " + std::to_string(baked.size()) + " entity(s)", baked[0]};
    };
    cmdBus.registerCommand({"scene.makeEditable", "Bake selected generator or recursively localize external FileInstance (one Undo)",
        {{"entity", editor::ArgType::EntityId, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = editor::CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            return performMakeEditableTarget(target);
        });
    cmdBus.registerCommand({"scene.convert", "Convert generator/parametric object or recursively localize external FileInstance (Make Editable)",
        {{"id", editor::ArgType::EntityId, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const EntityId target = *editor::CommandBus::getArg<EntityId>(args, "id");
            auto res = performMakeEditableTarget(target);
            if (res.ok) {
                const EntityId eid = (res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) ? res.affectedEntity
                                   : (scene.isAlive(target) ? target : EntityId::invalid());
                if (eid.isValid() && scene.isAlive(eid)) {
                    const u32 sl = scene.toDense(eid);
                    const std::string hx = scene.guids()[sl].toHex();
                    res.affectedEntity = eid;
                    res.message = "{\"id\":" + std::to_string(eid.raw) +
                                  ",\"hash\":\"" + hx + "\",\"guid\":\"" + hx +
                                  "\",\"type\":\"" + std::string(entityKindBadge(scene.kinds()[sl])) + "\"}";
                }
            }
            return res;
        });
    cmdBus.registerCommand({"scene.file", "Inspect active root file path, change cursor and external modification state", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            return {true, fileInstanceMgr.formatProjectChangesJson(scene, currentFilePath, 0u, 50u, std::nullopt)};
        });
    cmdBus.registerCommand({"scene.file.changes", "Report watched external changes, resumable cursor and per-part revisions",
        {{"offset", editor::ArgType::Int, false}, {"limit", editor::ArgType::Int, false}, {"cursor", editor::ArgType::Int, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            u32 offset = 0u, limit = 50u;
            std::optional<u64> reqCur;
            if (const auto* o = editor::CommandBus::getArg<i64>(args, "offset")) offset = static_cast<u32>(std::max<i64>(0, *o));
            if (const auto* l = editor::CommandBus::getArg<i64>(args, "limit"))  limit  = static_cast<u32>(std::clamp<i64>(*l, 1, 1000));
            if (const auto* c = editor::CommandBus::getArg<i64>(args, "cursor")) reqCur = static_cast<u64>(std::max<i64>(0, *c));
            return {true, fileInstanceMgr.formatProjectChangesJson(scene, currentFilePath, offset, limit, reqCur)};
        });
    cmdBus.registerCommand({"scene.file.wait", "Wait for a saved project or linked-file change after a cursor from scene.file.",
        {{"after", editor::ArgType::Int, true}, {"timeoutMs", editor::ArgType::Int, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const i64 afterI = *editor::CommandBus::getArg<i64>(args, "after");
            const i64 tmoI   = editor::CommandBus::getArg<i64>(args, "timeoutMs") ? *editor::CommandBus::getArg<i64>(args, "timeoutMs") : 30000;
            if (afterI < 0 || tmoI < 0 || tmoI > 60000) return {false, "Invalid after or timeoutMs"};
            const std::string res = fileInstanceMgr.waitForProjectChangeJson(scene, currentFilePath, static_cast<u64>(afterI), static_cast<u32>(tmoI));
            // Also refresh any changed FileInstances into live scene geometry so callers see updated bounds immediately!
            if (fileInstanceMgr.latestWatchCursor() > static_cast<u64>(afterI)) {
                std::vector<u32> extChanged;
                std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
                const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, false, extChanged, &statusBanner, &changedParts)) {
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    }
                    for (u32 mi : extChanged) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                    notifyFileInstanceUpdate(changedParts);
                }
            }
            return {true, res};
        });
    cmdBus.registerCommand({"scene.file.reload", "Reload active root file and external FileInstances from disk",
        {{"baseVersion", editor::ArgType::String, true}, {"version", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            if (currentFilePath.empty()) return {false, "No open file to reload"};
            return {loadSceneFile(currentFilePath, false), statusBanner};
        });
    cmdBus.registerCommand({"scene.file.sync", "Synchronize root document and external FileInstances with disk",
        {{"verify", editor::ArgType::Bool, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const bool verify = editor::CommandBus::getArg<bool>(args, "verify") ? *editor::CommandBus::getArg<bool>(args, "verify") : false;
            std::vector<u32> extChanged;
            std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
            const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
            fileInstanceMgr.setRootScenePath(currentFilePath);
            fileInstanceMgr.pollProjectChanges(scene, currentFilePath);
            if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, verify, extChanged, &statusBanner, &changedParts)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : extChanged) assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
                notifyFileInstanceUpdate(changedParts);
            }
            if (!currentFilePath.empty() && rootFileExternalDirty) {
                const bool ok = loadSceneFile(currentFilePath, false);
                return {ok, statusBanner};
            }
            auto escJson = [](std::string_view s) {
                std::string out = "\"";
                for (char c : s) {
                    if (c == '"') out += "\\\"";
                    else if (c == '\\') out += "\\\\";
                    else if (c == '\n') out += "\\n";
                    else out.push_back(c);
                }
                out.push_back('"');
                return out;
            };
            std::ostringstream oss;
            oss << "{\"synced\":true,\"changed\":" << (!changedParts.empty() ? "true" : "false")
                << ",\"cursor\":" << fileInstanceMgr.latestWatchCursor()
                << ",\"message\":" << escJson(statusBanner.empty() ? "Synced" : statusBanner)
                << ",\"changedFiles\":[";
            for (size_t k = 0; k < changedParts.size(); ++k) {
                if (k > 0) oss << ",";
                oss << escJson(changedParts[k].file);
            }
            oss << "],\"changedParts\":[";
            for (size_t k = 0; k < changedParts.size(); ++k) {
                if (k > 0) oss << ",";
                oss << "{\"id\":" << escJson(changedParts[k].guid.toHex())
                    << ",\"name\":" << escJson(changedParts[k].name)
                    << ",\"file\":" << escJson(changedParts[k].file)
                    << ",\"revision\":" << changedParts[k].revision
                    << ",\"version\":" << escJson(changedParts[k].version) << "}";
            }
            oss << "]}";
            return {true, oss.str()};
        });
    cmdBus.registerCommand({"scene.share", "Encode current scene into exact web #scene=v1. gzip+base64url share link", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            std::string shareUrl;
            if (!hash::encodeSceneToShareUrl(scene, assets.canonical, shareUrl, &panes[0].cam, "https://mozg4d.github.io/frame/")) {
                return {false, "Scene exceeds 16 MiB share-link limit or failed to encode"};
            }
            return {true, "{\"url\":\"" + shareUrl + "\",\"length\":" + std::to_string(shareUrl.size()) + "}"};
        });
    struct DetachedViewportWindow {
        u32                               windowId            = 0;
        std::unique_ptr<gpu::Win32Window> win;
        std::array<ViewportPane, 4>       panes;
        render::ViewportTargets           compositeTargets;
        render::ShadingMode               shadingMode         = render::ShadingMode::SolidIsoparms;
        bool                              quadView            = false;
        u32                               activePaneIdx       = 0;
        CameraPoseSnapshot                prePanPose{};
        bool                              prePanPoseValid     = false;
        bool                              hasRightZoomAnchor  = false;
        Vec3d                             rightZoomAnchor{};
        Vec2f                             rightZoomAnchorPx{};
        OrbitDragAnchor                   orbitAnchor{};
        f64                               orbitAccumDx        = 0.0;
        f64                               orbitAccumDy        = 0.0;
        bool                              lookAroundActive    = false;
        f64                               panSurfaceDepth     = -1.0;
        bool                              marqueeDragging     = false;
        bool                              marqueeAddLatched   = false;
        bool                              marqueeToggleLatched = false;
        Vec4f                             marqueeRectPx{};
        Vec2f                             leftPressPx{};
        editor::ClickStackPicker          stackPicker{};
        editor::GizmoDrawList             gizmoDrawList{};
        editor::GizmoDrawList             componentOverlay{};
        editor::GizmoDrawList             boundsFlashOverlay{};
        ui::MultiPaneOverlays             multiPaneOverlays{};
        MeshComponentHover                compHover{};
        SplineControlHover                splineHover{};
    };
    std::vector<DetachedViewportWindow> detachedWindows;
    u32 nextDetachedWinId      = 1u;
    u32 gizmoOwnerWindowId     = 0u; // 0 = main window, >0 = detached viewport windowId
    u32 activeViewportWindowId = 0u; // 0 = main window, >0 = last active detached viewport windowId

    auto findDetachedWindow = [&](u32 winId) -> DetachedViewportWindow* {
        if (winId == 0u) return nullptr;
        for (auto& dw : detachedWindows) {
            if (dw.windowId == winId && dw.win && dw.win->isOpen()) return &dw;
        }
        return nullptr;
    };
    auto shadingModeToSavedCode = [](render::ShadingMode m) -> u8 {
        switch (m) {
        case render::ShadingMode::Solid:          return 0u;
        case render::ShadingMode::SolidWire:      return 1u;
        case render::ShadingMode::SolidIsoparms:  return 2u;
        case render::ShadingMode::Wireframe:      return 3u;
        case render::ShadingMode::IsoparmsOnly:   return 4u;
        case render::ShadingMode::Off:            return 5u;
        case render::ShadingMode::Render:         return 6u;
        case render::ShadingMode::RenderWire:     return 7u;
        case render::ShadingMode::RenderIsoparms: return 8u;
        default:                                  return 2u;
        }
    };
    auto savedCodeToShadingMode = [](u8 code) -> render::ShadingMode {
        switch (code) {
        case 0u: return render::ShadingMode::Solid;
        case 1u: return render::ShadingMode::SolidWire;
        case 2u: return render::ShadingMode::SolidIsoparms;
        case 3u: return render::ShadingMode::Wireframe;
        case 4u: return render::ShadingMode::IsoparmsOnly;
        case 5u: return render::ShadingMode::Off;
        case 6u: return render::ShadingMode::Render;
        case 7u: return render::ShadingMode::RenderWire;
        case 8u: return render::ShadingMode::RenderIsoparms;
        default: return render::ShadingMode::SolidIsoparms;
        }
    };
    auto isSurfaceSnapShadingMode = [](render::ShadingMode m) -> bool {
        return m != render::ShadingMode::Wireframe &&
               m != render::ShadingMode::IsoparmsOnly &&
               m != render::ShadingMode::Off;
    };
    auto activeViewportShadingRef = [&]() -> render::ShadingMode& {
        if (auto* dw = findDetachedWindow(activeViewportWindowId)) {
            return dw->panes[dw->activePaneIdx].shadingMode;
        }
        activeViewportWindowId = 0u;
        return panes[activePaneIdx].shadingMode;
    };
    auto setActiveViewportShading = [&](render::ShadingMode m) {
        if (auto* dw = findDetachedWindow(activeViewportWindowId)) {
            dw->panes[dw->activePaneIdx].shadingMode = m;
            dw->shadingMode = m;
        } else {
            activeViewportWindowId = 0u;
            panes[activePaneIdx].shadingMode = m;
        }
        scene.setSavedShadingMode(shadingModeToSavedCode(m));
    };

    cmdBus.registerCommand({"view.set", "Configure active viewport, single/quad, camera, shading, selection mode, or framing",
        {{"index", editor::ArgType::Int, false}, {"single", editor::ArgType::Bool, false}, {"camera", editor::ArgType::Any, false},
         {"shading", editor::ArgType::String, false}, {"mode", editor::ArgType::String, false}, {"coordinates", editor::ArgType::String, false},
         {"snap", editor::ArgType::Bool, false}, {"quantize", editor::ArgType::Bool, false}, {"pivot", editor::ArgType::Bool, false},
         {"uv", editor::ArgType::Bool, false}, {"focus", editor::ArgType::String, false}, {"focusSelection", editor::ArgType::Bool, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            // Validate all inputs BEFORE mutating viewport state!
            if (const auto* idx = editor::CommandBus::getArg<i64>(args, "index")) {
                if (*idx < 0 || (*idx > 3 && static_cast<size_t>(*idx - 4) >= detachedWindows.size())) {
                    return {false, "Unknown view instance: " + std::to_string(*idx)};
                }
            }
            if (const auto* m = editor::CommandBus::getArg<std::string>(args, "mode")) {
                std::string lm = *m;
                for (char& ch : lm) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (lm != "object" && lm != "vertex" && lm != "edge" && lm != "polygon") {
                    return {false, "Invalid selection mode: " + *m};
                }
            }
            std::optional<u8> parsedShadingCode;
            if (const auto* s = editor::CommandBus::getArg<std::string>(args, "shading")) {
                std::string ls = *s;
                for (char& ch : ls) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ls == "solid" || ls == "0")                                             parsedShadingCode = u8(0);
                else if (ls == "solid-wire" || ls == "solid_wire" || ls == "1")             parsedShadingCode = u8(1);
                else if (ls == "solid-isoparms" || ls == "solid_isoparms" || ls == "2")     parsedShadingCode = u8(2);
                else if (ls == "wire" || ls == "wireframe" || ls == "3")                    parsedShadingCode = u8(3);
                else if (ls == "isoparms" || ls == "isoparms-only" || ls == "4")            parsedShadingCode = u8(4);
                else if (ls == "off" || ls == "none" || ls == "5")                          parsedShadingCode = u8(5);
                else if (ls == "render" || ls == "6")                                       parsedShadingCode = u8(6);
                else if (ls == "render-wire" || ls == "render_wire" || ls == "7")           parsedShadingCode = u8(7);
                else if (ls == "render-isoparms" || ls == "render_isoparms" || ls == "8")   parsedShadingCode = u8(8);
                else return {false, "Unknown shading mode: " + *s};
            }
            if (const auto* idx = editor::CommandBus::getArg<i64>(args, "index")) {
                if (*idx < 4) {
                    activeViewportWindowId = 0u;
                    activePaneIdx = static_cast<u32>(*idx);
                    scene.setSavedActiveViewIndex(static_cast<u8>(activePaneIdx));
                } else {
                    activeViewportWindowId = detachedWindows[static_cast<size_t>(*idx - 4)].windowId;
                }
            }
            DetachedViewportWindow* activeDw = findDetachedWindow(activeViewportWindowId);
            if (const auto* sg = editor::CommandBus::getArg<bool>(args, "single")) {
                if (activeDw) {
                    activeDw->quadView = !(*sg);
                } else {
                    quadView = !(*sg);
                    scene.setSavedSingleView(*sg);
                }
            }
            if (parsedShadingCode) {
                setActiveViewportShading(savedCodeToShadingMode(*parsedShadingCode));
            } else {
                scene.setSavedShadingMode(shadingModeToSavedCode(activeViewportShadingRef()));
            }
            if (const auto* m = editor::CommandBus::getArg<std::string>(args, "mode"); m && !m->empty()) {
                std::string lm = *m;
                for (char& ch : lm) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (lm == "object")       editMode = mesh_edit::EditMode::Object;
                else if (lm == "vertex")  editMode = mesh_edit::EditMode::Vertex;
                else if (lm == "edge")    editMode = mesh_edit::EditMode::Edge;
                else if (lm == "polygon") editMode = mesh_edit::EditMode::Polygon;
            }
            ViewportCamera& targetCam = activeDw ? activeDw->panes[activeDw->activePaneIdx].cam : panes[activePaneIdx].cam;
            if (const auto* camStr = editor::CommandBus::getArg<std::string>(args, "camera"); camStr && !camStr->empty()) {
                if (!activeDw && activePaneIdx == 0u &&
                    scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera())) {
                    return {false, "Camera navigation is owned by animation"};
                }
                std::vector<f64> nums;
                const char* p = camStr->c_str();
                const char* end = p + camStr->size();
                while (p < end) {
                    while (p < end && !(std::isdigit(static_cast<unsigned char>(*p)) || *p == '-' || *p == '+' || *p == '.')) ++p;
                    if (p >= end) break;
                    char* np = nullptr;
                    const f64 v = std::strtod(p, &np);
                    if (np == p) { ++p; continue; }
                    if (std::isfinite(v)) nums.push_back(v);
                    p = np;
                }
                if (!nums.empty()) targetCam.fromHashCameraArray(nums, 0.001);
            }
            if (const auto* crd = editor::CommandBus::getArg<std::string>(args, "coordinates"); crd && !crd->empty()) {
                std::string lc = *crd;
                for (char& ch : lc) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (lc == "world")       gizmo.setCoordSpace(editor::CoordSpace::World);
                else if (lc == "object") gizmo.setCoordSpace(editor::CoordSpace::Object);
            }
            if (const auto* sn = editor::CommandBus::getArg<bool>(args, "snap")) gizmo.setSnapEnabled(*sn);
            if (const auto* qn = editor::CommandBus::getArg<bool>(args, "quantize")) gizmo.setQuantizeEnabled(*qn);
            if (const auto* pv = editor::CommandBus::getArg<bool>(args, "pivot")) gizmo.setPivotEdit(*pv);
            if (const auto* uv = editor::CommandBus::getArg<bool>(args, "uv")) {
                if (!(*uv)) {
                    uvProjectionMode   = false;
                    uvProjectionTarget = EntityId::invalid();
                } else {
                    const EntityId sel = scene.selectedEntity();
                    if (sel.isValid() && scene.isAlive(sel)) {
                        const u32 sl = scene.toDense(sel);
                        const u32 mi = scene.meshIndices()[sl];
                        const bool isSp = (scene.kinds()[sl] == EntityKind::SplinePatch);
                        const bool hasAuth = (mi < assets.canonical.size() && assets.canonical[mi].hasAuthoredUv);
                        if ((mi < assets.canonical.size() && !hasAuth) || isSp) {
                            uvProjectionMode   = true;
                            uvProjectionTarget = sel;
                            editMode           = mesh_edit::EditMode::Object;
                        }
                    }
                }
            }
            if (const auto* foc = editor::CommandBus::getArg<std::string>(args, "focus"); foc && !foc->empty()) {
                EntityId target = EntityId::invalid();
                if (auto g = Guid128::fromHex(*foc)) target = scene.findByGuid(*g);
                if (!target.isValid()) {
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(foc->c_str(), &ep, 10);
                    if (ep && ep != foc->c_str() && *ep == '\0' && scene.isAlive(EntityId{static_cast<u32>(raw)})) {
                        target = EntityId{static_cast<u32>(raw)};
                    }
                }
                if (!target.isValid()) {
                    for (u32 i = 0; i < scene.count(); ++i) {
                        if (scene.names()[i] == *foc) { target = scene.entityIds()[i]; break; }
                    }
                }
                if (target.isValid()) {
                    scene.evaluateHierarchy(jobs);
                    Aabb3f box{};
                    const u32 sl = scene.toDense(target);
                    const Mat4d& wm = scene.worldTransforms()[sl];
                    const u32 mi = scene.meshIndices()[sl];
                    if (mi < assets.canonical.size() && !assets.canonical[mi].positions.empty()) {
                        for (const Vec3f& pt : assets.canonical[mi].positions) {
                            box.expand(wm.transformPoint({pt.x, pt.y, pt.z}).toFloat());
                        }
                    } else {
                        const BoundingSphere4f sp = scene.localSpheres()[sl];
                        const Vec3f c = wm.transformPoint({sp.x, sp.y, sp.z}).toFloat();
                        const f32 r = std::max(sp.r, 0.05f);
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                    if (box.min.x <= box.max.x) {
                        const Vec3f c = box.center();
                        targetCam.frameBounds({c.x, c.y, c.z}, std::max<f64>(box.radius() * 1.45, 0.05));
                    }
                }
            } else if (const auto* f = editor::CommandBus::getArg<bool>(args, "focusSelection"); f && *f) {
                frameSelectionOrScene(scene, targetCam);
            }
            const u32 vpW = std::max(activeDw && activeDw->win ? activeDw->win->width() : mainWin.width(), 1u);
            const u32 vpH = std::max(activeDw && activeDw->win ? activeDw->win->height() : mainWin.height(), 1u);
            targetCam.updateMatrices(static_cast<f32>(vpW) / static_cast<f32>(vpH), scene.gpuOrigin());
            const u8 activeShadeCode = shadingModeToSavedCode(activeViewportShadingRef());
            const u32 reportedIdx = activeDw ? static_cast<u32>(4u + (activeDw - detachedWindows.data())) : activePaneIdx;
            const bool reportedSingle = activeDw ? !activeDw->quadView : !quadView;
            const auto camArr = targetCam.toWebHashCameraArray(1000.0, activeShadeCode, static_cast<u8>(activeDw ? activeDw->activePaneIdx : activePaneIdx), reportedSingle);
            static const char* kShadingNames[9] = {"solid", "solid-wire", "solid-isoparms", "wireframe", "isoparms", "off", "render", "render-wire", "render-isoparms"};
            const char* shName = kShadingNames[activeShadeCode < 9u ? activeShadeCode : 2u];
            const char* modeName = (editMode == mesh_edit::EditMode::Vertex) ? "vertex"
                                 : (editMode == mesh_edit::EditMode::Edge) ? "edge"
                                 : (editMode == mesh_edit::EditMode::Polygon) ? "polygon" : "object";
            std::string camJson = "{\"index\":" + std::to_string(reportedIdx) +
                                  ",\"single\":" + (reportedSingle ? "true" : "false") +
                                  ",\"shading\":\"" + shName + "\"" +
                                  ",\"mode\":\"" + modeName + "\"" +
                                  ",\"camera\":[";
            for (size_t i = 0; i < camArr.size(); ++i) {
                if (i > 0) camJson += ",";
                char numBuf[48];
                std::snprintf(numBuf, sizeof(numBuf), "%.9g", camArr[i]);
                camJson += numBuf;
            }
            camJson += "]}";
            return {true, camJson};
        });

    struct DetachedToolWindow {
        ui::StandaloneToolKind             kind = ui::StandaloneToolKind::Doc;
        std::unique_ptr<gpu::Win32Window>  win;
        std::unique_ptr<ui::YogaUiContext> yoga;
    };
    std::vector<DetachedToolWindow> detachedToolWindows;
    const bool isHeadlessAiMode = aiPipeMode || (!aiScriptPath.empty() && aiExitAfterRun);
    bool headlessUvWindowOpen   = false;
    ui::SceneControlHost sceneControlHost;
    f32 scEffUiScale = mainWin.dpiScale();
    auto syncSceneControlViewportMetrics = [&]() {
        if (!sceneControlHost.isCompiledWithWebView2()) return;
        ui::HostViewportMetrics m{};
        mainWin.clientScreenOrigin(m.clientScreenX, m.clientScreenY);
        const u32 mw = mainWin.width();
        const u32 mh = mainWin.height();
        const Vec4f vp = editorUi.viewportRectPx(mw, mh, scEffUiScale, hideUi);
        m.vpX        = vp.x;
        m.vpY        = vp.y;
        m.vpW        = std::max(1.0f, vp.z - vp.x);
        m.vpH        = std::max(1.0f, vp.w - vp.y);
        m.dpiScale   = mainWin.dpiScale();
        m.visible    = mainWin.isVisible();
        m.minimized  = mainWin.isIconic() || mw == 0u || mh == 0u;
        m.fullscreen = mainWin.isFullscreen();
        sceneControlHost.updateViewportMetrics(m);
    };
    mainWin.setGeometryCallback(syncSceneControlViewportMetrics);
    sceneControlHost.setFullscreenHandler([&](std::optional<bool> desired) -> bool {
        if (desired.has_value()) mainWin.setFullscreen(*desired);
        syncSceneControlViewportMetrics();
        return mainWin.isFullscreen();
    });
    if (exePlayerMode) {
        sceneControlHost.setPlayerInlineMode(true);
        sceneControlHost.setPlayerAssetsRoot(exePlayerAssetsRoot, embeddedAssetsDir);
    } else {
        sceneControlHost.setPlayerAssetsRoot(
            currentFilePath.empty() ? std::filesystem::current_path() : currentFilePath.parent_path(),
            embeddedAssetsDir);
    }
    syncSceneControlViewportMetrics();
    u64 sceneDocToken    = 1ull;
    u64 lastScAuthorRev  = 0ull;
    u64 lastScStructRev  = 0ull;
    u64 lastScProgRev    = 0ull;
    u64 lastScDocToken   = 0ull;

    auto onScToolExecuted = [&](const std::string& toolName) {
        if (toolName == "transform.setLiveBatch") {
            scene.evaluateHierarchy(jobs);
            return;
        }
        if (toolName == "scene.new" || toolName == "scene.open") {
            ++sceneDocToken;
        }
        scene.setSurfaceClonerMeshes(assets.canonical);
        scene.evaluateHierarchy(jobs);
        if (scene.hasCadGenerators()) {
            std::vector<u32> reb;
            if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : reb) {
                    if (mi < assets.meshlets.size()) assets.rebuildMesh(mi);
                }
                gpuMeshesDirty = true;
                scene.evaluateHierarchy(jobs);
            }
        }
        while (assets.meshlets.size() < assets.canonical.size()) {
            const u32 idx = static_cast<u32>(assets.meshlets.size());
            assets.spheres.push_back(assets.canonical[idx].sphere);
            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
            gpuMeshesDirty = true;
        }
    };

    auto syncSceneControlIfNeeded = [&](bool forceDocChange = false) {
        if (forceDocChange) ++sceneDocToken;
        const u64 effectiveDocToken = sceneDocToken + scene.documentGeneration();
        const u64 aRev = scene.authorData().globalCasGeneration();
        const u64 sRev = scene.structureRevision();
        const u64 pRev = scene.programs().revision();
        const bool docReset = (lastScDocToken != 0u) && (effectiveDocToken != lastScDocToken);

        const bool anyChange = forceDocChange || docReset ||
                               effectiveDocToken != lastScDocToken ||
                               aRev != lastScAuthorRev ||
                               sRev != lastScStructRev ||
                               pRev != lastScProgRev;
        if (!anyChange) return;

        if (!exePlayerMode) {
            sceneControlHost.setPlayerAssetsRoot(
                currentFilePath.empty() ? std::filesystem::current_path() : currentFilePath.parent_path(),
                embeddedAssetsDir);
        }

        // Zero startup overhead: lazily boot hidden WebView2 ONLY if a .hash has start:"ready"
        if (!benchmarkMode && !isHeadlessAiMode && sceneControlHost.isCompiledWithWebView2() &&
            !sceneControlHost.isStarted() && ui::SceneControlHost::hasReadySceneControlProgram(scene)) {
            syncSceneControlViewportMetrics();
            sceneControlHost.ensureBackgroundRuntime(mainWin.hwnd());
        }

        if (sceneControlHost.isStarted()) {
            const bool docChanged = forceDocChange || docReset;
            sceneControlHost.syncDocument(cmdBus, scene, effectiveDocToken, docChanged);
        }
        lastScAuthorRev = aRev;
        lastScStructRev = sRev;
        lastScProgRev   = pRev;
        lastScDocToken  = effectiveDocToken;
    };

    auto isToolWindowOpen = [&](ui::StandaloneToolKind kind) -> bool {
        if (kind == ui::StandaloneToolKind::SceneControl && sceneControlHost.isCompiledWithWebView2()) {
            return sceneControlHost.isWindowVisible();
        }
        if (isHeadlessAiMode && kind == ui::StandaloneToolKind::UvEditor) return headlessUvWindowOpen;
        for (const auto& tw : detachedToolWindows) {
            if (tw.kind == kind && tw.win && tw.win->isOpen()) return true;
        }
        return false;
    };
    auto openOrFocusToolWindow = [&](ui::StandaloneToolKind kind) -> bool {
        if (kind == ui::StandaloneToolKind::SceneControl && sceneControlHost.isCompiledWithWebView2()) {
            syncSceneControlViewportMetrics();
            const bool ok = sceneControlHost.open(mainWin.hwnd());
            if (ok) {
                const u64 effectiveDocToken = sceneDocToken + scene.documentGeneration();
                const bool docChanged = (lastScDocToken != 0u) && (effectiveDocToken != lastScDocToken);
                sceneControlHost.syncDocument(cmdBus, scene, effectiveDocToken, docChanged);
                lastScAuthorRev = scene.authorData().globalCasGeneration();
                lastScStructRev = scene.structureRevision();
                lastScProgRev   = scene.programs().revision();
                lastScDocToken  = effectiveDocToken;
                statusBanner = "Opened Scene Control window";
            }
            return ok;
        }
        if (isHeadlessAiMode && kind == ui::StandaloneToolKind::UvEditor) {
            headlessUvWindowOpen = true;
            return true;
        }
        auto computeUvWindowTitle = [&]() -> std::wstring {
            EntityId tgt = editorUi.uvViewerTarget();
            if (!tgt.isValid() || !scene.isAlive(tgt)) tgt = scene.selectedEntity();
            if (tgt.isValid() && scene.isAlive(tgt)) {
                const std::string& nm = scene.names()[scene.toDense(tgt)];
                if (!nm.empty()) {
                    const int wlen = MultiByteToWideChar(CP_UTF8, 0, nm.c_str(), static_cast<int>(nm.size()), nullptr, 0);
                    if (wlen > 0) {
                        std::wstring wnm(static_cast<size_t>(wlen), L'\0');
                        MultiByteToWideChar(CP_UTF8, 0, nm.c_str(), static_cast<int>(nm.size()), wnm.data(), wlen);
                        return wnm + L" \u00B7 UV \u00B7 Frame";
                    }
                }
            }
            return L"UV \u00B7 Frame";
        };
        for (auto& tw : detachedToolWindows) {
            if (tw.kind == kind && tw.win && tw.win->isOpen()) {
                if (kind == ui::StandaloneToolKind::UvEditor) {
                    const std::wstring ut = computeUvWindowTitle();
                    SetWindowTextW(tw.win->hwnd(), ut.c_str());
                }
                SetForegroundWindow(tw.win->hwnd());
                return true;
            }
        }
        const std::wstring title =
            (kind == ui::StandaloneToolKind::Doc)          ? L"Scene Documentation \u00B7 Frame"
          : (kind == ui::StandaloneToolKind::UvEditor)     ? computeUvWindowTitle()
          : (kind == ui::StandaloneToolKind::SceneControl) ? L"Scene Control | Frame"
                                                           : L"Help | Frame";
        const u32 twW = (kind == ui::StandaloneToolKind::SceneControl) ? 400u
                      : (kind == ui::StandaloneToolKind::UvEditor)     ? 640u
                                                                       : 580u;
        const u32 twH = (kind == ui::StandaloneToolKind::Help)     ? 280u
                      : (kind == ui::StandaloneToolKind::UvEditor) ? 560u
                                                                   : 480u;
        DetachedToolWindow tw{};
        tw.kind = kind;
        tw.win  = std::make_unique<gpu::Win32Window>();
        tw.yoga = std::make_unique<ui::YogaUiContext>();
        if (tw.win->create(dx12, title, twW, twH, true, false)) {
            detachedToolWindows.push_back(std::move(tw));
            if (kind == ui::StandaloneToolKind::Doc) editorUi.setStandaloneDocOpen(true);
            statusBanner = (kind == ui::StandaloneToolKind::UvEditor) ? "Opened UV Editor window"
                         : (kind == ui::StandaloneToolKind::Doc ? "Opened Scene Documentation window" : "Opened detached tool window");
            return true;
        }
        return false;
    };
    auto closeToolWindow = [&](ui::StandaloneToolKind kind) {
        if (kind == ui::StandaloneToolKind::SceneControl && sceneControlHost.isCompiledWithWebView2()) {
            sceneControlHost.closeWindow();
            return;
        }
        if (isHeadlessAiMode && kind == ui::StandaloneToolKind::UvEditor) {
            headlessUvWindowOpen = false;
            return;
        }
        for (size_t ti = 0; ti < detachedToolWindows.size();) {
            auto& tw = detachedToolWindows[ti];
            if (tw.kind == kind) {
                if (kind == ui::StandaloneToolKind::Doc) {
                    scene.documentation().sealUndoBarrier();
                    editorUi.setStandaloneDocOpen(false);
                }
                if (tw.win) tw.win->destroy();
                detachedToolWindows.erase(detachedToolWindows.begin() + static_cast<ptrdiff_t>(ti));
                continue;
            }
            ++ti;
        }
    };
    auto toggleToolWindow = [&](ui::StandaloneToolKind kind) -> bool {
        if (isToolWindowOpen(kind)) {
            closeToolWindow(kind);
            return false;
        }
        return openOrFocusToolWindow(kind);
    };

    // Host override for canonical Scene Control managed runtime commands (On-Demand WebView2 Option B)
    if (sceneControlHost.isCompiledWithWebView2()) {
        auto jsonStrEsc = [](std::string_view s) {
            std::string out = "\"";
            for (char c : s) {
                if (c == '"') out += "\\\"";
                else if (c == '\\') out += "\\\\";
                else if (c == '\n') out += "\\n";
                else if (c == '\r') out += "\\r";
                else out.push_back(c);
            }
            out.push_back('"');
            return out;
        };

        cmdBus.registerCommand({"programs.describe", "Describe Scene Control execution and native WebView2 host capabilities", {}},
            [&](const editor::CommandArgs&) -> editor::CommandResult {
                return {true, "{\"format\":\"frame.scene-control\",\"version\":1,"
                              "\"player\":{\"active\":" + std::string(exePlayerMode ? "true" : "false") +
                              ",\"inlineMode\":" + std::string(exePlayerMode ? "true" : "false") +
                              ",\"export\":\"io.export / scene.export (.exe, .html)\"},"
                              "\"declarative\":{\"available\":true,\"widgets\":[\"slider\",\"toggle\",\"button\"]},"
                              "\"managed\":{\"available\":true,\"runtime\":\"webview2\",\"lazy\":true,"
                              "\"contexts\":[\"main\",\"named-worker\"],\"portableApi\":\"ctx.api.call / transform.setLiveBatch\"},"
                              "\"panel\":{\"available\":true,\"open\":" +
                              std::string(sceneControlHost.isWindowVisible() ? "true" : "false") +
                              ",\"panels\":" + std::to_string(sceneControlHost.mountedPanelCount()) +
                              ",\"register\":\"ctx.control.register(mount, {id, mode: \\\"auto\\\"|\\\"overlay\\\"|\\\"window\\\", anchor, x, y, right, bottom, width, height, zIndex, visible, title, resizable, background, defaultNavigation})\"},"
                              "\"surfaces\":{\"available\":true,\"modes\":[\"auto\",\"overlay\",\"window\"],\"multipleOverlays\":true,\"multipleWindows\":true,\"fullscreen\":true,\"command\":\"programs.surfaces\"},"
                              "\"sourceExecution\":true}"};
            });

        auto ensureLiveWebView2 = [&]() -> bool {
            syncSceneControlViewportMetrics();
            if (!sceneControlHost.isStarted()) {
                if (!sceneControlHost.ensureBackgroundRuntime(isHeadlessAiMode ? nullptr : mainWin.hwnd())) return false;
            }
            const u64 effectiveDocToken = sceneDocToken + scene.documentGeneration();
            const bool docChanged = (lastScDocToken != 0u) && (effectiveDocToken != lastScDocToken);
            sceneControlHost.syncDocument(cmdBus, scene, effectiveDocToken, docChanged);
            lastScAuthorRev = scene.authorData().globalCasGeneration();
            lastScStructRev = scene.structureRevision();
            lastScProgRev   = scene.programs().revision();
            lastScDocToken  = effectiveDocToken;
            return true;
        };

        auto appendValidatedSurfaceArgs = [&](const editor::CommandArgs& args,
                                              std::ostringstream& oss,
                                              bool& firstField,
                                              bool& hasAnyPatch,
                                              std::string& outErr) -> bool {
            auto addKey = [&](const char* k) {
                if (!firstField) oss << ",";
                firstField = false;
                oss << jsonStrEsc(k) << ":";
            };
            auto validMode = [](std::string_view m) { return m == "auto" || m == "overlay" || m == "window"; };
            auto validAnchor = [](std::string_view a) {
                return a == "top-left" || a == "top-center" || a == "top-right" ||
                       a == "center-left" || a == "center" || a == "center-right" ||
                       a == "bottom-left" || a == "bottom-center" || a == "bottom-right" ||
                       a == "stretch";
            };
            if (const auto* m = editor::CommandBus::getArg<std::string>(args, "mode")) {
                if (!validMode(*m)) { outErr = "mode must be auto, overlay or window"; return false; }
                addKey("mode"); oss << jsonStrEsc(*m); hasAnyPatch = true;
            }
            if (const auto* a = editor::CommandBus::getArg<std::string>(args, "anchor")) {
                if (!validAnchor(*a)) { outErr = "Invalid surface anchor: " + *a; return false; }
                addKey("anchor"); oss << jsonStrEsc(*a); hasAnyPatch = true;
            }
            auto emitOptNum = [&](const char* key, bool positiveOnly) -> bool {
                auto it = args.find(key);
                if (it == args.end()) return true;
                if (std::holds_alternative<std::monostate>(it->second)) {
                    addKey(key); oss << "null"; hasAnyPatch = true; return true;
                }
                f64 val = 0.0;
                if (const auto* d = std::get_if<f64>(&it->second)) val = *d;
                else if (const auto* i = std::get_if<i64>(&it->second)) val = static_cast<f64>(*i);
                else if (const auto* u = std::get_if<u32>(&it->second)) val = static_cast<f64>(*u);
                else { outErr = std::string(key) + " must be a finite number"; return false; }
                if (!std::isfinite(val) || (positiveOnly && val < 1.0)) {
                    outErr = std::string(key) + (positiveOnly ? " must be >= 1" : " must be finite");
                    return false;
                }
                addKey(key); oss << val; hasAnyPatch = true;
                return true;
            };
            auto emitOptSize = [&](const char* key) -> bool {
                auto it = args.find(key);
                if (it == args.end()) return true;
                if (std::holds_alternative<std::monostate>(it->second)) {
                    addKey(key); oss << "\"auto\""; hasAnyPatch = true; return true;
                }
                if (const auto* s = std::get_if<std::string>(&it->second)) {
                    if (*s != "auto") { outErr = std::string(key) + " must be \"auto\" or a positive finite number"; return false; }
                    addKey(key); oss << "\"auto\""; hasAnyPatch = true; return true;
                }
                return emitOptNum(key, true);
            };
            if (!emitOptNum("x", false) || !emitOptNum("y", false) || !emitOptNum("right", false) || !emitOptNum("bottom", false)) return false;
            if (!emitOptSize("width") || !emitOptSize("height")) return false;
            if (!emitOptNum("minWidth", true) || !emitOptNum("minHeight", true) || !emitOptNum("maxWidth", true) || !emitOptNum("maxHeight", true)) return false;
            if (auto it = args.find("zIndex"); it != args.end()) {
                if (std::holds_alternative<std::monostate>(it->second)) {
                    addKey("zIndex"); oss << "null"; hasAnyPatch = true;
                } else {
                    f64 val = 0.0;
                    if (const auto* d = std::get_if<f64>(&it->second)) val = *d;
                    else if (const auto* i = std::get_if<i64>(&it->second)) val = static_cast<f64>(*i);
                    else if (const auto* u = std::get_if<u32>(&it->second)) val = static_cast<f64>(*u);
                    else { outErr = "zIndex must be an integer between -1000 and 10000"; return false; }
                    if (!std::isfinite(val) || std::trunc(val) != val || val < -1000.0 || val > 10000.0) {
                        outErr = "zIndex must be an integer between -1000 and 10000"; return false;
                    }
                    addKey("zIndex"); oss << static_cast<i64>(val); hasAnyPatch = true;
                }
            }
            if (const auto* b = editor::CommandBus::getArg<bool>(args, "visible")) {
                addKey("visible"); oss << (*b ? "true" : "false"); hasAnyPatch = true;
            }
            if (const auto* b = editor::CommandBus::getArg<bool>(args, "resizable")) {
                addKey("resizable"); oss << (*b ? "true" : "false"); hasAnyPatch = true;
            }
            if (const auto* s = editor::CommandBus::getArg<std::string>(args, "title")) {
                if (s->size() > 128u) { outErr = "title must be <= 128 chars"; return false; }
                addKey("title"); oss << jsonStrEsc(*s); hasAnyPatch = true;
            }
            if (const auto* s = editor::CommandBus::getArg<std::string>(args, "background")) {
                if (s->size() > 64u || s->find_first_of(";{}<>") != std::string::npos) {
                    outErr = "Invalid background color"; return false;
                }
                addKey("background"); oss << jsonStrEsc(*s); hasAnyPatch = true;
            }
            return true;
        };

        const std::vector<editor::CommandParamSchema> surfaceSchemaParams = {
            {"action", editor::ArgType::String, false}, {"id", editor::ArgType::String, false},
            {"mode", editor::ArgType::String, false}, {"anchor", editor::ArgType::String, false},
            {"x", editor::ArgType::Any, false}, {"y", editor::ArgType::Any, false},
            {"right", editor::ArgType::Any, false}, {"bottom", editor::ArgType::Any, false},
            {"width", editor::ArgType::Any, false}, {"height", editor::ArgType::Any, false},
            {"minWidth", editor::ArgType::Any, false}, {"minHeight", editor::ArgType::Any, false},
            {"maxWidth", editor::ArgType::Any, false}, {"maxHeight", editor::ArgType::Any, false},
            {"zIndex", editor::ArgType::Any, false}, {"visible", editor::ArgType::Bool, false},
            {"title", editor::ArgType::String, false}, {"resizable", editor::ArgType::Bool, false},
            {"background", editor::ArgType::String, false}
        };

        cmdBus.registerCommand({"programs.panel", "Open, focus, close, inspect or configure Scene Control panel or surface (overlay/window)",
            surfaceSchemaParams},
            [&](const editor::CommandArgs& args) -> editor::CommandResult {
                const auto* actP = editor::CommandBus::getArg<std::string>(args, "action");
                const std::string act = (actP && !actP->empty()) ? *actP : "inspect";
                if (act != "inspect" && act != "open" && act != "focus" && act != "close") {
                    return {false, "Invalid Scene Control panel action: " + act};
                }
                const auto* idP = editor::CommandBus::getArg<std::string>(args, "id");
                std::ostringstream oss;
                oss << "{\"action\":" << jsonStrEsc(act);
                bool firstField = false;
                if (idP && !idP->empty()) oss << ",\"id\":" << jsonStrEsc(*idP);
                bool hasPatch = false;
                std::string valErr;
                if (!appendValidatedSurfaceArgs(args, oss, firstField, hasPatch, valErr)) {
                    return {false, valErr};
                }
                oss << "}";

                if (!idP && !hasPatch) {
                    if (act == "open" || act == "focus") {
                        if (!openOrFocusToolWindow(ui::StandaloneToolKind::SceneControl)) {
                            return {false, "Failed to open WebView2 Scene Control window"};
                        }
                    } else if (act == "close") {
                        closeToolWindow(ui::StandaloneToolKind::SceneControl);
                    }
                    if (!sceneControlHost.isStarted()) {
                        return {true, "{\"available\":true,\"open\":" +
                                      std::string(sceneControlHost.isWindowVisible() ? "true" : "false") +
                                      ",\"panels\":" + std::to_string(sceneControlHost.mountedPanelCount()) +
                                      ",\"mode\":\"auto\",\"fullscreen\":" + std::string(mainWin.isFullscreen() ? "true" : "false") +
                                      ",\"surfaces\":[],\"runtimeReady\":false}"};
                    }
                }
                if (!ensureLiveWebView2()) return {false, "WebView2 runtime unavailable"};
                std::string out;
                const bool ok = sceneControlHost.callRuntimeCommand("panel", oss.str(), cmdBus, scene, out, 6000u, onScToolExecuted);
                return {ok, out};
            });

        std::vector<editor::CommandParamSchema> surfacesSchemaParams = surfaceSchemaParams;
        surfacesSchemaParams.push_back({"enabled", editor::ArgType::Bool, false});
        cmdBus.registerCommand({"programs.surfaces", "Manage unlimited Scene Control inline overlays and external windows (list, inspect, open, focus, close, update, remove, fullscreen)",
            surfacesSchemaParams},
            [&](const editor::CommandArgs& args) -> editor::CommandResult {
                const auto* actP = editor::CommandBus::getArg<std::string>(args, "action");
                const std::string act = (actP && !actP->empty()) ? *actP : "list";
                if (act != "list" && act != "inspect" && act != "open" && act != "focus" &&
                    act != "close" && act != "update" && act != "remove" && act != "fullscreen") {
                    return {false, "Unsupported surface action: " + act};
                }
                if (act == "fullscreen") {
                    if (const auto* en = editor::CommandBus::getArg<bool>(args, "enabled")) {
                        mainWin.setFullscreen(*en);
                        syncSceneControlViewportMetrics();
                    }
                    return {true, std::string("{\"fullscreen\":") + (mainWin.isFullscreen() ? "true" : "false") + "}"};
                }
                const auto* idP = editor::CommandBus::getArg<std::string>(args, "id");
                if ((act == "open" || act == "focus" || act == "close" || act == "update" || act == "remove") &&
                    (!idP || idP->empty())) {
                    return {false, "Surface id is required for action: " + act};
                }
                std::ostringstream oss;
                oss << "{\"action\":" << jsonStrEsc(act);
                bool firstField = false;
                if (idP && !idP->empty()) oss << ",\"id\":" << jsonStrEsc(*idP);
                bool hasPatch = false;
                std::string valErr;
                if (!appendValidatedSurfaceArgs(args, oss, firstField, hasPatch, valErr)) {
                    return {false, valErr};
                }
                oss << "}";

                if (!sceneControlHost.isStarted()) {
                    if (act == "list") {
                        return {true, std::string("{\"fullscreen\":") + (mainWin.isFullscreen() ? "true" : "false") + ",\"surfaces\":[]}"};
                    }
                    if (act == "inspect") {
                        if (idP && !idP->empty()) return {true, "null"};
                        return {true, "{\"open\":false,\"panels\":0,\"mode\":\"auto\",\"fullscreen\":" +
                                      std::string(mainWin.isFullscreen() ? "true" : "false") + ",\"surfaces\":[]}"};
                    }
                    if (act == "remove") {
                        return {true, "{\"id\":" + jsonStrEsc(*idP) + ",\"removed\":false}"};
                    }
                    return {false, "Unknown Scene Control surface: " + *idP};
                }
                if (!ensureLiveWebView2()) return {false, "WebView2 runtime unavailable"};
                std::string out;
                const bool ok = sceneControlHost.callRuntimeCommand("surfaces", oss.str(), cmdBus, scene, out, 6000u, onScToolExecuted);
                return {ok, out};
            });

        cmdBus.registerCommand({"programs.status", "Inspect managed Scene Control runtime status",
            {{"owner", editor::ArgType::String, false}, {"id", editor::ArgType::String, false}}},
            [&](const editor::CommandArgs& args) -> editor::CommandResult {
                const auto* ow = editor::CommandBus::getArg<std::string>(args, "owner");
                const auto* id = editor::CommandBus::getArg<std::string>(args, "id");
                if (!sceneControlHost.isStarted() && !ui::SceneControlHost::hasAnySceneControlProgram(scene)) {
                    return {true, sceneControlHost.cachedStatusJson()};
                }
                if (!ensureLiveWebView2()) return {false, "WebView2 runtime unavailable"};
                std::string argJson = "{}";
                if (ow && id) argJson = "{\"owner\":" + jsonStrEsc(*ow) + ",\"id\":" + jsonStrEsc(*id) + "}";
                std::string out;
                const bool ok = sceneControlHost.callRuntimeCommand("status", argJson, cmdBus, scene, out, 6000u, onScToolExecuted);
                return {ok, out};
            });

        auto registerProgramTargetOp = [&](const char* toolName, const char* opName, const char* desc) {
            cmdBus.registerCommand({toolName, desc,
                {{"owner", editor::ArgType::String, true}, {"id", editor::ArgType::String, true}}},
                [&, opName](const editor::CommandArgs& args) -> editor::CommandResult {
                    if (!ensureLiveWebView2()) return {false, "WebView2 runtime unavailable"};
                    const std::string& ow = *editor::CommandBus::getArg<std::string>(args, "owner");
                    const std::string& id = *editor::CommandBus::getArg<std::string>(args, "id");
                    std::string out;
                    const bool ok = sceneControlHost.callRuntimeCommand(
                        opName, "{\"owner\":" + jsonStrEsc(ow) + ",\"id\":" + jsonStrEsc(id) + "}",
                        cmdBus, scene, out, 8000u, onScToolExecuted);
                    return {ok, out};
                });
        };
        registerProgramTargetOp("programs.start",   "start",   "Start a Scene Control program in the WebView2 runtime");
        registerProgramTargetOp("programs.stop",    "stop",    "Stop a running Scene Control program");
        registerProgramTargetOp("programs.restart", "restart", "Restart a Scene Control program");

        cmdBus.registerCommand({"programs.invoke", "Invoke an exported method on a running Scene Control program",
            {{"owner", editor::ArgType::String, true}, {"id", editor::ArgType::String, true},
             {"method", editor::ArgType::String, true}, {"args", editor::ArgType::Any, false}}},
            [&](const editor::CommandArgs& args) -> editor::CommandResult {
                if (!ensureLiveWebView2()) return {false, "WebView2 runtime unavailable"};
                const std::string& ow = *editor::CommandBus::getArg<std::string>(args, "owner");
                const std::string& id = *editor::CommandBus::getArg<std::string>(args, "id");
                const std::string& mt = *editor::CommandBus::getArg<std::string>(args, "method");
                const auto* aRaw = editor::CommandBus::getArg<std::string>(args, "args");
                const std::string argsArr = (aRaw && !aRaw->empty()) ? *aRaw : "[]";
                std::string out;
                const bool ok = sceneControlHost.callRuntimeCommand(
                    "invoke",
                    "{\"owner\":" + jsonStrEsc(ow) + ",\"id\":" + jsonStrEsc(id) +
                    ",\"method\":" + jsonStrEsc(mt) + ",\"args\":" + argsArr + "}",
                    cmdBus, scene, out, 8000u, onScToolExecuted);
                return {ok, out};
            });

        cmdBus.registerCommand({"programs.job", "Poll a Scene Control program job receipt",
            {{"jobId", editor::ArgType::String, true}}},
            [&](const editor::CommandArgs& args) -> editor::CommandResult {
                if (!sceneControlHost.isStarted()) return {false, "Scene Control runtime is not started"};
                const std::string& jid = *editor::CommandBus::getArg<std::string>(args, "jobId");
                std::string out;
                const bool ok = sceneControlHost.callRuntimeCommand(
                    "job", "{\"jobId\":" + jsonStrEsc(jid) + "}", cmdBus, scene, out, 5000u, onScToolExecuted);
                return {ok, out};
            });

        cmdBus.registerCommand({"programs.terminateContext", "Terminate a named Worker context in Scene Control",
            {{"context", editor::ArgType::String, true}}},
            [&](const editor::CommandArgs& args) -> editor::CommandResult {
                if (!sceneControlHost.isStarted()) return {false, "Scene Control runtime is not started"};
                const std::string& ctxName = *editor::CommandBus::getArg<std::string>(args, "context");
                std::string out;
                const bool ok = sceneControlHost.callRuntimeCommand(
                    "terminateContext", "{\"context\":" + jsonStrEsc(ctxName) + "}", cmdBus, scene, out, 5000u, onScToolExecuted);
                return {ok, out};
            });
    }

    cmdBus.registerCommand({"uv.window", "Open, focus, close, or inspect the detached uvedit UV inspection window.",
        {{"action", editor::ArgType::String, true}, {"id", editor::ArgType::EntityId, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const std::string& act = *editor::CommandBus::getArg<std::string>(args, "action");
            if (const auto* eid = editor::CommandBus::getArg<EntityId>(args, "id"); eid && eid->isValid() && scene.isAlive(*eid)) {
                scene.selectSingle(*eid);
            }
            if (act == "open" || act == "focus") {
                openOrFocusToolWindow(ui::StandaloneToolKind::UvEditor);
            } else if (act == "close") {
                closeToolWindow(ui::StandaloneToolKind::UvEditor);
            } else if (act != "status" && act != "inspect") {
                return {false, "Invalid uv.window action: " + act};
            }
            return {true, "{\"open\":" + std::string(isToolWindowOpen(ui::StandaloneToolKind::UvEditor) ? "true" : "false") + "}"};
        });
    cmdBus.registerCommand({"view.project", "Project a world point (or local point on an object) to CSS screen coordinates in the active view.",
        {{"point", editor::ArgType::Vec3d, true}, {"id", editor::ArgType::EntityId, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const Vec3d pMm = *editor::CommandBus::getArg<Vec3d>(args, "point");
            if (!std::isfinite(pMm.x) || !std::isfinite(pMm.y) || !std::isfinite(pMm.z)) {
                return {false, "point must be finite"};
            }
            Vec3d worldPt = pMm * 0.001;
            if (const auto* target = editor::CommandBus::getArg<EntityId>(args, "id"); target && target->isValid()) {
                if (!scene.isAlive(*target)) return {false, "Entity not alive"};
                scene.evaluateHierarchy(jobs);
                worldPt = scene.worldTransforms()[scene.toDense(*target)].transformPoint(worldPt);
            }
            const u32 vpW = std::max(mainWin.width(), 1u);
            const u32 vpH = std::max(mainWin.height(), 1u);
            ViewportCamera cam = panes[activePaneIdx].cam;
            cam.updateMatrices(static_cast<f32>(vpW) / static_cast<f32>(vpH), scene.gpuOrigin());
            Vec2f screenPx{};
            const bool vis = cam.projectWorldToScreen(worldPt, vpW, vpH, screenPx);
            const Vec3d worldMm = worldPt * 1000.0;
            char buf[384];
            if (vis && std::isfinite(screenPx.x) && std::isfinite(screenPx.y)) {
                std::snprintf(buf, sizeof(buf),
                    "{\"point\":[%.17g,%.17g,%.17g],\"screen\":[%.6f,%.6f],\"visible\":true,\"viewport\":[%u,%u]}",
                    worldMm.x, worldMm.y, worldMm.z, screenPx.x, screenPx.y, vpW, vpH);
            } else {
                std::snprintf(buf, sizeof(buf),
                    "{\"point\":[%.17g,%.17g,%.17g],\"screen\":null,\"visible\":false,\"viewport\":[%u,%u]}",
                    worldMm.x, worldMm.y, worldMm.z, vpW, vpH);
            }
            return {true, buf};
        });

    // Real synchronous DXR / VisBuf offscreen rendering for render.start / render.export / render.pixels / render.inspect (BUG-D002).
    bool            aiRenderRunning = false;
    u32             aiRenderSamples = 1u;
    u32             aiLastRenderW   = 0u;
    u32             aiLastRenderH   = 0u;
    std::vector<u8> aiLastRenderRgba;
    bool            aiLastRenderDxr = false;

    auto base64EncodeBytes = [](std::span<const u8> in) -> std::string {
        static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve(((in.size() + 2u) / 3u) * 4u);
        size_t i = 0;
        while (i + 2u < in.size()) {
            const u32 v = (static_cast<u32>(in[i]) << 16) | (static_cast<u32>(in[i + 1]) << 8) | static_cast<u32>(in[i + 2]);
            out.push_back(kTbl[(v >> 18) & 63u]);
            out.push_back(kTbl[(v >> 12) & 63u]);
            out.push_back(kTbl[(v >> 6)  & 63u]);
            out.push_back(kTbl[v & 63u]);
            i += 3u;
        }
        if (i < in.size()) {
            u32 v = static_cast<u32>(in[i]) << 16;
            out.push_back(kTbl[(v >> 18) & 63u]);
            if (i + 1u < in.size()) {
                v |= static_cast<u32>(in[i + 1]) << 8;
                out.push_back(kTbl[(v >> 12) & 63u]);
                out.push_back(kTbl[(v >> 6)  & 63u]);
                out.push_back('=');
            } else {
                out.push_back(kTbl[(v >> 12) & 63u]);
                out.push_back('=');
                out.push_back('=');
            }
        }
        return out;
    };

    auto renderAiOffscreenSync = [&](u32 reqW, u32 reqH, u32 reqSpp, bool preferDxr) -> bool {
        // Ensure all CAD generators, meshes, materials and GPU instance buffers are fresh!
        if (scene.hasCadGenerators()) {
            std::vector<u32> reb;
            if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : reb) assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
            }
        }
        if (assets.meshlets.size() < assets.canonical.size()) {
            while (assets.meshlets.size() < assets.canonical.size()) {
                const u32 idx = static_cast<u32>(assets.meshlets.size());
                assets.spheres.push_back(assets.canonical[idx].sphere);
                assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
            }
            gpuMeshesDirty = true;
        }
        scene.evaluateHierarchy(jobs);
        syncGpuMeshes();
        materials.syncFromScene(scene, exePlayerMode ? exePlayerFilesRoot
                                                     : (currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path()));
        scene.setSurfaceClonerMeshes(assets.canonical);

        // Choose active Camera entity if present, otherwise active Perspective viewport camera
        EntityId camEnt = EntityId::invalid();
        CameraParams camParams{};
        for (u32 si = 0; si < scene.count(); ++si) {
            if (scene.kinds()[si] == EntityKind::Camera && (scene.flags()[si] & kEntityEnabled) != 0u) {
                camEnt = scene.entityIds()[si];
                if (const auto* cp = scene.cameraParams(camEnt)) camParams = *cp;
                break;
            }
        }
        const u32 rw = std::clamp<u32>(reqW > 0u ? reqW : (camEnt.isValid() ? camParams.resX : 512u), 16u, 2048u);
        const u32 rh = std::clamp<u32>(reqH > 0u ? reqH : (camEnt.isValid() ? camParams.resY : 384u), 16u, 2048u);
        const u32 spp = std::clamp<u32>(reqSpp > 0u ? reqSpp : (camEnt.isValid() ? camParams.samples : 2u), 1u, 4096u);
        const bool doDxr = preferDxr && (!camEnt.isValid() || camParams.usePathTracer) && pathTracer.isSupported();

        ViewportCamera rCam = panes[activePaneIdx].cam;
        if (camEnt.isValid()) syncViewportFromCameraEntity(camEnt, rCam);
        const Vec3d rebaseFocus = rCam.isOrtho() ? rCam.targetWorld() : rCam.positionWorld();
        std::vector<GpuInstanceData> tmpInst;
        std::vector<u32> tmpDirty;
        std::vector<GpuSceneLight> tmpLights;
        scene.syncGpuInstances(rebaseFocus, jobs, tmpInst, tmpDirty);
        scene.collectGpuLights(tmpLights);
        rCam.updateMatrices(static_cast<f32>(rw) / static_cast<f32>(rh), scene.gpuOrigin());

        dx12.waitIdle();
        render::ViewportTargets offTargets;
        offTargets.resize(dx12, rw, rh);
        if (doDxr) {
            if (dxrBlasDirty) syncDxrBlas();
            pathTracer.resetAccumulation();
        }

        const u32 batchSpp = doDxr ? std::min(spp, 4u) : 1u;
        const u32 batches  = doDxr ? ((spp + batchSpp - 1u) / batchSpp) : 1u;
        for (u32 b = 0; b < batches; ++b) {
            const u32 curSpp = std::min(batchSpp, spp - b * batchSpp);
            auto* rcmd = dx12.beginFrameCommands(0u);
            renderer.syncInstances(rcmd, 0u, tmpInst, true, tmpDirty);
            renderer.syncLights(rcmd, 0u, tmpLights);
            renderer.renderViewport(rcmd, 0u, offTargets, nullptr, rCam, scene.gpuOrigin(),
                                    static_cast<u32>(tmpInst.size()),
                                    doDxr ? render::ShadingMode::Render : render::ShadingMode::Solid,
                                    true, rw / 2, rh / 2, static_cast<f32>(Clock::nowSeconds()),
                                    false, &materials, doDxr, false);
            if (doDxr) {
                render::PathTracerSettings ptCfg{};
                ptCfg.denoiser     = render::PathTracerDenoiser::Progressive;
                ptCfg.dlssQuality  = gpu::DlssQuality::Off;
                ptCfg.sppPerFrame  = curSpp;
                ptCfg.maxBounces   = 4u;
                ptCfg.enableGround = false;
                ptCfg.showGrid     = false;
                ptCfg.enableAtrous = true;
                ptCfg.envRevision  = materials.envRevision();
                pathTracer.render(rcmd, 0u, offTargets, renderer, scene, rCam, ptCfg, 2u);
            }
            dx12.submitFrameCommands(0u);
            dx12.waitIdle();
        }
        aiLastRenderRgba = renderer.readbackColorRgbaSync(offTargets);
        pathTracer.freeViewport(2u);
        offTargets.destroy(dx12);
        aiLastRenderW   = rw;
        aiLastRenderH   = rh;
        aiRenderSamples = spp;
        aiLastRenderDxr = doDxr;
        return aiLastRenderRgba.size() >= static_cast<size_t>(rw) * rh * 4u;
    };

    cmdBus.registerCommand({"render.start", "Start Camera / DXR Path Tracer rendering", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            aiRenderRunning = true;
            const bool ok = renderAiOffscreenSync(0u, 0u, 0u, true);
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                "{\"running\":true,\"ready\":%s,\"samples\":%u,\"width\":%u,\"height\":%u,\"dxr\":%s}",
                ok ? "true" : "false", aiRenderSamples, aiLastRenderW, aiLastRenderH, aiLastRenderDxr ? "true" : "false");
            return {true, buf};
        });
    cmdBus.registerCommand({"render.stop", "Stop Camera rendering or export", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            aiRenderRunning = false;
            return {true, "{\"running\":false}"};
        });
    cmdBus.registerCommand({"render.inspect", "Inspect Camera viewport preview and export status", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                "{\"running\":%s,\"samples\":%u,\"width\":%u,\"height\":%u,\"renderer\":\"%s\",\"shadingMode\":%u}",
                aiRenderRunning ? "true" : "false", aiRenderSamples, aiLastRenderW, aiLastRenderH,
                aiLastRenderDxr ? "Path tracer" : "Viewport", static_cast<u32>(scene.savedShadingMode()));
            return {true, buf};
        });
    cmdBus.registerCommand({"render.export", "Render current frame or sequence synchronously and return PNG/MP4 bytes/metadata",
        {{"kind", editor::ArgType::String, true}, {"start", editor::ArgType::Int, false},
         {"end", editor::ArgType::Int, false}, {"download", editor::ArgType::Bool, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const std::string& k = *editor::CommandBus::getArg<std::string>(args, "kind");
            if (k != "view" && k != "image" && k != "png" && k != "video" && k != "sequence") {
                return {false, "Invalid render.export kind: " + k};
            }
            u32 reqW = 0u, reqH = 0u;
            if (k == "view") {
                const Vec4f r0 = panes[0].rectPx;
                reqW = std::clamp<u32>(static_cast<u32>(std::max(1.0f, r0.z - r0.x)), 8u, 8192u);
                reqH = std::clamp<u32>(static_cast<u32>(std::max(1.0f, r0.w - r0.y)), 8u, 8192u);
            }
            if (!renderAiOffscreenSync(reqW, reqH, 0u, true)) {
                return {false, "Render readback failed"};
            }
            std::error_code ec;
            const auto tmpPng = std::filesystem::temp_directory_path(ec) /
                                ("frame_native_render_" + std::to_string(GetCurrentProcessId()) + ".png");
            if (!render::VisBufRenderer::saveRgbaToPngFile(tmpPng, aiLastRenderW, aiLastRenderH, aiLastRenderRgba)) {
                return {false, "Failed to encode rendered PNG"};
            }
            std::vector<u8> pngBytes;
            {
                std::ifstream pf(tmpPng, std::ios::binary | std::ios::ate);
                if (pf.is_open()) {
                    const auto sz = pf.tellg();
                    if (sz > 0) {
                        pngBytes.resize(static_cast<size_t>(sz));
                        pf.seekg(0, std::ios::beg);
                        pf.read(reinterpret_cast<char*>(pngBytes.data()), sz);
                    }
                }
            }
            std::filesystem::remove(tmpPng, ec);
            std::ostringstream oss;
            oss << "{\"kind\":\"" << k << "\",\"status\":\"complete\",\"ready\":true"
                << ",\"width\":" << aiLastRenderW << ",\"height\":" << aiLastRenderH
                << ",\"samples\":" << aiRenderSamples
                << ",\"dxr\":" << (aiLastRenderDxr ? "true" : "false")
                << ",\"mime\":\"image/png\",\"bytes\":" << pngBytes.size()
                << ",\"dataUrl\":\"data:image/png;base64," << base64EncodeBytes(pngBytes) << "\"}";
            return {true, oss.str()};
        });
    cmdBus.registerCommand({"render.pixels", "Sample display RGBA or linear radiance at coordinates in the rendered buffer",
        {{"points", editor::ArgType::Any, true}, {"linear", editor::ArgType::Bool, false}, {"view", editor::ArgType::Int, false}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            if (aiLastRenderRgba.empty() || aiLastRenderW == 0u || aiLastRenderH == 0u) {
                renderAiOffscreenSync(0u, 0u, 0u, true);
            }
            const bool linear = editor::CommandBus::getArg<bool>(args, "linear") && *editor::CommandBus::getArg<bool>(args, "linear");
            std::vector<std::pair<f64, f64>> pts;
            if (const auto* raw = editor::CommandBus::getArg<std::string>(args, "points")) {
                // Parse JSON array of [x, y] pairs
                size_t p = 0;
                while (p < raw->size() && pts.size() < 64u) {
                    const size_t lb = raw->find('[', p);
                    if (lb == std::string::npos) break;
                    if (lb + 1 < raw->size() && (*raw)[lb + 1] == '[') { p = lb + 1; continue; }
                    const size_t rb = raw->find(']', lb + 1);
                    if (rb == std::string::npos) break;
                    const std::string inner = raw->substr(lb + 1, rb - lb - 1);
                    const size_t comma = inner.find(',');
                    if (comma != std::string::npos) {
                        char* e1 = nullptr; char* e2 = nullptr;
                        const f64 x = std::strtod(inner.c_str(), &e1);
                        const f64 y = std::strtod(inner.c_str() + comma + 1, &e2);
                        if (e1 != inner.c_str() && e2 != inner.c_str() + comma + 1 && std::isfinite(x) && std::isfinite(y)) {
                            pts.emplace_back(x, y);
                        }
                    }
                    p = rb + 1;
                }
            }
            std::ostringstream oss;
            oss << "{\"sampled\":true,\"width\":" << aiLastRenderW << ",\"height\":" << aiLastRenderH << ",\"pixels\":[";
            f64 lumaSum = 0.0;
            u32 lumaCnt = 0;
            for (size_t i = 0; i < pts.size(); ++i) {
                if (i > 0) oss << ",";
                f64 sx = pts[i].first, sy = pts[i].second;
                u32 px = 0, py = 0;
                if (aiLastRenderW > 0 && aiLastRenderH > 0) {
                    if (sx >= 0.0 && sx <= 1.0 && sy >= 0.0 && sy <= 1.0) {
                        px = std::min(aiLastRenderW - 1u, static_cast<u32>(std::llround(sx * static_cast<f64>(aiLastRenderW - 1u))));
                        py = std::min(aiLastRenderH - 1u, static_cast<u32>(std::llround(sy * static_cast<f64>(aiLastRenderH - 1u))));
                    } else {
                        px = std::min(aiLastRenderW - 1u, static_cast<u32>(std::max(0.0, std::floor(sx))));
                        py = std::min(aiLastRenderH - 1u, static_cast<u32>(std::max(0.0, std::floor(sy))));
                    }
                }
                const size_t off = (static_cast<size_t>(py) * aiLastRenderW + px) * 4u;
                f64 r = 0, g = 0, b = 0, a = 1;
                if (off + 3u < aiLastRenderRgba.size()) {
                    r = aiLastRenderRgba[off + 0] / 255.0;
                    g = aiLastRenderRgba[off + 1] / 255.0;
                    b = aiLastRenderRgba[off + 2] / 255.0;
                    a = aiLastRenderRgba[off + 3] / 255.0;
                    if (linear) {
                        auto toLin = [](f64 c) { return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4); };
                        r = toLin(r); g = toLin(g); b = toLin(b);
                    }
                }
                const f64 luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                lumaSum += luma; ++lumaCnt;
                if (linear) {
                    oss << "{\"x\":" << px << ",\"y\":" << py << ",\"rgba\":[" << r << "," << g << "," << b << "," << a << "]}";
                } else {
                    oss << "{\"x\":" << px << ",\"y\":" << py << ",\"rgba\":["
                        << static_cast<u32>(std::llround(r * 255.0)) << ","
                        << static_cast<u32>(std::llround(g * 255.0)) << ","
                        << static_cast<u32>(std::llround(b * 255.0)) << ","
                        << static_cast<u32>(std::llround(a * 255.0)) << "]}";
                }
            }
            const f64 meanLuma = lumaCnt > 0 ? (lumaSum / static_cast<f64>(lumaCnt)) : 0.0;
            oss << "],\"meanLuma\":" << meanLuma << "}";
            return {true, oss.str()};
        });

    // Initial scene boot BEFORE --ai-pipe / --ai-script so CLI automation sees --open / --merge / EXE Player documents!
    if (exePlayerMode && openFilePath.empty()) {
        std::vector<u8> playerHashBytes;
        std::string pErr;
        if (!io::readOverlayEntry(overlaySourceExePath, exePlayerManifest.sceneFile, playerHashBytes, "player", &pErr) ||
            playerHashBytes.empty()) {
            std::fprintf(stderr, "[FramePlayer] Failed reading packed scene HASH: %s\n", pErr.c_str());
            showStartupErrorDialog("Failed reading packed scene payload: " + pErr);
            return 1;
        }
        hash::HashDocument doc{};
        if (!hash::decodeHashBytes(playerHashBytes, doc, &pErr)) {
            std::fprintf(stderr, "[FramePlayer] Failed decoding packed scene HASH: %s\n", pErr.c_str());
            showStartupErrorDialog("Failed decoding packed scene payload: " + pErr);
            return 1;
        }
        hash::HashImportResult imp{};
        std::vector<CanonicalMesh> hashMeshes;
        hash::importHashToScene(doc, scene, hashMeshes, jobs, imp, 0.001, &panes[0].cam);
        materials.clearTextures();
        materials.setEnvironmentMode(0u);
        lastSyncedEnvCam = EntityId::invalid();
        lastSyncedEnvModeStr.clear();
        lastSyncedEnvPath.clear();
        assets.clear();
        for (auto& cm : hashMeshes) assets.addMesh(std::move(cm));
        scene.setSurfaceClonerMeshes(assets.canonical);
        scene.ensureDefaultMaterial();
        scene.evaluateHierarchy(jobs);
        if (scene.hasActiveGenerators()) {
            std::vector<u32> extChanged;
            if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, exePlayerFilesRoot, true, extChanged)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : extChanged) assets.rebuildMesh(mi);
            }
        }
        if (scene.hasCadGenerators()) {
            std::vector<u32> reb;
            if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : reb) assets.rebuildMesh(mi);
            }
        }
        syncGpuMeshes();
        if (pathTracer.isSupported()) dxrBlasDirty = true;
        scene.clearSelection();
        quadView      = false;
        activePaneIdx = 0u;
        if (!imp.importedCamera) {
            frameAllPanes(scene, panes);
        }
        const bool hasCliShade = initialRenderI || initialRenderW || initialRender || initialIso ||
                                 initialWireSolid || initialWireOnly || initialSolid;
        if (!hasCliShade) {
            auto mapSavedShade = [](u8 s) -> render::ShadingMode {
                switch (s) {
                case 0u: return render::ShadingMode::Solid;
                case 1u: return render::ShadingMode::SolidWire;
                case 2u: return render::ShadingMode::SolidIsoparms;
                case 3u: return render::ShadingMode::Wireframe;
                case 4u: return render::ShadingMode::IsoparmsOnly;
                case 5u: return render::ShadingMode::Off;
                case 6u: return render::ShadingMode::Render;
                case 7u: return render::ShadingMode::RenderWire;
                case 8u: return render::ShadingMode::RenderIsoparms;
                default: return render::ShadingMode::SolidIsoparms;
                }
            };
            const render::ShadingMode loadedMode = mapSavedShade(scene.savedShadingMode());
            for (auto& p : panes) p.shadingMode = loadedMode;
        }
        std::printf("[FramePlayer] Loaded packed scene '%s': %u entities, %u meshes, %u mats\n",
                    exePlayerManifest.title.c_str(), imp.importedEntities, imp.importedMeshes, imp.importedMaterials);
    } else if (!openFilePath.empty()) {
        if (!loadSceneFile(openFilePath, false)) {
            if (!isHeadlessAiMode) return 1;
        }
        if (!mergeFilePath.empty()) loadSceneFile(mergeFilePath, true);
    } else if (!isHeadlessAiMode) {
        populateStressScene(scene, assets, renderer, initialCount, jobs);
        if (pathTracer.isSupported()) dxrBlasDirty = true;
        if (overviewCamera) panes[0].cam.setTargetAndAngles({0.0, 5.0, 0.0}, 0.65, 0.58, 420.0);
        else                panes[0].cam.setTargetAndAngles({0.0, 5.2, 0.0}, 0.65, 0.40, 19.5);
        panes[1].cam.setOrthoCenterAndHalfHeight({0.0, 5.2, 0.0}, 18.0);
        panes[2].cam.setOrthoCenterAndHalfHeight({0.0, 5.2, 0.0}, 18.0);
        panes[3].cam.setOrthoCenterAndHalfHeight({0.0, 5.2, 0.0}, 18.0);
        if (!mergeFilePath.empty()) loadSceneFile(mergeFilePath, true);
    } else if (!mergeFilePath.empty()) {
        loadSceneFile(mergeFilePath, true);
    }
    scene.evaluateHierarchy(jobs);
    scene.setSurfaceClonerMeshes(assets.canonical);
    syncEnabledCameraOnDocumentLoad();
    lastCameraSyncDocGen = scene.documentGeneration();

    // Optional --ai-pipe interactive newline-delimited JSON-RPC stdin/stdout mode!
    if (aiPipeMode) {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.size() >= 3u &&
                static_cast<u8>(line[0]) == 0xEFu &&
                static_cast<u8>(line[1]) == 0xBBu &&
                static_cast<u8>(line[2]) == 0xBFu) {
                line.erase(0, 3u);
            }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            if (line.find("\"op\":\"quit\"") != std::string::npos || line.find("\"op\": \"quit\"") != std::string::npos) {
                std::printf("{\"ok\":true,\"message\":\"bye\"}\n");
                std::fflush(stdout);
                break;
            }
            const std::string resp = editor::executeFrameAiJson(line, cmdBus, scene);
            scene.setSurfaceClonerMeshes(assets.canonical);
            scene.evaluateHierarchy(jobs);
            if (scene.hasCadGenerators()) {
                std::vector<u32> reb;
                if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    }
                    for (u32 mi : reb) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                    scene.evaluateHierarchy(jobs);
                }
            }
            std::printf("%s\n", resp.c_str());
            std::fflush(stdout);
        }
        mainWin.setGeometryCallback(nullptr);
        sceneControlHost.shutdown();
        dx12.waitIdle();
        quadPatchSolver.shutdown();
        gpuSplineGen.shutdown();
        pathTracer.shutdown();
        mainTargets.destroy(dx12);
        uiRenderer.shutdown();
        materials.shutdown();
        renderer.shutdown();
        mainWin.destroy();
        dx12.shutdown();
        return 0;
    }

    // Optional --ai-script=<path.json> automated frameAI execution!
    if (!aiScriptPath.empty()) {
        std::ifstream sf(aiScriptPath, std::ios::binary);
        if (sf.is_open()) {
            std::string req((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
            if (req.size() >= 3u &&
                static_cast<u8>(req[0]) == 0xEFu &&
                static_cast<u8>(req[1]) == 0xBBu &&
                static_cast<u8>(req[2]) == 0xBFu) {
                req.erase(0, 3u);
            }
            const std::string resp = editor::executeFrameAiJson(req, cmdBus, scene);
            scene.setSurfaceClonerMeshes(assets.canonical);
            scene.evaluateHierarchy(jobs);
            if (scene.hasCadGenerators()) {
                std::vector<u32> reb;
                if (scene.evaluateCadGenerators(assets.canonical, reb, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                    for (u32 mi : reb) {
                        if (mi < assets.meshlets.size()) assets.rebuildMesh(mi);
                    }
                    scene.evaluateHierarchy(jobs);
                }
            }
            if (assets.meshlets.size() > assets.canonical.size()) {
                assets.meshlets.resize(assets.canonical.size());
                assets.spheres.resize(assets.canonical.size());
            }
            while (assets.meshlets.size() < assets.canonical.size()) {
                const u32 idx = static_cast<u32>(assets.meshlets.size());
                assets.spheres.push_back(assets.canonical[idx].sphere);
                assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
            }
            for (u32 mi = 0; mi < static_cast<u32>(assets.canonical.size()); ++mi) {
                assets.rebuildMesh(mi);
            }
            gpuMeshesDirty = true;
            if (openFilePath.empty() && !aiExitAfterRun && scene.count() > 0u) {
                frameAllPanes(scene, panes);
            }
            std::printf("[frameAI] %s\n", resp.c_str());
        } else {
            std::fprintf(stderr, "[frameAI] Failed to open script: %s\n", pathToUtf8(aiScriptPath).c_str());
        }
        if (aiExitAfterRun) {
            dx12.waitIdle();
            quadPatchSolver.shutdown();
            gpuSplineGen.shutdown();
            pathTracer.shutdown();
            mainTargets.destroy(dx12);
            uiRenderer.shutdown();
            materials.shutdown();
            renderer.shutdown();
            mainWin.destroy();
            dx12.shutdown();
            return 0;
        }
    }

    if (selectFirst && scene.count() > 0) {
        cmdBus.dispatch("scene.selectMany", {{"entities", std::vector<EntityId>{scene.entityIds()[0]}}, {"mode", std::string("replace")}});
    }

    std::vector<GpuInstanceData> cpuInstances;
    std::vector<u32>             dirtySlots;
    std::vector<GpuSceneLight>   gpuLights;

    bool  mainRightZoomAnchorValid = false;
    Vec3d mainRightZoomAnchor{};
    Vec2f mainRightZoomAnchorPx{};
    OrbitDragAnchor       mainOrbitAnchor{};
    f64                   mainOrbitAccumDx        = 0.0;
    f64                   mainOrbitAccumDy        = 0.0;
    bool                  mainLookAroundActive    = false;
    bool                  mainViewportPressOwned  = false;
    render::PickResultCpu mainPressPick{};
    bool                  mainPressPickValid      = false;
    Vec3d                 mainPressPickWorld{};
    bool                  mainPressPickHasWorld   = false;
    bool  marqueeAddLatched    = false;
    bool  marqueeToggleLatched = false;

    ui::EditorUiState uiState{};
    const bool hasCliShadeBoot = initialRenderI || initialRenderW || initialRender || initialIso ||
                                 initialWireSolid || initialWireOnly || initialSolid;
    if (initialRenderI)       uiState.shadingMode = render::ShadingMode::RenderIsoparms;
    else if (initialRenderW)  uiState.shadingMode = render::ShadingMode::RenderWire;
    else if (initialRender)   uiState.shadingMode = render::ShadingMode::Render;
    else if (initialIso)      uiState.shadingMode = render::ShadingMode::SolidIsoparms;
    else if (initialWireSolid) uiState.shadingMode = render::ShadingMode::SolidWire;
    else if (initialWireOnly) uiState.shadingMode = render::ShadingMode::Wireframe;
    else if (initialSolid)    uiState.shadingMode = render::ShadingMode::Solid;
    else                      uiState.shadingMode = panes[0].shadingMode;
    if (hasCliShadeBoot || (openFilePath.empty() && !exePlayerMode)) {
        for (auto& p : panes) p.shadingMode = uiState.shadingMode;
    }
    uiState.enableHiZ     = true;
    uiState.enableAutoLod = initialAutoLod;
    uiState.vsync         = !benchmarkMode && !isStandaloneShot;
    uiState.ptDenoiser    = initialDenoiser;
    uiState.dlssQuality   = initialDlssQuality;
    uiState.reflexMode    = streamline.reflexMode();
    uiState.slCaps        = streamline.caps();
    {
        const std::filesystem::path texCandidates[] = {
            std::filesystem::path("textures"),
            exeDir / "textures",
            exeDir / ".." / ".." / ".." / "textures",
            embeddedAssetsDir.empty() ? std::filesystem::path{} : (embeddedAssetsDir / "textures"),
            std::filesystem::path("c:/Framge_gimini/textures"),
        };
        for (const auto& tc : texCandidates) {
            if (!tc.empty() && std::filesystem::is_directory(tc)) {
                uiState.texturesRootDir = tc;
                break;
            }
        }
    }
    editorUi.setActiveTab(initialTab);
    if (initialCurves)  editorUi.toggleTimeline();
    if (initialUv)      openOrFocusToolWindow(ui::StandaloneToolKind::UvEditor);
    if (initialControl) openOrFocusToolWindow(ui::StandaloneToolKind::SceneControl);
    syncSceneControlIfNeeded(false);
    if (initialDoc)     openOrFocusToolWindow(ui::StandaloneToolKind::Doc);
    if (initialHelp)    editorUi.toggleHelp();
    f32 userUiScale       = 1.0f;

    auto cycleDlssMode = [&]() {
        if (uiState.ptDenoiser == render::PathTracerDenoiser::AutoDlssRR && streamline.caps().dlssRRSupported) {
            switch (uiState.dlssQuality) {
            case gpu::DlssQuality::Quality:     uiState.dlssQuality = gpu::DlssQuality::DLAA; break;
            case gpu::DlssQuality::DLAA:        uiState.dlssQuality = gpu::DlssQuality::Balanced; break;
            case gpu::DlssQuality::Balanced:    uiState.dlssQuality = gpu::DlssQuality::Performance; break;
            case gpu::DlssQuality::Performance:
                uiState.ptDenoiser  = render::PathTracerDenoiser::Progressive;
                uiState.dlssQuality = gpu::DlssQuality::Off;
                break;
            default:
                uiState.dlssQuality = gpu::DlssQuality::Quality;
                break;
            }
        } else {
            if (streamline.caps().dlssRRSupported) {
                uiState.ptDenoiser  = render::PathTracerDenoiser::AutoDlssRR;
                uiState.dlssQuality = gpu::DlssQuality::Quality;
            } else if (streamline.caps().dlssSupported) {
                uiState.ptDenoiser  = render::PathTracerDenoiser::DlssSR;
                uiState.dlssQuality = (uiState.dlssQuality == gpu::DlssQuality::Off) ? gpu::DlssQuality::Quality : gpu::DlssQuality::Off;
            } else {
                uiState.ptDenoiser  = render::PathTracerDenoiser::Progressive;
                uiState.dlssQuality = gpu::DlssQuality::Off;
            }
        }
        pathTracer.resetAccumulation();
    };

    auto updatePaneRects = [&]() {
        const u32 W = mainWin.width();
        const u32 H = mainWin.height();
        const Vec4f vpRect = editorUi.viewportRectPx(W, H, uiState.effUiScale, hideUi);
        const u32 vpW = static_cast<u32>(std::max(1.0f, vpRect.z - vpRect.x));
        const u32 vpH = static_cast<u32>(std::max(1.0f, vpRect.w - vpRect.y));
        if (!quadView) {
            for (u32 i = 0; i < 4; ++i) {
                panes[i].rectPx = vpRect;
                uiState.panes[i] = {vpRect, panes[i].cam.viewKind(), i == activePaneIdx};
            }
            if (vpW < W || vpH < H) {
                if (panes[activePaneIdx].targets.width != vpW || panes[activePaneIdx].targets.height != vpH) {
                    panes[activePaneIdx].targets.resize(dx12, vpW, vpH);
                }
            }
            uiState.activePaneClipPx = panes[activePaneIdx].rectPx;
            return;
        }
        const u32 halfW = std::max(vpW / 2u, 1u);
        const u32 halfH = std::max(vpH / 2u, 1u);
        const f32 x0 = vpRect.x, y0 = vpRect.y;
        const f32 xm = x0 + static_cast<f32>(halfW);
        const f32 ym = y0 + static_cast<f32>(halfH);
        const f32 x1 = x0 + static_cast<f32>(vpW);
        const f32 y1 = y0 + static_cast<f32>(vpH);
        const std::array<Vec4f, 4> rects = {{
            {x0, y0, xm, ym},
            {xm, y0, x1, ym},
            {x0, ym, xm, y1},
            {xm, ym, x1, y1},
        }};
        for (u32 i = 0; i < 4; ++i) {
            panes[i].rectPx = rects[i];
            const u32 pw = static_cast<u32>(std::max(1.0f, rects[i].z - rects[i].x));
            const u32 ph = static_cast<u32>(std::max(1.0f, rects[i].w - rects[i].y));
            if (panes[i].targets.width != pw || panes[i].targets.height != ph) {
                panes[i].targets.resize(dx12, pw, ph);
            }
            uiState.panes[i] = {rects[i], panes[i].cam.viewKind(), i == activePaneIdx};
        }
        uiState.activePaneClipPx = panes[activePaneIdx].rectPx;
    };

    auto paneIndexAt = [&](f32 mx, f32 my) -> u32 {
        if (!quadView) return activePaneIdx;
        const Vec4f vpRect = editorUi.viewportRectPx(mainWin.width(), mainWin.height(), uiState.effUiScale, hideUi);
        const f32 halfW = vpRect.x + std::max(1.0f, vpRect.z - vpRect.x) * 0.5f;
        const f32 halfH = vpRect.y + std::max(1.0f, vpRect.w - vpRect.y) * 0.5f;
        const u32 col = (mx >= halfW) ? 1u : 0u;
        const u32 row = (my >= halfH) ? 1u : 0u;
        return row * 2u + col;
    };

    auto localMouseInPane = [&](u32 pIdx, f32 mx, f32 my, f32& outLx, f32& outLy, u32& outW, u32& outH) {
        const Vec4f r = panes[pIdx].rectPx;
        outLx = mx - r.x;
        outLy = my - r.y;
        outW  = static_cast<u32>(std::max(1.0f, r.z - r.x));
        outH  = static_cast<u32>(std::max(1.0f, r.w - r.y));
    };

    bool  marqueeDragging = false;
    Vec4f marqueeRectPx{};

    u64 frameCounter        = 0;
    u64 lastMeshPaletteRev  = scene.meshPaletteRevision();
    u64 lastBoundsFlashSelRev = selectFirst ? 0ull : scene.selectionRevision();
    f64 boundsFlashStartSec = -1.0;
    auto triggerBoundsFlash = [&]() {
        if (!benchmarkMode && editMode == mesh_edit::EditMode::Object && scene.selectedCount() > 0u) {
            boundsFlashStartSec = Clock::nowSeconds();
        } else {
            boundsFlashStartSec = -1.0;
        }
    };
    auto currentBoundsFlashAlpha = [&](f64 nowSec) -> u8 {
        if (boundsFlashStartSec < 0.0 || editMode != mesh_edit::EditMode::Object || scene.selectedCount() == 0u) return 0u;
        constexpr f64 kFlashDurSec = 0.35; // Exact index.html .35s ease-out frame-bounds-flash
        const f64 t = (nowSec - boundsFlashStartSec) / kFlashDurSec;
        if (t < 0.0 || t >= 1.0) {
            boundsFlashStartSec = -1.0;
            return 0u;
        }
        const f32 remain  = static_cast<f32>(1.0 - t);
        const f32 opacity = remain * remain; // Smooth ease-out fade from 1 -> 0
        return static_cast<u8>(std::clamp(std::lround(opacity * 255.0f), 0l, 255l));
    };
    f64 lastTimeMs          = Clock::nowMs();
    f64 benchGpuSum         = 0.0;
    f64 benchCpuSum         = 0.0;
    u32 benchSamples        = 0;

    // P1-06: Serialize Undo/Redo behind any in-flight interactive gesture or modal tool!
    auto admitHistoryBarrier = [&]() {
        if (splineDragToolMode != 0 && splineDragToolEntity.isValid()) {
            scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
            splineDragToolMode = 0u;
        }
        if (meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive) {
            cancelPolygonTools();
        }
        if (splineLineCutActive) {
            splineLineCutActive   = false;
            splineLineCutHasStart = false;
        }
        if (motionKeyDragging) {
            scene.animation().tracksMut() = motionKeyBeforeTracks;
            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
            motionKeyDragging  = false;
            motionKeyDragMoved = false;
            motionKeyDragPart  = 0u;
            motionKeyBeforeTracks.clear();
        }
        if (morphSolveDragActive) {
            if (morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                if (auto* mt = scene.morphTag(morphSolveDragOwner)) {
                    *mt = morphSolveDragBefore;
                    scene.markCadDirty();
                }
            }
            morphSolveDragActive = false;
            morphSolveDragOwner  = EntityId::invalid();
        }
        if (splineDirectDragActive && splineDirectDragEntity.isValid() && scene.isAlive(splineDirectDragEntity)) {
            scene.setSplineData(splineDirectDragEntity, splineDirectDragBefore, false);
            splineDirectDragActive   = false;
            splineDirectDragModified = false;
            splineDirectDragEntity   = EntityId::invalid();
        }
        if (splineDrawHasPendingUndo && !splineDrawPendingWasDraft &&
            splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
            scene.setSplineData(splineDrawEntity, splineDrawUndoBefore, false);
            splineDrawHasPendingUndo = false;
        }
        splineDrawDraggingH     = false;
        splineDrawHasPendingOut = false;
        if (gizmo.isSplineDragging()) {
            gizmo.cancelSplineDrag(scene, &splineSel);
            if (splinePartialDragActive) { splinePartialDragActive = false; scene.markCadDirty(); }
            gizmoOwnerWindowId = 0u;
        } else if (gizmo.isComponentDragging()) {
            EntityId ow{}; u32 mi = kInvalidU32;
            if (ensureComponentTopology(ow, mi)) {
                gizmo.cancelComponentDrag(assets.canonical[mi], &compSel);
                assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
                compTopoDirty  = true;
            }
            gizmoOwnerWindowId = 0u;
        } else if (gizmo.isDragging()) {
            gizmo.cancelDrag(scene);
            gizmoOwnerWindowId = 0u;
        }
        marqueeDragging = false;
        for (auto& dw : detachedWindows) {
            dw.marqueeDragging = false;
            dw.stackPicker.reset();
        }
        stackPicker.reset();
        gizmo.clearHover();
        gizmo.resetOrthoQuantStep();
        editorUi.cancelActiveInteractions(scene, cmdBus, gizmo, assets.canonical, &compSel);
    };

    // Zero-stall batched sub-range MegaVertices + MegaMeshlets upload + ComputeQueue DXR BLAS refit
    // for interactive SplinePatch edits, component/morph deformations, and spline physics / point-deform animations!
    auto updateDeformedMeshesFast = [&](std::span<const u32> meshIndices) {
        if (meshIndices.empty()) return;
        bool anyCurvatureView = false;
        for (const auto& p : panes) {
            if (p.shadingMode == render::ShadingMode::Curvature) { anyCurvatureView = true; break; }
        }
        if (!anyCurvatureView) {
            for (const auto& dw : detachedWindows) {
                for (const auto& p : dw.panes) {
                    if (p.shadingMode == render::ShadingMode::Curvature) { anyCurvatureView = true; break; }
                }
                if (anyCurvatureView) break;
            }
        }

        std::vector<u32> fastUpdated;
        fastUpdated.reserve(meshIndices.size());

        for (u32 mi : meshIndices) {
            if (mi >= assets.canonical.size()) continue;
            const auto& cm = assets.canonical[mi];
            assets.spheres[mi] = cm.sphere;
            bool meshHasCurvTag = false;
            for (u32 s = 0; s < scene.count(); ++s) {
                if (scene.meshIndices()[s] == mi) {
                    const EntityId eid = scene.entityIds()[s];
                    scene.setMeshIndex(eid, mi, cm.sphere);
                    if (!meshHasCurvTag && scene.curvatureTag(eid) != nullptr) meshHasCurvTag = true;
                }
            }
            bool fastOk = false;
            if (!gpuMeshesDirty && mi < assets.meshlets.size() && mi < renderer.meshVertexBases().size()) {
                auto& ml = assets.meshlets[mi];
                const bool recomputeCurv = anyCurvatureView || meshHasCurvTag;
                if (updateMeshletVerticesAndBoundsInPlace(cm, ml, recomputeCurv) &&
                    renderer.updateMeshVerticesInPlace(mi, ml, true, true)) {
                    fastOk = true;
                    fastUpdated.push_back(mi);
                }
            }
            if (!fastOk) {
                assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
            }
        }

        if (!gpuMeshesDirty && pathTracer.isSupported() && !dxrBlasDirty) {
            for (u32 mi : fastUpdated) {
                const auto& ml = assets.meshlets[mi];
                if (ml.vertices.empty()) continue;
                const D3D12_GPU_VIRTUAL_ADDRESS va =
                    renderer.verticesBuf().gpuAddress() +
                    static_cast<u64>(renderer.meshVertexBases()[mi]) * sizeof(GpuVertex);
                if (!pathTracer.refitMeshBlas(mi, va, static_cast<u32>(ml.vertices.size()))) {
                    dxrBlasDirty = true;
                    break;
                }
            }
        }
    };

    struct WorldLinesFrameCache {
        u64 cadRev = 0, structRev = 0, transRev = 0, visRev = 0, selRev = 0, splineSelHash = 0;
        EntityId splineOwner = EntityId::invalid();
        Vec3d gpuOrigin{0.0, 0.0, 0.0};
        bool valid = false;
        std::vector<std::pair<render::ShadingMode, std::vector<render::WorldLineVertex>>> byMode;
    } worldLinesCache{};
    f64 lastViewportNavSec = -10.0;

    auto clearEntityUvTagWithUndo = [&](EntityId target) {
        if (!target.isValid() || !scene.isAlive(target)) return;
        const u32 mi = scene.meshIndices()[scene.toDense(target)];
        if (mi >= assets.canonical.size()) return;
        auto& cm = assets.canonical[mi];
        if (!cm.hasAuthoredUv && cm.uvs.empty()) return;
        CanonicalMesh before = cm;
        cm.hasAuthoredUv = false;
        cm.uvs.clear();
        commitMeshMutationWithUndo(mi, std::move(before), "Remove UV Tag");
        statusBanner = "Removed UV tag";
    };

    auto applyEditModeSwitch = [&](mesh_edit::EditMode nextMode) {
        const mesh_edit::EditMode prevMode = editMode;
        cancelPolygonTools();
        if (prevMode == mesh_edit::EditMode::Edge && nextMode == mesh_edit::EditMode::Vertex && !compSel.edges.empty()) {
            // Canonical HTML OP-10.01: Edge -> Vertex mode switch converts selected edges to their endpoint vertices!
            std::vector<u32> verts;
            verts.reserve(compSel.edges.size() * 2u);
            for (const auto& e : compSel.edges) {
                verts.push_back(e.a);
                verts.push_back(e.b);
            }
            std::sort(verts.begin(), verts.end());
            verts.erase(std::unique(verts.begin(), verts.end()), verts.end());
            compSel.edges.clear();
            compSel.faces.clear();
            compSel.vertices = std::move(verts);
        } else {
            compSel.clear();
        }
        splineSel.clear();
        selectedPatchCells.clear();
        editMode      = nextMode;
        compTopoDirty = true;
        gizmo.clearHover();
        gizmo.clearTempComponentPivot();
        statusBanner  = std::string("Mode: ") + mesh_edit::editModeLabel(editMode);
    };

    struct FrozenMaterialClipboard {
        MaterialRecord                  mat{};
        std::vector<TextureAssetRecord> textures;
    };
    std::optional<FrozenMaterialClipboard> materialClipboard;
    auto handleViewportShortcut = [&](const gpu::WindowInputState& kin,
                                      ViewportCamera& targetCam,
                                      u32 targetViewH,
                                      bool& targetQuadView,
                                      bool isMainWindow,
                                      bool viewportHovered,
                                      f32 targetLx = -1.0f,
                                      f32 targetLy = -1.0f,
                                      u32 targetViewW = 0u,
                                      f32 targetDpi = 0.0f) {
        (void)targetQuadView;
        if (kin.keyReleased == 'P' || kin.keyReleased == 'L') {
            gizmo.onPivotKeyUp(Clock::nowSeconds());
        }
        if (kin.keyPressed == 0u) return;

        if (exePlayerMode) {
            if ((kin.keyPressedAlt && !kin.keyPressedCtrl && !kin.keyPressedMeta && kin.keyPressed == VK_RETURN) ||
                (!kin.keyPressedCtrl && !kin.keyPressedMeta && !kin.keyPressedAlt && kin.keyPressed == VK_F11)) {
                if (isMainWindow) {
                    mainWin.toggleFullscreen();
                    syncSceneControlViewportMetrics();
                }
            } else if (!kin.keyPressedCtrl && !kin.keyPressedMeta && !kin.keyPressedAlt && kin.keyPressed == VK_SPACE &&
                       scene.animation().hasTracks()) {
                statusBanner = cmdBus.dispatch("anim.togglePlay").message;
            }
            return;
        }

        const bool isModOnly = (kin.keyPressed == VK_CONTROL || kin.keyPressed == VK_SHIFT ||
                                kin.keyPressed == VK_MENU || kin.keyPressed == VK_LWIN || kin.keyPressed == VK_RWIN ||
                                kin.keyPressed == VK_LCONTROL || kin.keyPressed == VK_RCONTROL ||
                                kin.keyPressed == VK_LSHIFT || kin.keyPressed == VK_RSHIFT ||
                                kin.keyPressed == VK_LMENU || kin.keyPressed == VK_RMENU);
        const bool isHistoryKey = kin.keyPressedCtrl && (kin.keyPressed == 'Z' || kin.keyPressed == 'Y');
        if (!isModOnly && kin.keyPressed != VK_RETURN && kin.keyPressed != VK_ESCAPE && kin.keyPressed != VK_F1 && !isHistoryKey &&
            !((meshLineCutActive || splineLineCutActive) && kin.keyPressed == 'V')) {
            cancelPolygonTools();
            splineLineCutActive   = false;
            splineLineCutHasStart = false;
        }

        if (kin.keyPressedCtrl && kin.keyPressedAlt && kin.keyPressed == 'S') {
            saveIncrementalHash();
            return;
        }
        if (kin.keyPressedAlt && !kin.keyPressedCtrl && !kin.keyPressedShift && kin.keyPressed == 'G') {
            statusBanner = cmdBus.dispatch("scene.group", {{"ids", scene.selectedRoots()}}).message;
            editorUi.scrollToSelected(scene);
            return;
        }
        const bool shortcutCtrl  = kin.keyPressedCtrl && !kin.keyPressedAlt;
        const bool shortcutShift = kin.keyPressedShift;
        if (shortcutCtrl && kin.keyPressed == 'Z') {
            admitHistoryBarrier();
            if (shortcutShift) cmdBus.dispatch("history.redo");
            else               cmdBus.dispatch("history.undo");
            compTopoDirty = true;
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'Y') {
            admitHistoryBarrier();
            cmdBus.dispatch("history.redo");
            compTopoDirty = true;
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'O') {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, false)) {
                cmdBus.dispatch("file.open", {{"path", chosen.string()}});
            }
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'S') {
            if (!currentFilePath.empty() && lowerExtension(currentFilePath) == ".hash") {
                if (exportSceneFile(currentFilePath)) editorUi.showToast("Saved " + currentFilePath.filename().string());
            } else {
                std::filesystem::path chosen;
                const std::wstring defName = currentFilePath.empty() ? L"scene.hash" : (currentFilePath.stem().wstring() + L".hash");
                if (gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) {
                    cmdBus.dispatch("file.saveHash", {{"path", chosen.string()}});
                    editorUi.showToast("Saved " + chosen.filename().string());
                }
            }
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'A') {
            if (isMainWindow && editorUi.isHoveringCurves(kin.mouseX, kin.mouseY)) return;
            if (viewportHovered && editMode != mesh_edit::EditMode::Object) {
                if (const EntityId sid = syncSplineSelOwner(); sid.isValid()) {
                    if (const auto* sd = scene.splineData(sid)) {
                        const auto& cage = sd->cage;
                        splineSel.clear();
                        if (editMode == mesh_edit::EditMode::Vertex) {
                            for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) splineSel.selectVertex(vi, true, false);
                        } else {
                            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) splineSel.selectSegment(si, true, false);
                        }
                        statusBanner = "Selected all spline controls";
                        return;
                    }
                }
                EntityId owner{}; u32 mIdx = kInvalidU32;
                if (ensureComponentTopology(owner, mIdx)) {
                    compSel.clear();
                    if (editMode == mesh_edit::EditMode::Vertex) {
                        for (u32 v = 0; v < compTopo.logicalVertexCount(); ++v) compSel.vertices.push_back(v);
                    } else if (editMode == mesh_edit::EditMode::Edge) {
                        compSel.edges = compTopo.uniqueEdges;
                    } else if (editMode == mesh_edit::EditMode::Polygon) {
                        const u32 tc = static_cast<u32>(assets.canonical[mIdx].indices.size() / 3u);
                        for (u32 t = 0; t < tc; ++t) compSel.faces.push_back(t);
                    }
                    statusBanner = "Selected all components";
                    return;
                }
            }
            scene.setSelection(scene.entityIds());
            statusBanner = "Selected " + std::to_string(scene.selectedCount()) + " object(s)";
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'D') {
            if (isMainWindow && editorUi.isHoveringMaterials(kin.mouseX, kin.mouseY)) {
                if (editorUi.activeMaterialIndex() < scene.materials().size()) {
                    const u32 ni = scene.duplicateMaterialWithUndo(editorUi.activeMaterialIndex());
                    if (ni != kInvalidU32) editorUi.setActiveMaterialIndex(ni);
                }
                return;
            }
            auto r = cmdBus.dispatch("scene.duplicate", {{"ids", scene.selectedRoots()}});
            statusBanner = r.message;
            editorUi.scrollToSelected(scene);
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'C') {
            if (isMainWindow && editorUi.isHoveringMaterials(kin.mouseX, kin.mouseY)) {
                if (editorUi.activeMaterialIndex() < scene.materials().size()) {
                    FrozenMaterialClipboard clip{};
                    clip.mat = scene.materials()[editorUi.activeMaterialIndex()];
                    for (u32 s = 0; s < kMapSlotCount; ++s) {
                        const u32 aIdx = clip.mat.mapAssets[s];
                        if (aIdx < scene.textureAssets().size()) {
                            const auto& rec = scene.textureAssets()[aIdx];
                            clip.mat.mapGuids[s] = rec.uid;
                            bool dup = false;
                            for (const auto& ex : clip.textures) if (ex.uid == rec.uid) { dup = true; break; }
                            if (!dup) clip.textures.push_back(rec);
                        }
                    }
                    materialClipboard = std::move(clip);
                    statusBanner = "Copied material";
                }
                return;
            }
            auto r = cmdBus.dispatch("scene.copy");
            statusBanner = r.message;
            return;
        }
        if (shortcutCtrl && kin.keyPressed == 'V') {
            if (isMainWindow && editorUi.isHoveringMaterials(kin.mouseX, kin.mouseY)) {
                if (materialClipboard.has_value()) {
                    MaterialRecord cp = materialClipboard->mat;
                    cp.uid = Guid128{};
                    for (u32 s = 0; s < kMapSlotCount; ++s) {
                        if (!cp.mapGuids[s].isValid()) { cp.mapAssets[s] = kInvalidU32; continue; }
                        u32 found = kInvalidU32;
                        for (u32 ti = 0; ti < static_cast<u32>(scene.textureAssets().size()); ++ti) {
                            if (scene.textureAssets()[ti].uid == cp.mapGuids[s]) { found = ti; break; }
                        }
                        if (found == kInvalidU32) {
                            for (const auto& frozenRec : materialClipboard->textures) {
                                if (frozenRec.uid == cp.mapGuids[s]) {
                                    found = scene.addTextureAsset(frozenRec);
                                    break;
                                }
                            }
                        }
                        cp.mapAssets[s] = found;
                    }
                    const u32 ni = scene.addMaterialWithUndo(std::move(cp));
                    editorUi.setActiveMaterialIndex(ni);
                    statusBanner = "Pasted material";
                }
                return;
            }
            auto r = cmdBus.dispatch("scene.paste");
            statusBanner = r.message;
            editorUi.scrollToSelected(scene);
            return;
        }

        if (kin.keyPressedAlt && !kin.keyPressedCtrl && !kin.keyPressedMeta && kin.keyPressed == VK_RETURN) {
            if (isMainWindow) mainWin.toggleFullscreen();
            return;
        }

        if (!kin.keyPressedCtrl && !kin.keyPressedMeta && !kin.keyPressedAlt) {
            switch (kin.keyPressed) {
            case VK_F1: editorUi.toggleHelp(); break;
            case VK_F2: editorUi.beginRenameSelectedEntity(scene); break;
            case VK_F11: if (isMainWindow) mainWin.toggleFullscreen(); break;
            case '1':
                applyEditModeSwitch(editMode == mesh_edit::EditMode::Vertex ? mesh_edit::EditMode::Object : mesh_edit::EditMode::Vertex);
                break;
            case '2':
                applyEditModeSwitch(editMode == mesh_edit::EditMode::Edge ? mesh_edit::EditMode::Object : mesh_edit::EditMode::Edge);
                break;
            case '3':
                applyEditModeSwitch(editMode == mesh_edit::EditMode::Polygon ? mesh_edit::EditMode::Object : mesh_edit::EditMode::Polygon);
                break;
            case 'E':
                if (!gizmo.isDragging()) { gizmo.setLastGizmoOp(editor::GizmoOp::Move); statusBanner = "Gizmo: Move"; }
                break;
            case 'R':
                if (!gizmo.isDragging()) { gizmo.setLastGizmoOp(editor::GizmoOp::Rotate); statusBanner = "Gizmo: Rotate"; }
                break;
            case 'T':
                if (!gizmo.isDragging()) { gizmo.setLastGizmoOp(editor::GizmoOp::Scale); statusBanner = "Gizmo: Scale"; }
                break;
            case 'I':
                if (editMode != mesh_edit::EditMode::Object) performMeshInvertSelection();
                break;
            case 'U':
                if (editMode != mesh_edit::EditMode::Object) {
                    if (!isMainWindow && targetViewW > 0u) {
                        performMeshSelectIsland(&targetCam, targetLx, targetLy, targetViewW, targetViewH, targetDpi, kin.keyPressedShift);
                    } else {
                        performMeshSelectIsland(nullptr, -1.0f, -1.0f, 0u, 0u, 0.0f, kin.keyPressedShift);
                    }
                }
                break;
            case 'F': {
                const EntityId sel = scene.selectedEntity();
                if (sel.isValid() && scene.isAlive(sel)) {
                    const EntityKind sk = scene.kinds()[scene.toDense(sel)];
                    if (sk == EntityKind::Spline || sk == EntityKind::ParamSpline || sk == EntityKind::SplinePatch) {
                        frameSelectionOrScene(scene, targetCam);
                    }
                }
                break;
            }
            case 'C': performConnectOrMakeEditable(); break;
            case 'W':
                gizmo.toggleCoordSpace();
                statusBanner = (gizmo.coordSpace() == editor::CoordSpace::World) ? "World Coordinates" : "Object Coordinates";
                break;
            case 'P':
            case 'L': gizmo.onPivotKeyDown(Clock::nowSeconds()); break;
            case 'Q': gizmo.toggleQuantize(); statusBanner = gizmo.quantizeEnabled() ? "Quantize (Q) ON" : "Quantize OFF"; break;
            case 'S': gizmo.toggleSnap();     statusBanner = gizmo.snapEnabled() ? "Vertex/Grid Snap (S) ON" : "Snap OFF"; break;
            case 'Z':
                if (kin.keyPressedBareZ &&
                    !(isMainWindow && activePaneIdx == 0u && lookThroughCamera && scene.isCameraNavigationOwnedByAnimation(activeCameraEntity))) {
                    frameSelectionOrScene(scene, targetCam);
                    if (isMainWindow && activePaneIdx == 0u && lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity)) {
                        syncCameraEntityFromViewport(activeCameraEntity, targetCam, false);
                    }
                }
                break;
            case 'V':
                if (meshLineCutActive || splineLineCutActive) {
                    meshLineCutVisibleOnly = !meshLineCutVisibleOnly;
                    statusBanner = meshLineCutVisibleOnly ? "Line Cut: Visible Only ON" : "Line Cut: Cut Through (All Faces)";
                }
                break;
            case VK_RETURN:
                if (meshLineCutActive) {
                    commitMeshLineCut();
                } else if (splineDrawActive) {
                    if (splineDrawIsDraft && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                        scene.destroyEntity(splineDrawEntity);
                        splineSel.clear();
                    }
                    splineDrawActive        = false;
                    splineDrawDraggingH     = false;
                    splineDrawHasPendingOut = false;
                    splineDrawIsDraft       = false;
                    splineDrawEntity        = EntityId::invalid();
                    splineDrawLastVert      = kInvalidU32;
                    statusBanner            = "Finished Spline Draw";
                } else if (splineDragToolMode != 0 && splineDragToolEntity.isValid()) {
                    if (std::abs(splineDragToolVal) > 1e-5) {
                        if (const auto* cur = scene.splineData(splineDragToolEntity)) {
                            SplineNodeData after = *cur;
                            scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                            scene.setSplineData(splineDragToolEntity, after, true);
                        }
                        if (splineDragToolMode == 2u) splineSel.clear();
                        statusBanner = "Applied interactive spline tool";
                    } else {
                        scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                        statusBanner = "Cancelled spline tool (0)";
                    }
                    splineDragToolMode = 0u;
                }
                break;
            case VK_SPACE:
                if (isMainWindow && editorUi.isHoveringCurves(kin.mouseX, kin.mouseY)) break;
                if (editorUi.isMenuOpen() || editorUi.isHelpVisible()) break;
                statusBanner = cmdBus.dispatch("anim.togglePlay").message;
                break;
            case VK_BACK:
            case VK_DELETE:
                if (isMainWindow && editorUi.isHoveringCurves(kin.mouseX, kin.mouseY)) break;
                if (isMainWindow && editorUi.isHoveringMaterials(kin.mouseX, kin.mouseY)) {
                    std::vector<u32> delIds;
                    for (u32 sm : editorUi.selectedMaterials()) {
                        if (sm < scene.materials().size() && !scene.isDefaultMaterial(sm)) delIds.push_back(sm);
                    }
                    if (delIds.empty()) {
                        const u32 mi = editorUi.activeMaterialIndex();
                        if (mi < scene.materials().size() && !scene.isDefaultMaterial(mi)) delIds.push_back(mi);
                    }
                    if (scene.deleteMaterialsBatchWithUndo(delIds)) {
                        editorUi.setSelectedMaterials({});
                        if (editorUi.activeMaterialIndex() >= scene.materials().size()) editorUi.setActiveMaterialIndex(0u);
                        statusBanner = delIds.size() > 1u ? ("Deleted " + std::to_string(delIds.size()) + " materials") : "Deleted material";
                    }
                    break;
                }
                {
                    ui::EditorHostEvent tagEv = ui::EditorHostEvent::None;
                    if (editorUi.deleteSelectedTag(scene, &tagEv)) {
                        if (tagEv == ui::EditorHostEvent::ClearEntityUvTag) {
                            clearEntityUvTagWithUndo(editorUi.pendingUvClearEntity());
                        } else {
                            statusBanner = "Removed tag";
                        }
                    } else if (viewportHovered && editMode != mesh_edit::EditMode::Object) {
                        // In component mode over viewport: delete selected components if any; otherwise delete selected object(s)!
                        if (syncSplineSelOwner().isValid() && !splineSel.empty()) {
                            performSplineDeleteSel();
                        } else {
                            EntityId ow{}; u32 mi = kInvalidU32;
                            if (ensureComponentTopology(ow, mi) && !compSel.empty(editMode)) {
                                performComponentDelete();
                            } else {
                                auto r = cmdBus.dispatch("scene.deleteSelected");
                                statusBanner = r.message;
                            }
                        }
                    } else {
                        auto r = cmdBus.dispatch("scene.deleteSelected");
                        statusBanner = r.message;
                    }
                }
                break;
            case VK_LEFT:
            case VK_RIGHT:
            case VK_UP:
            case VK_DOWN:
                if (isMainWindow && editorUi.isHoveringBrowserOrCurves(kin.mouseX, kin.mouseY)) break;
                if (viewportHovered && editMode == mesh_edit::EditMode::Object &&
                    scene.selectedCount() > 0 && !gizmo.isDragging()) {
                    const auto roots = scene.selectedRoots();
                    if (roots.empty()) break;
                    Vec3d pivW{}; Mat4d gizBasis{};
                    if (!gizmo.computeFrame(scene, pivW, gizBasis)) {
                        pivW = scene.worldTransforms()[scene.toDense(roots[0])].translationVec();
                    }
                    Vec3d bMn{1e30, 1e30, 1e30}, bMx{-1e30, -1e30, -1e30};
                    for (EntityId rid : roots) {
                        for (EntityId id : scene.subtreeOf(rid)) {
                            const u32 sl = scene.toDense(id);
                            const Mat4d& wm = scene.worldTransforms()[sl];
                            const u32 mi = scene.meshIndices()[sl];
                            if (mi < assets.canonical.size() && !assets.canonical[mi].positions.empty()) {
                                const auto& b = assets.canonical[mi].bounds;
                                for (int m = 0; m < 8; ++m) {
                                    const Vec3d p = wm.transformPoint({(m & 1) ? b.max.x : b.min.x,
                                                                       (m & 2) ? b.max.y : b.min.y,
                                                                       (m & 4) ? b.max.z : b.min.z});
                                    bMn.x = std::min(bMn.x, p.x); bMn.y = std::min(bMn.y, p.y); bMn.z = std::min(bMn.z, p.z);
                                    bMx.x = std::max(bMx.x, p.x); bMx.y = std::max(bMx.y, p.y); bMx.z = std::max(bMx.z, p.z);
                                }
                            } else {
                                const Vec3d p = wm.translationVec();
                                bMn.x = std::min(bMn.x, p.x); bMn.y = std::min(bMn.y, p.y); bMn.z = std::min(bMn.z, p.z);
                                bMx.x = std::max(bMx.x, p.x); bMx.y = std::max(bMx.y, p.y); bMx.z = std::max(bMx.z, p.z);
                            }
                        }
                    }
                    const f64 maxSize = (bMn.x <= bMx.x) ? std::max({bMx.x - bMn.x, bMx.y - bMn.y, bMx.z - bMn.z, 1.0}) : 1.0;
                    const f64 qStep = gizmo.quantStepForView(targetCam, std::max(targetViewH, 1u));
                    const f64 mult  = kin.keyPressedShift ? 10.0 : 1.0;
                    const f64 step  = qStep * mult;
                    const Vec3d camR{static_cast<f64>(targetCam.right().x),   static_cast<f64>(targetCam.right().y),   static_cast<f64>(targetCam.right().z)};
                    const Vec3d camU{static_cast<f64>(targetCam.up().x),      static_cast<f64>(targetCam.up().y),      static_cast<f64>(targetCam.up().z)};
                    const Vec3d camF{static_cast<f64>(targetCam.forward().x), static_cast<f64>(targetCam.forward().y), static_cast<f64>(targetCam.forward().z)};
                    const f64 sign = (kin.keyPressed == VK_RIGHT || kin.keyPressed == VK_UP) ? 1.0 : -1.0;
                    Mat4d worldDelta = Mat4d::identity();
                    if (gizmo.lastGizmoOp() == editor::GizmoOp::Rotate) {
                        const f64 ang = sign * mult * (kPiD / 180.0);
                        worldDelta = Mat4d::mulAffine(Mat4d::translation(pivW),
                                                      Mat4d::mulAffine(Mat4d::rotationAxisAngle(camF * -1.0, ang),
                                                                       Mat4d::translation(pivW * -1.0)));
                    } else if (gizmo.lastGizmoOp() == editor::GizmoOp::Scale) {
                        if (gizmo.pivotEdit()) break;
                        const f64 factor = std::max(0.001, 1.0 + sign * step / maxSize);
                        worldDelta = Mat4d::mulAffine(Mat4d::translation(pivW),
                                                      Mat4d::mulAffine(Mat4d::scale({factor, factor, factor}),
                                                                       Mat4d::translation(pivW * -1.0)));
                    } else {
                        Vec3d dir = (kin.keyPressed == VK_LEFT)  ? (camR * -1.0)
                                  : (kin.keyPressed == VK_RIGHT) ? camR
                                  : (kin.keyPressed == VK_UP)    ? camU
                                  : (camU * -1.0);
                        worldDelta = Mat4d::translation(normalize(dir) * step);
                    }
                    TransformDeltaEntry entry{};
                    for (EntityId rid : roots) {
                        if (!scene.isAlive(rid)) continue;
                        const u32 sl = scene.toDense(rid);
                        const EntityId pid = scene.parentOf(rid);
                        const Mat4d pWorld = (pid.isValid() && scene.isAlive(pid))
                                                 ? scene.worldTransforms()[scene.toDense(pid)]
                                                 : Mat4d::identity();
                        const Mat4d wBefore = scene.worldTransforms()[sl];
                        TransformDeltaEntry::Item item{};
                        item.id           = rid;
                        item.guid         = scene.guids()[sl];
                        item.affectsPivot = gizmo.pivotEdit();
                        item.beforeLocal  = scene.localTransforms()[sl];
                        item.beforePivot  = scene.localPivots()[sl];
                        if (gizmo.pivotEdit()) {
                            const Mat4d pivBeforeW = Mat4d::mulAffine(wBefore, item.beforePivot);
                            const Mat4d pivAfterW  = Mat4d::mulAffine(worldDelta, pivBeforeW);
                            const Mat4d nextPiv    = Mat4d::mulAffine(Mat4d::inverseAffine(wBefore), pivAfterW);
                            scene.setLocalPivot(rid, nextPiv);
                            item.afterLocal = item.beforeLocal;
                            item.afterPivot = nextPiv;
                        } else {
                            const Mat4d wAfter = Mat4d::mulAffine(worldDelta, wBefore);
                            const Mat4d nextLoc = Mat4d::mulAffine(Mat4d::inverseAffine(pWorld), wAfter);
                            scene.setLocalTransform(rid, nextLoc);
                            item.afterLocal = nextLoc;
                            item.afterPivot = item.beforePivot;
                        }
                        entry.items.push_back(std::move(item));
                    }
                    if (!entry.items.empty()) {
                        scene.commitTransformDelta(std::move(entry));
                        scene.evaluateHierarchy(jobs);
                    }
                }
                break;
            case VK_ESCAPE:
                if (editorUi.isContextMenuOpen()) {
                    editorUi.closeContextMenu();
                } else if (isMainWindow && editorUi.hasActiveInteraction()) {
                    // Let EditorUi::updateAndEmit handle Escape rollback for active scrub / HSL / enum / curves / text edit!
                } else if (motionKeyDragging) {
                    scene.animation().tracksMut() = motionKeyBeforeTracks;
                    scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    motionKeyDragging      = false;
                    motionKeyDragMoved     = false;
                    motionKeyDragPart      = 0u;
                    motionKeyBeforeTracks.clear();
                    mainViewportPressOwned = false;
                    statusBanner           = "Cancelled motion path edit";
                } else if (splineDragToolMode != 0 && splineDragToolEntity.isValid()) {
                    scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                    splineDragToolMode     = 0u;
                    mainViewportPressOwned = false;
                    statusBanner           = "Cancelled spline tool";
                } else if (meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive || meshLineCutActive) {
                    cancelPolygonTools();
                    mainViewportPressOwned = false;
                    statusBanner           = "Polygon tool cancelled";
                } else if (splineDirectDragActive && splineDirectDragEntity.isValid() && scene.isAlive(splineDirectDragEntity)) {
                    scene.setSplineData(splineDirectDragEntity, splineDirectDragBefore, false);
                    splineDirectDragActive   = false;
                    splineDirectDragModified = false;
                    splineDirectDragEntity   = EntityId::invalid();
                    mainViewportPressOwned   = false;
                    statusBanner             = "Cancelled spline edit";
                } else if (splineDrawActive) {
                    if (splineDrawIsDraft && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                        scene.destroyEntity(splineDrawEntity);
                        splineSel.clear();
                    } else if (splineDrawHasPendingUndo && !splineDrawPendingWasDraft &&
                               splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                        scene.setSplineData(splineDrawEntity, splineDrawUndoBefore, false);
                    }
                    splineDrawHasPendingUndo  = false;
                    splineDrawPendingWasDraft = false;
                    splineDrawActive          = false;
                    splineDrawDraggingH       = false;
                    splineDrawHasPendingOut   = false;
                    splineDrawIsDraft         = false;
                    splineDrawEntity          = EntityId::invalid();
                    splineDrawLastVert        = kInvalidU32;
                    mainViewportPressOwned    = false;
                    statusBanner              = "Spline Draw OFF";
                } else if (splineLineCutActive) {
                    splineLineCutActive    = false;
                    splineLineCutHasStart  = false;
                    mainViewportPressOwned = false;
                    statusBanner           = "Spline Line Cut OFF";
                } else if (gizmo.isSplineDragging()) {
                    gizmo.cancelSplineDrag(scene, &splineSel);
                    if (morphSolveDragActive) {
                        if (morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                            if (auto* mt = scene.morphTag(morphSolveDragOwner)) { *mt = morphSolveDragBefore; scene.markCadDirty(); }
                        }
                        morphSolveDragActive = false;
                        morphSolveDragOwner  = EntityId::invalid();
                    }
                    if (splinePartialDragActive) {
                        splinePartialDragActive = false;
                        scene.markCadDirty();
                    }
                    gizmoOwnerWindowId     = 0u;
                    mainViewportPressOwned = false;
                } else if (gizmo.isComponentDragging()) {
                    EntityId ow{}; u32 mi = kInvalidU32;
                    if (ensureComponentTopology(ow, mi)) {
                        gizmo.cancelComponentDrag(assets.canonical[mi], &compSel);
                        if (morphSolveDragActive) {
                            if (morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                                if (auto* mt = scene.morphTag(morphSolveDragOwner)) { *mt = morphSolveDragBefore; scene.markCadDirty(); }
                            }
                            morphSolveDragActive = false;
                            morphSolveDragOwner  = EntityId::invalid();
                        }
                        assets.rebuildMesh(mi);
                        gpuMeshesDirty = true;
                        compTopoDirty  = true;
                    }
                    gizmoOwnerWindowId     = 0u;
                    mainViewportPressOwned = false;
                } else if (gizmo.isUvProjectionDragging()) {
                    const Mat4d origP = gizmo.cancelUvProjectionDrag();
                    applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, origP, uvProjDragBeforeHad, origP, false);
                    gizmoOwnerWindowId     = 0u;
                    mainViewportPressOwned = false;
                } else if (gizmo.isDragging()) {
                    gizmo.cancelDrag(scene);
                    gizmoOwnerWindowId     = 0u;
                    mainViewportPressOwned = false;
                } else if (marqueeDragging || std::any_of(detachedWindows.begin(), detachedWindows.end(), [](const auto& dw){ return dw.marqueeDragging; })) {
                    marqueeDragging        = false;
                    mainViewportPressOwned = false;
                    for (auto& dwin : detachedWindows) dwin.marqueeDragging = false;
                } else if (editorUi.isHelpVisible()) {
                    editorUi.toggleHelp();
                } else if (editorUi.isSceneControlVisible()) {
                    editorUi.toggleSceneControl();
                } else if (editorUi.isDocVisible()) {
                    editorUi.toggleDoc();
                } else if (scene.animation().timeline().playing) {
                    scene.animation().stopPlayback();
                    statusBanner = "Paused";
                } else if (softSelectionEnabled) {
                    softSelectionEnabled = false;
                    statusBanner = "Soft Selection OFF";
                } else if (!splineSel.empty()) {
                    splineSel.clear();
                    gizmo.clearHover();
                    gizmo.clearTempComponentPivot();
                } else if (editMode != mesh_edit::EditMode::Object && compSel.hasAny()) {
                    compSel.clear();
                    gizmo.clearHover();
                    gizmo.clearTempComponentPivot();
                } else {
                    cmdBus.dispatch("scene.clearSelection");
                    gizmo.clearHover();
                    gizmo.clearTempComponentPivot();
                    stackPicker.reset();
                    for (auto& dwin : detachedWindows) dwin.stackPicker.reset();
                }
                break;
            default: break;
            }
        }
    };

    while (mainWin.isOpen()) {
        mainWin.input().beginFrame();
        for (auto& dw : detachedWindows) {
            if (dw.win) dw.win->input().beginFrame();
        }
        for (auto& tw : detachedToolWindows) {
            if (tw.win) tw.win->input().beginFrame();
        }

        if (!gpu::Win32Window::pumpMessages()) break;

        mainWin.syncMouseHoverState();
        for (auto& dw : detachedWindows) {
            if (dw.win) dw.win->syncMouseHoverState();
        }
        for (auto& tw : detachedToolWindows) {
            if (tw.win) tw.win->syncMouseHoverState();
        }

        mainWin.handleResizeIfNeeded();
        if (mainWin.wasResized() && !mainWin.isMinimized()) {
            mainTargets.resize(dx12, mainWin.width(), mainWin.height());
            mainWin.clearResizedFlag();
        }
        for (size_t wi = 0; wi < detachedWindows.size();) {
            auto& dw = detachedWindows[wi];
            if (!dw.win || !dw.win->isOpen()) {
                // Drain GPU BEFORE releasing any in-flight detached viewport targets or path-tracer buffers (BUG-C031)
                dx12.waitIdle();
                if (gizmoOwnerWindowId == dw.windowId) {
                    if (gizmo.isSplineDragging()) {
                        gizmo.cancelSplineDrag(scene, &splineSel);
                        if (splinePartialDragActive) { splinePartialDragActive = false; scene.markCadDirty(); }
                    } else if (gizmo.isComponentDragging()) {
                        EntityId ow{}; u32 mi = kInvalidU32;
                        if (ensureComponentTopology(ow, mi)) {
                            gizmo.cancelComponentDrag(assets.canonical[mi], &compSel);
                            assets.rebuildMesh(mi);
                            gpuMeshesDirty = true;
                            compTopoDirty  = true;
                        }
                    } else if (gizmo.isUvProjectionDragging()) {
                    const Mat4d origP = gizmo.cancelUvProjectionDrag();
                    applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, origP, uvProjDragBeforeHad, origP, false);
                    gizmoOwnerWindowId = 0u;
                } else if (gizmo.isDragging()) {
                        gizmo.cancelDrag(scene);
                    }
                    gizmoOwnerWindowId = 0u;
                }
                if (activeViewportWindowId == dw.windowId) {
                    activeViewportWindowId = 0u;
                    scene.setSavedShadingMode(shadingModeToSavedCode(panes[activePaneIdx].shadingMode));
                }
                for (u32 pi = 0; pi < 4; ++pi) {
                    pathTracer.freeViewport(100u + dw.windowId * 4u + pi);
                    dw.panes[pi].targets.destroy(dx12);
                }
                dw.compositeTargets.destroy(dx12);
                if (dw.win) dw.win->destroy();
                detachedWindows.erase(detachedWindows.begin() + static_cast<ptrdiff_t>(wi));
                continue;
            }
            dw.win->handleResizeIfNeeded();
            if (dw.win->wasResized() && !dw.win->isMinimized()) {
                dw.compositeTargets.resize(dx12, dw.win->width(), dw.win->height());
                dw.panes[dw.activePaneIdx].targets.resize(dx12, dw.win->width(), dw.win->height());
                dw.win->clearResizedFlag();
            }
            ++wi;
        }
        for (size_t ti = 0; ti < detachedToolWindows.size();) {
            auto& tw = detachedToolWindows[ti];
            if (!tw.win || !tw.win->isOpen()) {
                if (tw.kind == ui::StandaloneToolKind::Doc) {
                    scene.documentation().sealUndoBarrier();
                    editorUi.setStandaloneDocOpen(false);
                }
                if (tw.win) tw.win->destroy();
                detachedToolWindows.erase(detachedToolWindows.begin() + static_cast<ptrdiff_t>(ti));
                continue;
            }
            if (tw.kind == ui::StandaloneToolKind::Doc && tw.win->input().focusLost) {
                scene.documentation().sealUndoBarrier();
            }
            tw.win->handleResizeIfNeeded();
            if (tw.win->wasResized()) tw.win->clearResizedFlag();
            ++ti;
        }

        bool anyDetachedVisible = false;
        for (const auto& dw : detachedWindows) {
            if (dw.win && dw.win->isOpen() && !dw.win->isMinimized() && dw.win->width() > 0 && dw.win->height() > 0) {
                anyDetachedVisible = true;
                break;
            }
        }
        if (!anyDetachedVisible) {
            for (const auto& tw : detachedToolWindows) {
                if (tw.win && tw.win->isOpen() && !tw.win->isMinimized() && tw.win->width() > 0 && tw.win->height() > 0) {
                    anyDetachedVisible = true;
                    break;
                }
            }
        }
        const bool mainMin = mainWin.isMinimized() || mainWin.width() == 0 || mainWin.height() == 0;
        if (mainMin && !anyDetachedVisible) {
            if (scene.animation().timeline().playing) scene.animation().stopPlayback();
            Sleep(16);
            continue;
        }

        uiState.osDpiScale = mainWin.dpiScale();
        uiState.effUiScale = mainWin.dpiScale() * userUiScale;
        scEffUiScale       = uiState.effUiScale;
        if (!mainMin) updatePaneRects();

        const f64 frameStartMs = Clock::nowMs();
        streamline.beginFrame(static_cast<u32>(frameCounter), !benchmarkMode && uiState.reflexMode > 0);
        const f32 dtSec = static_cast<f32>(std::clamp((frameStartMs - lastTimeMs) * 0.001, 0.0001, 0.1));
        lastTimeMs = frameStartMs;

        if (sceneControlHost.isStarted()) {
            syncSceneControlViewportMetrics();
            sceneControlHost.pump(cmdBus, scene, onScToolExecuted);
        }
        syncSceneControlIfNeeded(false);

        const auto& in = mainWin.input();
        const f64 nowActivitySec = Clock::nowSeconds();
        const bool userInteracting =
            in.leftDown || in.middleDown || in.rightDown ||
            in.leftJustPressed || in.middleJustPressed || in.rightJustPressed ||
            std::abs(in.wheelDelta) > 1e-4f || in.keyPressed != 0u ||
            !in.textInput.empty() || !in.droppedFiles.empty() ||
            gizmo.isDragging() || gizmo.isComponentDragging() || gizmo.isSplineDragging() ||
            marqueeDragging || splineDrawActive || motionKeyDragging ||
            scene.animation().timeline().playing;
        if (userInteracting) lastUserActivitySec = nowActivitySec;
        shaderPrecompiler.setIdle(!userInteracting && (nowActivitySec - lastUserActivitySec) >= 0.6);

        // Focus-loss / capture-loss cleanup (Frame contract: immediately restore authored state & release lock!)
        if (in.focusLost) {
            if (splineDragToolMode != 0 && splineDragToolEntity.isValid()) {
                scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                splineDragToolMode = 0u;
            }
            if (gizmoOwnerWindowId == 0u) {
                if (gizmo.isSplineDragging()) {
                    gizmo.cancelSplineDrag(scene, &splineSel);
                    if (morphSolveDragActive) {
                        if (morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                            if (auto* mt = scene.morphTag(morphSolveDragOwner)) { *mt = morphSolveDragBefore; scene.markCadDirty(); }
                        }
                        morphSolveDragActive = false;
                        morphSolveDragOwner  = EntityId::invalid();
                    }
                    if (splinePartialDragActive) { splinePartialDragActive = false; scene.markCadDirty(); }
                } else if (gizmo.isComponentDragging()) {
                    EntityId ow{}; u32 mi = kInvalidU32;
                    if (ensureComponentTopology(ow, mi)) {
                        gizmo.cancelComponentDrag(assets.canonical[mi], &compSel);
                        if (morphSolveDragActive) {
                            if (morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                                if (auto* mt = scene.morphTag(morphSolveDragOwner)) { *mt = morphSolveDragBefore; scene.markCadDirty(); }
                            }
                            morphSolveDragActive = false;
                            morphSolveDragOwner  = EntityId::invalid();
                        }
                        assets.rebuildMesh(mi);
                        gpuMeshesDirty = true;
                        compTopoDirty  = true;
                    }
                } else if (gizmo.isUvProjectionDragging()) {
                    const Mat4d origP = gizmo.cancelUvProjectionDrag();
                    applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, origP, uvProjDragBeforeHad, origP, false);
                    gizmoOwnerWindowId = 0u;
                } else if (gizmo.isDragging()) {
                    gizmo.cancelDrag(scene);
                }
            }
            if (splineDrawHasPendingUndo && !splineDrawPendingWasDraft &&
                splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                scene.setSplineData(splineDrawEntity, splineDrawUndoBefore, false);
                splineDrawHasPendingUndo = false;
            }
            if (lookThroughNavActive && lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity)) {
                syncCameraEntityFromViewport(activeCameraEntity, panes[activePaneIdx].cam, false);
                lookThroughNavActive = false;
            }
            marqueeDragging        = false;
            if (motionKeyDragging) {
                scene.animation().tracksMut() = motionKeyBeforeTracks;
                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                motionKeyDragging = false;
                motionKeyDragPart = 0u;
                motionKeyBeforeTracks.clear();
            }
            if (splineDirectDragActive && splineDirectDragEntity.isValid() && scene.isAlive(splineDirectDragEntity)) {
                scene.setSplineData(splineDirectDragEntity, splineDirectDragBefore, false);
                splineDirectDragActive   = false;
                splineDirectDragModified = false;
                splineDirectDragEntity   = EntityId::invalid();
            }
            splineDrawDraggingH     = false;
            splineDrawHasPendingOut = false;
            meshLineCutDragging     = false;
            meshBridgeDragging      = false;
            meshCompHover.clear();
            splineCtrlHover.clear();
            mainViewportPressOwned = false;
            mainOrbitAnchor.valid  = false;
            mainPressPickValid     = false;
            mainPressPickHasWorld  = false;
            gizmo.clearHover();
            scene.setHovered(EntityId::invalid());
            editorUi.cancelActiveInteractions(scene, cmdBus, gizmo, assets.canonical, &compSel);
        }

        if (!mainMin) {
        // Handle Drag-and-Drop files onto the Win32 window:
        // Route image files directly to map slots / Textures tab / Browser row / Viewport / Camera HDRI!
        if (!in.droppedFiles.empty() && !benchmarkMode && !exePlayerMode) {
            auto isImageExt = [](const std::string& ext) {
                return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
                       ext == ".bmp" || ext == ".tga" || ext == ".tif" || ext == ".tiff" || ext == ".hdr";
            };
            bool allImages = true;
            for (const auto& fp : in.droppedFiles) {
                if (!isImageExt(lowerExtension(fp))) { allImages = false; break; }
            }
            const f32 dropX = (in.dropPosX > 0.0f || in.dropPosY > 0.0f) ? in.dropPosX : (static_cast<f32>(mainWin.width()) * 0.5f);
            const f32 dropY = (in.dropPosX > 0.0f || in.dropPosY > 0.0f) ? in.dropPosY : (static_cast<f32>(mainWin.height()) * 0.5f);
            if (allImages) {
                const auto& imgPath = in.droppedFiles[0];
                const std::string ext = lowerExtension(imgPath);
                bool handled = false;
                if (editorUi.activeTab() == ui::PanelTab::MatEditor) {
                    const auto& slotRects = editorUi.lastMatTexSlotRectsPx();
                    for (u32 s = 0; s < 8u; ++s) {
                        const Vec4f& r = slotRects[s];
                        if (dropX >= r.x && dropX <= r.z && dropY >= r.y && dropY <= r.w) {
                            applyTextureFileToMaterial(imgPath, s, editorUi.activeMaterialIndex(), true, true);
                            editorUi.showToast(statusBanner);
                            handled = true;
                            break;
                        }
                    }
                }
                if (!handled && editorUi.activeTab() == ui::PanelTab::Textures) {
                    const Vec4f pr = editorUi.lastPanelsRectPx();
                    if (dropX >= pr.x && dropX <= pr.z && dropY >= pr.y && dropY <= pr.w) {
                        for (const auto& ip : in.droppedFiles) {
                            std::ifstream tf(ip, std::ios::binary | std::ios::ate);
                            if (!tf) continue;
                            const std::streamsize sz = tf.tellg();
                            if (sz <= 0 || sz > 64 * 1024 * 1024) continue;
                            tf.seekg(0, std::ios::beg);
                            TextureAssetRecord rec{};
                            rec.path = ip.string();
                            rec.encodedBytes.resize(static_cast<size_t>(sz));
                            tf.read(reinterpret_cast<char*>(rec.encodedBytes.data()), sz);
                            scene.deduplicateOrAddTextureAsset(std::move(rec));
                        }
                        materials.syncFromScene(scene, imgPath.parent_path());
                        statusBanner = "Imported texture(s) into Textures library";
                        editorUi.showToast(statusBanner);
                        handled = true;
                    }
                }
                if (!handled) {
                    const EntityId rowEnt = editorUi.browserRowEntityAtPx(scene, dropX, dropY);
                    if (rowEnt.isValid() && scene.isAlive(rowEnt)) {
                        if (scene.kinds()[scene.toDense(rowEnt)] == EntityKind::Camera && materials.loadEnvironmentImage(imgPath)) {
                            if (const auto* cp = scene.cameraParams(rowEnt)) {
                                CameraParams next = *cp; next.environment = "image"; next.envImagePath = imgPath.string();
                                scene.setCameraParams(rowEnt, next, true);
                            }
                            pathTracer.resetAccumulation();
                            statusBanner = "Loaded Camera environment: " + imgPath.filename().string();
                        } else {
                            const u32 curMat = scene.effectiveMaterialId(rowEnt);
                            const u32 matId = applyTextureFileToMaterial(imgPath, kMapColor, (curMat != kInvalidU32) ? curMat : 0u, true, false);
                            if (matId != kInvalidU32) {
                                scene.setEntityMaterialWithUndo({&rowEnt, 1}, matId);
                                statusBanner = "Applied texture to " + scene.names()[scene.toDense(rowEnt)];
                            }
                        }
                        editorUi.showToast(statusBanner);
                        handled = true;
                    }
                }
                if (!handled) {
                    const Vec4f vpR = editorUi.viewportRectPx(mainWin.width(), mainWin.height(), uiState.effUiScale, hideUi);
                    if (dropX >= vpR.x && dropX <= vpR.z && dropY >= vpR.y && dropY <= vpR.w) {
                        const auto& pk = renderer.lastPick();
                        if (ext == ".hdr" && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity)) {
                            if (materials.loadEnvironmentImage(imgPath)) {
                                if (const auto* cp = scene.cameraParams(activeCameraEntity)) {
                                    CameraParams next = *cp; next.environment = "image"; next.envImagePath = imgPath.string();
                                    scene.setCameraParams(activeCameraEntity, next, true);
                                }
                                pathTracer.resetAccumulation();
                                statusBanner = "Loaded HDRI environment: " + imgPath.filename().string();
                                editorUi.showToast(statusBanner);
                                handled = true;
                            }
                        } else if (pk.hitValid != 0u && scene.isAlive(EntityId{pk.entityRaw})) {
                            const EntityId hitId{pk.entityRaw};
                            const u32 curMat = scene.effectiveMaterialId(hitId);
                            const u32 matId = applyTextureFileToMaterial(imgPath, kMapColor, (curMat != kInvalidU32) ? curMat : 0u, true, false);
                            if (matId != kInvalidU32) {
                                scene.setEntityMaterialWithUndo({&hitId, 1}, matId);
                                statusBanner = "Applied texture to " + scene.names()[scene.toDense(hitId)];
                                editorUi.showToast(statusBanner);
                                handled = true;
                            }
                        }
                    }
                }
                if (!handled) {
                    applyTextureFileToMaterial(imgPath, kMapColor, editorUi.activeMaterialIndex(), true, true);
                    editorUi.showToast(statusBanner);
                }
            } else {
                pendingDroppedFiles = in.droppedFiles;
                editorUi.openDropFilesMenu(dropX, dropY);
            }
        }

        if (benchmarkMode && !staticCamera) {
            panes[activePaneIdx].cam.orbit(0.012, 0.0);
        }

        // 1. Keyboard shortcuts (disabled while typing inside a numeric Attribute field!)
        if (!editorUi.isEditingText() && !benchmarkMode) {
            const Vec4f vpRectNow = editorUi.viewportRectPx(mainWin.width(), mainWin.height(), uiState.effUiScale, hideUi);
            const bool mainVpHovered =
                in.mouseInside &&
                in.mouseX >= vpRectNow.x && in.mouseX <= vpRectNow.z &&
                in.mouseY >= vpRectNow.y && in.mouseY <= vpRectNow.w &&
                !editorUi.isHoveringBrowserOrCurves(in.mouseX, in.mouseY) &&
                !editorUi.isHoveringMaterials(in.mouseX, in.mouseY) &&
                !editorUi.isHelpVisible() && !editorUi.isSceneControlVisible() && !editorUi.isDocVisible();
            handleViewportShortcut(in, panes[activePaneIdx].cam,
                                   static_cast<u32>(std::max(1.0f, vpRectNow.w - vpRectNow.y)),
                                   quadView, true, mainVpHovered);
        }

        // Update UI state snapshot
        uiState.smoothedFps         = uiState.smoothedFps * 0.92f + (1.0f / std::max(dtSec, 1e-4f)) * 0.08f;
        uiState.osDpiScale          = mainWin.dpiScale();
        uiState.effUiScale          = mainWin.dpiScale() * userUiScale;
        uiState.hasDetached         = !detachedWindows.empty();
        uiState.uvWindowOpen           = isToolWindowOpen(ui::StandaloneToolKind::UvEditor);
        uiState.sceneControlWindowOpen = isToolWindowOpen(ui::StandaloneToolKind::SceneControl);
        uiState.docWindowOpen          = isToolWindowOpen(ui::StandaloneToolKind::Doc);
        if (uvProjectionMode) {
            if (!uvProjectionTarget.isValid() || !scene.isAlive(uvProjectionTarget) ||
                (scene.flags()[scene.toDense(uvProjectionTarget)] & kEntitySelected) == 0u) {
                uvProjectionMode   = false;
                uvProjectionTarget = EntityId::invalid();
            } else {
                const u32 mi = scene.meshIndices()[scene.toDense(uvProjectionTarget)];
                if (mi >= assets.canonical.size() || assets.canonical[mi].hasAuthoredUv) {
                    uvProjectionMode   = false;
                    uvProjectionTarget = EntityId::invalid();
                }
            }
        }
        uiState.uvProjectionMode    = uvProjectionMode;
        uiState.uvProjectionTarget  = uvProjectionTarget;
        uiState.splineSel           = &splineSel;
        uiState.selectedPatchCells  = &selectedPatchCells;
        uiState.activeCameraEntity  = activeCameraEntity;
        uiState.exportActive        = (activeExportKind != 0u);
        uiState.exportKind          = activeExportKind;
        uiState.exportPct           = activeExportPct;
        uiState.softSelection       = softSelectionEnabled;
        uiState.softSelRadius       = softSelectionRadius;
        uiState.meshLineCutActive      = meshLineCutActive;
        uiState.meshLineCutVisibleOnly = meshLineCutVisibleOnly;
        uiState.meshBridgeActive       = meshBridgeActive;
        uiState.meshCloseHoleActive    = meshCloseHoleActive;
        uiState.meshLoopSelectActive   = meshLoopSelectActive;
        uiState.splineDrawActive    = splineDrawActive;
        uiState.splineLineCutActive = splineLineCutActive;
        uiState.isolated            = scene.isIsolated();
        uiState.envMode             = materials.environmentMode();
        uiState.lookThroughCamera   = lookThroughCamera;
        {
            std::vector<u32> selCreaseMeshes;
            bool hasFirst = false;
            f32 firstDeg  = 44.0f;
            bool mixedDeg = false;
            auto noteDeg = [&](f32 d) {
                if (!hasFirst) { firstDeg = d; hasFirst = true; }
                else if (std::abs(d - firstDeg) > 1e-3f) mixedDeg = true;
            };
            if (resolveSelectedCreaseMeshes(selCreaseMeshes)) {
                for (u32 mi : selCreaseMeshes) noteDeg(assets.canonical[mi].creaseAngleDeg);
            }
            for (EntityId eid : scene.selectedEntities()) {
                if (!scene.isAlive(eid)) continue;
                if (const auto* sap = scene.stockAssetParams(eid)) noteDeg(sap->creaseAngleDeg);
                else if (const auto* pp = scene.plantParams(eid))  noteDeg(pp->creaseAngleDeg);
            }
            uiState.selectedCreaseDeg   = hasFirst ? firstDeg : 44.0f;
            uiState.selectedCreaseMixed = mixedDeg;
        }
        uiState.ptStatus          = pathTracer.status();
        uiState.slCaps         = streamline.caps();
        uiState.statusText     = statusBanner;
        shaderPrecompiler.fillUiState(uiState, Clock::nowSeconds());
        uiState.editMode       = editMode;
        uiState.quadView       = quadView;
        uiState.activePaneIdx  = activePaneIdx;
        uiState.activeViewKind = panes[activePaneIdx].cam.viewKind();
        uiState.shadingMode    = activeViewportShadingRef();
        uiState.selectedCompCnt = (editMode == mesh_edit::EditMode::Vertex)  ? static_cast<u32>(compSel.vertices.size())
                                : (editMode == mesh_edit::EditMode::Edge)    ? static_cast<u32>(compSel.edges.size())
                                : (editMode == mesh_edit::EditMode::Polygon) ? static_cast<u32>(compSel.faces.size())
                                : 0u;

        // 2. Build 3D Scene Helpers, Spline/Component Overlays & 3D Gizmo for ALL visible panes (W3.6 + W3.7), then update Editor Yoga UI
        hoveredPaneIdx = paneIndexAt(in.mouseX, in.mouseY);
        gizmo.setDisplayUnitScale(ui::displayUnitScale(editorUi.displayUnit()));
        {
            EntityId compOwner{};
            u32 compMeshIdx = kInvalidU32;
            const bool hasCompTarget = ensureComponentTopology(compOwner, compMeshIdx);
            const EntityId activeSplineId = syncSplineSelOwner();
            const u64 curCompPivotSig = computeComponentPivotSelectionSig(
                editMode, scene.selectionRevision(), activeSplineId, splineSel, compOwner, compSel);
            if (curCompPivotSig != lastCompPivotSelSig) {
                lastCompPivotSelSig = curCompPivotSig;
                gizmo.clearTempComponentPivot();
            }

            componentOverlay.clear();
            gizmoDrawList.clear();
            mainMultiPaneOverlays.clear();
            uiState.boundsFlashOverlay.clear();

            // Trigger or expire browser-style yellow #ffda00 flashing bounding box (frame-bounds-flash, 350ms ease-out)
            if (editMode != mesh_edit::EditMode::Object || scene.selectedCount() == 0u) {
                boundsFlashStartSec   = -1.0;
                lastBoundsFlashSelRev = scene.selectionRevision();
            } else if (scene.selectionRevision() != lastBoundsFlashSelRev) {
                lastBoundsFlashSelRev = scene.selectionRevision();
                if (!benchmarkMode) boundsFlashStartSec = Clock::nowSeconds();
            }
            const u8 flashAlpha = currentBoundsFlashAlpha(Clock::nowSeconds());

            // Precompute spline/component gizmo frame once (shared across all 4 panes, projected per-pane!)
            bool hasSplineGizmoFrame = false;
            Vec3d spGizPivot{};
            Mat4d spGizBasis = Mat4d::identity();
            bool spGizAllowScale = false;
            bool spGizAllowRot   = false;
            if (editMode != mesh_edit::EditMode::Object && activeSplineId.isValid() && !splineSel.empty()) {
                if (const SplineNodeData* sd = scene.splineData(activeSplineId)) {
                    bool allowRS = false;
                    if (spline_edit::computeSplineSelectionFrame(sd->cage, splineSel,
                                                                 scene.worldTransforms()[scene.toDense(activeSplineId)],
                                                                 spGizPivot, allowRS)) {
                        spGizBasis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                         ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(activeSplineId)])
                                         : Mat4d::identity();
                        if (gizmo.hasTempCompPivot()) {
                            spGizPivot = gizmo.tempCompPivotWorld();
                            if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                                spGizBasis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                            }
                        }
                        spGizAllowScale     = allowRS && !gizmo.pivotEdit();
                        spGizAllowRot       = allowRS || gizmo.pivotEdit();
                        hasSplineGizmoFrame = true;
                    }
                }
            }

            bool hasMeshCompGizmoFrame = false;
            Vec3d mcGizPivot{};
            Mat4d mcGizBasis = Mat4d::identity();
            bool mcGizAllowScale = false;
            bool mcGizAllowRot   = false;
            if (!activeSplineId.isValid() && hasCompTarget) {
                if (mesh_edit::computeComponentFrame(assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                     scene.worldTransforms()[scene.toDense(compOwner)], mcGizPivot)) {
                    const bool loneVert = (editMode == mesh_edit::EditMode::Vertex && compSel.vertices.size() == 1);
                    mcGizBasis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                     ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(compOwner)])
                                     : Mat4d::identity();
                    if (gizmo.hasTempCompPivot()) {
                        mcGizPivot = gizmo.tempCompPivotWorld();
                        if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                            mcGizBasis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                        }
                    }
                    mcGizAllowScale       = !loneVert && !gizmo.pivotEdit();
                    mcGizAllowRot         = !loneVert || gizmo.pivotEdit();
                    hasMeshCompGizmoFrame = true;
                }
            }

            const u32 visiblePaneCount = quadView ? 4u : 1u;
            mainMultiPaneOverlays.paneCount = visiblePaneCount;

            // Frame contract (OP-14.02): Enabled Camera drives main Perspective (pane 0).
            // Hide ONLY the active Camera's own frustum helper and its own gizmo in pane 0;
            // keep grid, splines, component overlays, and OTHER objects' gizmos visible in pane 0!
            for (u32 slotIdx = 0u; slotIdx < visiblePaneCount; ++slotIdx) {
                const u32 pIdx = quadView ? slotIdx : activePaneIdx;
                const Vec4f pRect = panes[pIdx].rectPx;
                const u32 pW = static_cast<u32>(std::max(1.0f, pRect.z - pRect.x));
                const u32 pH = static_cast<u32>(std::max(1.0f, pRect.w - pRect.y));
                const ViewportCamera& pCam = panes[pIdx].cam;
                const bool isActiveP  = (pIdx == activePaneIdx);
                const bool isHoveredP = in.mouseInside && (!quadView || pIdx == hoveredPaneIdx);
                const bool isActiveCamLookPane = (pIdx == 0u && lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity));
                const bool suppressSelfCamGizmo = isActiveCamLookPane && scene.selectedCount() == 1u && scene.selectedEntity() == activeCameraEntity;

                mainMultiPaneOverlays.paneClips[slotIdx] = pRect;
                auto& pOv = mainMultiPaneOverlays.paneOverlays[slotIdx];
                auto& pGz = mainMultiPaneOverlays.paneGizmos[slotIdx];

                if (flashAlpha > 0u) {
                    appendSelectionBoundsFlashForPane(scene, assets, pCam, pRect, uiState.effUiScale, flashAlpha, uiState.boundsFlashOverlay);
                }

                // 3D Wireframe Helpers for visible Lights (Sunlight/Point), Cameras (FOV frustum), and Targets in EVERY pane!
                // Exclude active Camera's own frustum helper ONLY in pane 0 (the Camera's own perspective view).
                editor::TransformGizmo::buildSceneHelpersDrawList(
                    scene, pCam, pW, pH, uiState.effUiScale,
                    isActiveCamLookPane ? activeCameraEntity : EntityId::invalid(),
                    pOv);

                const bool paneGeomHidden = (panes[pIdx].shadingMode == render::ShadingMode::Off);
                if (!paneGeomHidden) {
                    const SplineControlHover* spHovPtr = (isHoveredP && splineCtrlHover.valid) ? &splineCtrlHover : nullptr;
                    const EntityId drawEnt = splineDrawActive ? splineDrawEntity : EntityId::invalid();
                    const u32 drawLv       = splineDrawActive ? splineDrawLastVert : kInvalidU32;
                    const Vec3d* drawOutH  = (splineDrawActive && splineDrawHasPendingOut) ? &splineDrawPendingOutH : nullptr;
                    appendSplineAndMotionOverlays(scene, assets, activeSplineId, splineSel, editMode, pCam, pW, pH,
                                                  uiState.effUiScale, pOv, spHovPtr, drawEnt, drawLv, drawOutH);
                }

                // Frame 1000mm (1.0m) dashed #83d9e9 Cubic UV Projection Box Helper in ALL views!
                bool hasUvProjFrame = false;
                Mat4d uvProjBoxWorld = Mat4d::identity();
                if (uiState.uvProjectionMode && uvProjectionTarget.isValid() && scene.isAlive(uvProjectionTarget)) {
                    const u32 sl = scene.toDense(uvProjectionTarget);
                    const u32 mi = scene.meshIndices()[sl];
                    const auto* sp = scene.splinePatchParams(uvProjectionTarget);
                    if (mi < assets.canonical.size() && !assets.canonical[mi].hasAuthoredUv) {
                        const Mat4d& ow = scene.worldTransforms()[sl];
                        const Mat4d localP = assets.canonical[mi].hasCustomUvProjection
                                                 ? assets.canonical[mi].uvProjectionMatrix
                                                 : ((sp && sp->hasCustomUvProjection) ? sp->uvProjectionMatrix
                                                                                      : SceneStore::initialCubicProjectionForWorld(ow));
                        uvProjBoxWorld = Mat4d::mulAffine(ow, localP);
                        hasUvProjFrame = true;
                        editor::TransformGizmo::appendCubicProjectionBox(uvProjBoxWorld, pCam, pW, pH, uiState.effUiScale, pOv);
                    }
                }

                // Live rubber-band preview for interactive Spline Line Cut, Mesh Line Cut & Spline Draw!
                if (splineLineCutActive && splineLineCutHasStart && isActiveP) {
                    f32 lxCur = 0.0f, lyCur = 0.0f; u32 pwC = 1, phC = 1;
                    localMouseInPane(pIdx, in.mouseX, in.mouseY, lxCur, lyCur, pwC, phC);
                    pOv.lines.push_back({splineLineCutStartPx, {lxCur, lyCur}, 2.0f * uiState.effUiScale, packRgba8(0, 212, 223, 240)});
                    pOv.quads.push_back({splineLineCutStartPx, 4.0f * uiState.effUiScale, 2.0f, 1.0f, packRgba8(0, 212, 223, 255), packRgba8(20, 20, 20, 255)});
                } else if (meshLineCutActive && hasCompTarget && isActiveP) {
                    // Canonical HTML OP-10.06/OP-10.07: unclipped cyan #00d4df guide line (including drag past viewport edge!)
                    const u32 cutCol = packRgba8(0, 212, 223, 245);
                    f32 lxCur = 0.0f, lyCur = 0.0f; u32 pwC = 1, phC = 1;
                    localMouseInPane(pIdx, in.mouseX, in.mouseY, lxCur, lyCur, pwC, phC);
                    if (meshLineCutDragging && meshLineCutWindowId == 0u && meshLineCutPaneIdx == pIdx) {
                        pOv.lines.push_back({meshLineCutDragStart.screenPx, {lxCur, lyCur}, 1.8f * uiState.effUiScale, cutCol});
                        pOv.quads.push_back({meshLineCutDragStart.screenPx, 3.6f * uiState.effUiScale, 2.0f, 1.0f, cutCol, packRgba8(16, 16, 16, 255)});
                        pOv.quads.push_back({{lxCur, lyCur}, 3.6f * uiState.effUiScale, 2.0f, 1.0f, cutCol, packRgba8(16, 16, 16, 255)});
                    } else if (!meshLineCutPts.empty() && meshLineCutPts.back().windowId == 0u && meshLineCutPts.back().paneIdx == pIdx) {
                        const Mat4d& mw = scene.worldTransforms()[scene.toDense(compOwner)];
                        Vec2f prevPx{};
                        bool hasPrev = false;
                        for (const auto& pt : meshLineCutPts) {
                            if (pt.windowId != 0u || pt.paneIdx != pIdx) continue;
                            Vec2f sp = pt.screenPx;
                            if (pt.hasSurface) {
                                Vec2f proj{};
                                if (pCam.projectWorldToScreen(mw.transformPoint({pt.localPos.x, pt.localPos.y, pt.localPos.z}), pW, pH, proj)) {
                                    sp = proj;
                                }
                            }
                            if (hasPrev) pOv.lines.push_back({prevPx, sp, 1.8f * uiState.effUiScale, cutCol});
                            pOv.quads.push_back({sp, 3.6f * uiState.effUiScale, 2.0f, 1.0f, cutCol, packRgba8(16, 16, 16, 255)});
                            prevPx = sp;
                            hasPrev = true;
                        }
                        if (hasPrev) {
                            pOv.lines.push_back({prevPx, {lxCur, lyCur}, 1.6f * uiState.effUiScale, packRgba8(0, 212, 223, 195)});
                        }
                    }
                } else if (splineDrawActive && !splineDrawDraggingH && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity) &&
                           splineDrawLastVert != kInvalidU32 && isHoveredP) {
                    if (const auto* sd = scene.splineData(splineDrawEntity); sd && splineDrawLastVert < sd->cage.vertices.size()) {
                        const Vec3d wp = scene.worldTransforms()[scene.toDense(splineDrawEntity)].transformPoint(sd->cage.vertices[splineDrawLastVert].pos);
                        Vec2f prevPx{};
                        f32 lxCur = 0.0f, lyCur = 0.0f; u32 pwC = 1, phC = 1;
                        localMouseInPane(pIdx, in.mouseX, in.mouseY, lxCur, lyCur, pwC, phC);
                        if (pCam.projectWorldToScreen(wp, pW, pH, prevPx)) {
                            pOv.lines.push_back({prevPx, {lxCur, lyCur}, 1.8f * uiState.effUiScale, packRgba8(90, 177, 207, 210)});
                        }
                    }
                }

                // Per-pane hover highlight only on the hovered/dragged pane (so passive panes show idle gizmo cleanly!)
                const bool showGizmoHover = (isHoveredP && !gizmo.isDragging()) ||
                                            (gizmo.isDragging() && gizmoOwnerWindowId == 0u && isActiveP);
                const bool hideGizmoForPolyTool = meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive;

                if (paneGeomHidden) {
                    if (editMode == mesh_edit::EditMode::Object) {
                        gizmo.buildDrawList(scene, pCam, pW, pH, uiState.effUiScale, pGz, showGizmoHover);
                    }
                } else if (editMode != mesh_edit::EditMode::Object && activeSplineId.isValid() && !splineSel.empty()) {
                    if (hasSplineGizmoFrame && !splineLineCutActive && !splineDrawActive) {
                        gizmo.buildDrawListFrame(spGizPivot, spGizBasis, spGizAllowScale, spGizAllowRot,
                                                 pCam, pW, pH, uiState.effUiScale, pGz, showGizmoHover);
                    }
                } else if (hasCompTarget) {
                    const MeshComponentHover* mcHovPtr = (isHoveredP && meshCompHover.valid && meshCompHover.owner == compOwner)
                                                             ? &meshCompHover
                                                             : nullptr;
                    std::span<const mesh_edit::EdgeKey> toolHiEdges{};
                    if (meshBridgeActive)          toolHiEdges = meshBridgeHoverEdges;
                    else if (meshCloseHoleActive)  toolHiEdges = meshCloseHoleHoverEdges;
                    else if (meshLoopSelectActive) toolHiEdges = meshLoopSelectHoverEdges;
                    buildComponentOverlay(scene, assets, compOwner, compTopo, compSel, editMode, pCam, pW, pH,
                                          uiState.effUiScale, softSelectionEnabled, softSelectionRadius, pOv, mcHovPtr, toolHiEdges);
                    if (hasMeshCompGizmoFrame && !hideGizmoForPolyTool) {
                        gizmo.buildDrawListFrame(mcGizPivot, mcGizBasis, mcGizAllowScale, mcGizAllowRot,
                                                 pCam, pW, pH, uiState.effUiScale, pGz, showGizmoHover);
                    }
                } else if (hasUvProjFrame) {
                    const Mat4d uvBasis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                              ? Mat4d::polarDecomposeBasis(uvProjBoxWorld)
                                              : Mat4d::identity();
                    gizmo.buildDrawListFrame(uvProjBoxWorld.translationVec(), uvBasis, true, true,
                                             pCam, pW, pH, uiState.effUiScale, pGz, showGizmoHover);
                } else if (!suppressSelfCamGizmo) {
                    gizmo.buildDrawList(scene, pCam, pW, pH, uiState.effUiScale, pGz, showGizmoHover);
                }

                offsetDrawList(pOv, pRect.x, pRect.y);
                offsetDrawList(pGz, pRect.x, pRect.y);
            }

            // Frame contract (OP-10.05): In Vertex mode, Ctrl/Meta previews exact insertion point on selected editable
            // polygon surface/edge (including passive quad views!), hiding when hovering an existing vertex!
            uiState.hasPassiveVertexPreview = false;
            const u32 hPanePrev = std::min<u32>(hoveredPaneIdx, 3u);
            const bool hovGeomHidden = (panes[hPanePrev].shadingMode == render::ShadingMode::Off);
            if (!lookThroughCamera && !hovGeomHidden && hasCompTarget && editMode == mesh_edit::EditMode::Vertex &&
                in.ctrlDown && in.mouseInside && !gizmo.isDragging() &&
                !meshLineCutActive && !meshBridgeActive && !meshCloseHoleActive && !meshLoopSelectActive) {
                const Vec4f hRect = panes[hPanePrev].rectPx;
                const u32 hW = std::max<u32>(1u, static_cast<u32>(hRect.z - hRect.x));
                const u32 hH = std::max<u32>(1u, static_cast<u32>(hRect.w - hRect.y));
                const f32 hlx = in.mouseX - hRect.x;
                const f32 hly = in.mouseY - hRect.y;
                if (hlx >= 0.0f && hly >= 0.0f && hlx < static_cast<f32>(hW) && hly < static_cast<f32>(hH)) {
                    const ViewportCamera& hCam = panes[hPanePrev].cam;
                    const bool hOcc = isSurfaceSnapShadingMode(panes[hPanePrev].shadingMode);
                    const auto& pkPrev = renderer.lastPick();
                    const bool pkPaneOk = !renderer.lastPickHasMeta() || renderer.lastPickPaneTag() == hPanePrev;
                    const bool pkHitOwner = (pkPrev.hitValid != 0u && pkPaneOk && pkPrev.entityRaw == compOwner.raw);
                    // Suppress preview if cursor is already within capture radius of an existing vertex (Ctrl+click toggles it!)
                    const MeshComponentHover existingV = pickMeshComponentScreen(
                        scene, assets, compOwner, compTopo, mesh_edit::EditMode::Vertex, hCam, hW, hH,
                        uiState.effUiScale, hlx, hly, pkHitOwner, pkPrev, hOcc);
                    if (!existingV.valid) {
                        const Mat4d& mw = scene.worldTransforms()[scene.toDense(compOwner)];
                        const Mat4d invMw = Mat4d::inverseAffine(mw);
                        const auto& cm = assets.canonical[compMeshIdx];
                        u32 cTri = kInvalidU32;
                        Vec3f lh{};
                        if (pkHitOwner) {
                            const Vec3d pkCamPos = renderer.lastPickHasMeta() ? renderer.lastPickCamPosWorld() : hCam.positionWorld();
                            const Vec3d pwHit = pkCamPos + Vec3d{pkPrev.hitPosCamRel.x, pkPrev.hitPosCamRel.y, pkPrev.hitPosCamRel.z};
                            const Vec3d lhD = invMw.transformPoint(pwHit);
                            lh = {static_cast<f32>(lhD.x), static_cast<f32>(lhD.y), static_cast<f32>(lhD.z)};
                            cTri = assets.meshlets[compMeshIdx].resolveCanonicalTriangle(pkPrev.meshletAndTri >> 8u, pkPrev.meshletAndTri & 0xFFu);
                        } else if (cm.indices.size() <= 300000u) {
                            // Passive quad pane or wireframe CPU raycast fallback
                            Vec3d roW{}, rdW{};
                            hCam.screenToWorldRay(hlx, hly, hW, hH, roW, rdW);
                            const Vec3d roL = invMw.transformPoint(roW);
                            const Vec3d rdL = invMw.transformVector(rdW);
                            f64 bestT = 1e30;
                            const size_t tc = cm.indices.size() / 3u;
                            for (size_t ti = 0; ti < tc; ++ti) {
                                const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                                const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                                const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                                f64 hitT = 0.0;
                                if (rayTriangleHitLocalDist(roL, rdL, {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, hitT) && hitT < bestT) {
                                    bestT = hitT;
                                    cTri  = static_cast<u32>(ti);
                                }
                            }
                            if (cTri != kInvalidU32) {
                                const Vec3d hitL = roL + rdL * bestT;
                                lh = {static_cast<f32>(hitL.x), static_cast<f32>(hitL.y), static_cast<f32>(hitL.z)};
                            }
                        }
                        if (cTri != kInvalidU32 && static_cast<size_t>(cTri) * 3u + 2u < cm.indices.size()) {
                            Vec3f previewLocal = lh;
                            const Vec3f p0 = cm.positions[cm.indices[cTri * 3 + 0]];
                            const Vec3f p1 = cm.positions[cm.indices[cTri * 3 + 1]];
                            const Vec3f p2 = cm.positions[cm.indices[cTri * 3 + 2]];
                            const Vec3f ep[3][2] = {{p0, p1}, {p1, p2}, {p2, p0}};
                            const f32 edgeSnapPx = 10.0f * std::max(uiState.effUiScale, 1.0f);
                            f32 bestEdgePx = edgeSnapPx;
                            for (int e = 0; e < 3; ++e) {
                                Vec2f s0{}, s1{};
                                if (!hCam.projectWorldToScreen(mw.transformPoint({ep[e][0].x, ep[e][0].y, ep[e][0].z}), hW, hH, s0)) continue;
                                if (!hCam.projectWorldToScreen(mw.transformPoint({ep[e][1].x, ep[e][1].y, ep[e][1].z}), hW, hH, s1)) continue;
                                const f32 abx = s1.x - s0.x, aby = s1.y - s0.y;
                                const f32 l2  = abx * abx + aby * aby;
                                const f32 tScr = l2 > 1e-6f ? std::clamp(((hlx - s0.x) * abx + (hly - s0.y) * aby) / l2, 0.0f, 1.0f) : 0.0f;
                                const f32 dPx  = std::hypot(hlx - (s0.x + abx * tScr), hly - (s0.y + aby * tScr));
                                if (dPx < bestEdgePx) {
                                    bestEdgePx = dPx;
                                    const Vec3f ab = ep[e][1] - ep[e][0];
                                    const f32 abL2 = dot(ab, ab);
                                    const f32 t3d  = abL2 > 1e-12f ? std::clamp(dot(lh - ep[e][0], ab) / abL2, 0.0f, 1.0f) : tScr;
                                    previewLocal = ep[e][0] + ab * t3d;
                                }
                            }
                            Vec2f ptPx{};
                            if (hCam.projectWorldToScreen(mw.transformPoint({previewLocal.x, previewLocal.y, previewLocal.z}), hW, hH, ptPx)) {
                                uiState.hasPassiveVertexPreview    = true;
                                uiState.passiveVertexPreviewPx     = {ptPx.x + hRect.x, ptPx.y + hRect.y};
                                uiState.passiveVertexPreviewClipPx = hRect;
                            }
                        }
                    }
                }
            }
        }

        if (!in.mouseInside && !in.leftDown && !in.middleDown && !in.rightDown && !gizmo.isDragging()) {
            gizmo.clearHover();
            meshCompHover.clear();
            splineCtrlHover.clear();
            scene.setHovered(EntityId::invalid());
            uiState.hasPassiveVertexPreview = false;
        }

        // Keep sidebar icons dark and prevent accidental panel clicks while a viewport drag/gizmo gesture is active!
        gpu::WindowInputState uiIn = in;
        if (mainViewportPressOwned || gizmo.isDragging() || marqueeDragging || motionKeyDragging ||
            splineDrawDraggingH || splineDirectDragActive) {
            uiIn.mouseInside       = false;
            uiIn.leftJustPressed   = false;
            uiIn.leftClicked       = false;
            uiIn.leftDoubleClicked = false;
            uiIn.rightJustPressed  = false;
            uiIn.rightClicked      = false;
            uiIn.wheelDelta        = 0.0f;
        }

        const ui::EditorHostEvent hostEv = hideUi
            ? ui::EditorHostEvent::None
            : editorUi.updateAndEmit(
                  uiRenderer,
                  yogaUi,
                  uiIn,
                  mainWin.width(),
                  mainWin.height(),
                  scene,
                  cmdBus,
                  gizmo,
                  materials,
                  renderer.lastCullStats(),
                  dx12.profiler(),
                  dx12.caps().adapterName,
                  uiState,
                  gizmoDrawList,
                  componentOverlay,
                  marqueeDragging,
                  marqueeRectPx,
                  assets.canonical,
                  &compSel,
                  &mainMultiPaneOverlays);
        mainWin.setCursor(editorUi.desiredCursor());
        if (editorUi.consumeTreeHeightPrefsDirty() || editorUi.consumeCurvesHeightPrefsDirty()) saveUiPrefs();
        if (editorUi.consumeBrowserClearedComponents()) {
            compSel.clear();
            splineSel.clear();
            selectedPatchCells.clear();
            gizmo.clearHover();
            gizmo.clearTempComponentPivot();
        }
        if (!pendingDroppedFiles.empty() && (!editorUi.isMenuOpen() || editorUi.menuOwner() != "drop-files") &&
            hostEv != ui::EditorHostEvent::DropOpenFiles && hostEv != ui::EditorHostEvent::DropMergeFiles) {
            pendingDroppedFiles.clear();
        }

        switch (hostEv) {
        case ui::EditorHostEvent::NewScene:  cmdBus.dispatch("file.new"); break;
        case ui::EditorHostEvent::OpenScene: {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, false)) {
                cmdBus.dispatch("file.open", {{"path", chosen.string()}});
            }
            break;
        }
        case ui::EditorHostEvent::MergeScene: {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, true)) {
                cmdBus.dispatch("file.merge", {{"path", chosen.string()}});
            }
            break;
        }
        case ui::EditorHostEvent::SaveHash: {
            if (!currentFilePath.empty() && lowerExtension(currentFilePath) == ".hash") {
                if (exportSceneFile(currentFilePath)) {
                    editorUi.showToast("Saved " + currentFilePath.filename().string());
                }
            } else {
                std::filesystem::path chosen;
                const std::wstring defName = currentFilePath.empty() ? L"scene.hash" : (currentFilePath.stem().wstring() + L".hash");
                if (gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) {
                    cmdBus.dispatch("file.saveHash", {{"path", chosen.string()}});
                    editorUi.showToast("Saved " + chosen.filename().string());
                }
            }
            break;
        }
        case ui::EditorHostEvent::SaveHashAs: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.hash" : (currentFilePath.stem().wstring() + L".hash");
            if (gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) {
                cmdBus.dispatch("file.saveHash", {{"path", chosen.string()}});
                editorUi.showToast("Saved " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::SaveIncremental:
            saveIncrementalHash();
            break;
        case ui::EditorHostEvent::ExportScene: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.glb" : (currentFilePath.stem().wstring() + L".glb");
            if (gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, defName)) {
                cmdBus.dispatch("file.export", {{"path", chosen.string()}});
            }
            break;
        }
        case ui::EditorHostEvent::ExportStl: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.stl" : (currentFilePath.stem().wstring() + L".stl");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"Binary STL (*.stl)\0*.stl\0", L"stl", defName, L"Export STL")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportGlb: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.glb" : (currentFilePath.stem().wstring() + L".glb");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"glTF Binary (*.glb)\0*.glb\0", L"glb", defName, L"Export GLB")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportObj: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.obj" : (currentFilePath.stem().wstring() + L".obj");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"Wavefront OBJ (*.obj)\0*.obj\0", L"obj", defName, L"Export OBJ")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportPly: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.ply" : (currentFilePath.stem().wstring() + L".ply");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"Stanford PLY (*.ply)\0*.ply\0", L"ply", defName, L"Export PLY")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportVtk: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.vtk" : (currentFilePath.stem().wstring() + L".vtk");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"VTK PolyData (*.vtk)\0*.vtk\0", L"vtk", defName, L"Export VTK")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::Export3mf: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.3mf" : (currentFilePath.stem().wstring() + L".3mf");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"3D Manufacturing Format (*.3mf)\0*.3mf\0", L"3mf", defName, L"Export 3MF")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportSvg: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.svg" : (currentFilePath.stem().wstring() + L".svg");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"SVG Vector (*.svg)\0*.svg\0", L"svg", defName, L"Export SVG")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportDxf: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.dxf" : (currentFilePath.stem().wstring() + L".dxf");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"AutoCAD DXF (*.dxf)\0*.dxf\0", L"dxf", defName, L"Export DXF")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportStep: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.step" : (currentFilePath.stem().wstring() + L".step");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"STEP CAD (*.step)\0*.step\0", L"step", defName, L"Export STEP")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportGltf: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.gltf" : (currentFilePath.stem().wstring() + L".gltf");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"glTF JSON (*.gltf)\0*.gltf\0", L"gltf", defName, L"Export glTF")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportHtml: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.html" : (currentFilePath.stem().wstring() + L".html");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"Standalone HTML Player (*.html)\0*.html\0", L"html", defName, L"Export HTML Player")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ExportExe: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.exe" : (currentFilePath.stem().wstring() + L".exe");
            if (gpu::Win32Window::showSaveWithExtDialog(mainWin.hwnd(), chosen, L"Standalone EXE Player (*.exe)\0*.exe\0", L"exe", defName, L"Export EXE Player")) {
                if (exportSceneFile(chosen)) editorUi.showToast("Exported " + chosen.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::OpenRecentFile: {
            const auto& rp = editorUi.pendingRecentFilePath();
            if (!rp.empty()) {
                loadSceneFile(rp, false);
                editorUi.showToast("Opened " + rp.filename().string());
            }
            break;
        }
        case ui::EditorHostEvent::ShareScene: {
            std::string shareStr;
            if (!hash::encodeSceneToShareUrl(scene, assets.canonical, shareStr, &panes[0].cam)) {
                if (!currentFilePath.empty()) shareStr = currentFilePath.string();
                else shareStr = "Frame Native scene (" + std::to_string(scene.count()) + " objects)";
            }
            if (gpu::Win32Window::copyTextToClipboard(mainWin.hwnd(), shareStr)) {
                editorUi.showToast("Scene link copied");
                statusBanner = "Copied scene link to clipboard";
            } else {
                editorUi.showToast("Clipboard copy failed");
            }
            break;
        }
        case ui::EditorHostEvent::Undo:              admitHistoryBarrier(); cmdBus.dispatch("history.undo"); compTopoDirty = true; break;
        case ui::EditorHostEvent::Redo:              admitHistoryBarrier(); cmdBus.dispatch("history.redo"); compTopoDirty = true; break;
        case ui::EditorHostEvent::CreateCube:        statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("cube")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSphere:      statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("sphere")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCylinder:    statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("cylinder")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateTube:        statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("tube")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCapsule:     statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("capsule")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCone:        cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("cone")}}); break;
        case ui::EditorHostEvent::CreateTorus:       cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("torus")}}); break;
        case ui::EditorHostEvent::CreatePlane:       cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("plane")}}); break;
        case ui::EditorHostEvent::CreateSplinePatch: statusBanner = cmdBus.dispatch("cad.createSplinePatch").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreatePolyhedron:  statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("polyhedron")}, {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreatePulley:      statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("pulley")},     {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateFileInstance: {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, false)) {
                auto r = cmdBus.dispatch("scene.createFileInstance", {{"path", chosen.string()}, {"name", chosen.stem().string() + "_Ref"}});
                statusBanner = r.message;
                std::vector<u32> changed;
                std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
                const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, true, changed, &statusBanner, &changedParts)) {
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    }
                    for (u32 mi : changed) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                    notifyFileInstanceUpdate(changedParts);
                }
                editorUi.scrollToSelected(scene);
            }
            break;
        }
        case ui::EditorHostEvent::ToggleIsolate:
            statusBanner = cmdBus.dispatch("scene.isolate").message;
            break;
        case ui::EditorHostEvent::ToggleSplineDraw:
            if (splineDrawActive && splineDrawIsDraft && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                scene.destroyEntity(splineDrawEntity);
                splineSel.clear();
            }
            splineDrawActive         = !splineDrawActive;
            splineDrawDraggingH      = false;
            splineDrawHasPendingUndo = false;
            splineDrawPendingWasDraft = false;
            splineDrawHasPendingOut  = false;
            splineDrawIsDraft        = false;
            splineDrawEntity         = EntityId::invalid();
            splineDrawLastVert       = kInvalidU32;
            if (splineDrawActive) {
                editMode = mesh_edit::EditMode::Vertex;
                splineLineCutActive = false;
                meshLineCutActive = false;
            }
            statusBanner = splineDrawActive ? "Spline Draw: click viewport to place points (Enter/Esc finish)" : "Spline Draw OFF";
            break;
        case ui::EditorHostEvent::ToggleSplineLineCut:
            splineLineCutActive   = !splineLineCutActive;
            splineLineCutHasStart = false;
            if (splineLineCutActive) { splineDrawActive = false; meshLineCutActive = false; }
            statusBanner = splineLineCutActive ? "Spline Line Cut: click 2 points across spline" : "Spline Line Cut OFF";
            break;
        case ui::EditorHostEvent::ConvertToSplinePatch:
            performConvertToSplinePatch();
            break;
        case ui::EditorHostEvent::QuadPatchAttachToggle:
            attachQuadPatchTagWithUndo(scene.selectedEntity());
            break;
        case ui::EditorHostEvent::ApplyQuadPatchAtViewport: {
            const auto& pk = renderer.lastPick();
            if (pk.hitValid != 0u) {
                const EntityId hitId{pk.entityRaw};
                if (scene.isAlive(hitId)) attachQuadPatchTagWithUndo(hitId);
            }
            break;
        }
        case ui::EditorHostEvent::LoadMaterialMap:
            loadMaterialTexture(editorUi.activeMapSlot());
            break;
        case ui::EditorHostEvent::ApplyLibraryTexture:
            if (!editorUi.pendingTexturePath().empty()) {
                applyTextureFileToMaterial(editorUi.pendingTexturePath(), editorUi.activeMapSlot(), editorUi.activeMaterialIndex(), true);
                editorUi.showToast(statusBanner);
            }
            break;
        case ui::EditorHostEvent::AssignMaterialAtViewport: {
            const auto& pk = renderer.lastPick();
            if (pk.hitValid != 0u && !scene.materials().empty()) {
                const EntityId hitId{pk.entityRaw};
                if (scene.isAlive(hitId)) {
                    const u32 matId = std::min(editorUi.activeMaterialIndex(), static_cast<u32>(scene.materials().size()) - 1u);
                    if (editMode == mesh_edit::EditMode::Polygon && hitId == scene.selectedEntity() &&
                        (!compSel.faces.empty() || !selectedPatchCells.empty())) {
                        performMeshAssignFaceMaterial();
                    } else {
                        scene.setEntityMaterialWithUndo({&hitId, 1}, matId);
                        statusBanner = "Assigned " + scene.materials()[matId].name + " to " + scene.names()[scene.toDense(hitId)];
                    }
                    editorUi.showToast(statusBanner);
                }
            }
            break;
        }
        case ui::EditorHostEvent::AssignTextureAtViewport: {
            const auto& pk = renderer.lastPick();
            const u32 embAssetIdx = editorUi.pendingTextureAssetIdx();
            if (pk.hitValid != 0u && (embAssetIdx < scene.textureAssets().size() || !editorUi.pendingTexturePath().empty())) {
                const EntityId hitId{pk.entityRaw};
                if (scene.isAlive(hitId)) {
                    const u32 startDepth = scene.undoDepth();
                    u32 matId = kInvalidU32;
                    if (embAssetIdx < scene.textureAssets().size()) {
                        MaterialRecord m{};
                        m.name = "mat" + std::to_string(scene.materials().size());
                        m.h = 0.0; m.s = 0.0; m.l = 100.0;
                        m.mapAssets[kMapColor] = embAssetIdx;
                        m.mapGuids[kMapColor]  = scene.textureAssets()[embAssetIdx].uid;
                        for (u32 mi = 1u; mi < static_cast<u32>(scene.materials().size()); ++mi) {
                            if (scene.materials()[mi].mapAssets[kMapColor] == embAssetIdx &&
                                std::abs(scene.materials()[mi].l - 100.0) < 1e-4 &&
                                scene.materials()[mi].mapAssets == m.mapAssets) {
                                matId = mi;
                                break;
                            }
                        }
                        if (matId == kInvalidU32) matId = scene.addMaterialWithUndo(std::move(m));
                        editorUi.setActiveMaterialIndex(matId);
                    } else {
                        matId = applyTextureFileToMaterial(editorUi.pendingTexturePath(), kMapColor, 0u, true, false);
                    }
                    if (matId != kInvalidU32) {
                        scene.setEntityMaterialWithUndo({&hitId, 1}, matId);
                        scene.coalesceUndoEntriesSince(startDepth, "Assign Texture");
                        statusBanner = "Applied texture to " + scene.names()[scene.toDense(hitId)];
                        editorUi.showToast(statusBanner);
                    }
                }
            }
            break;
        }
        case ui::EditorHostEvent::ApplyCurvatureAtViewport: {
            const auto& pk = renderer.lastPick();
            if (pk.hitValid != 0u) {
                const EntityId hitId{pk.entityRaw};
                if (scene.isAlive(hitId)) toggleCurvatureTagWithUndo(hitId, true);
            }
            break;
        }
        case ui::EditorHostEvent::LoadEnvironmentHdri: {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenHdriDialog(mainWin.hwnd(), chosen)) {
                if (materials.loadEnvironmentImage(chosen)) {
                    const EntityId sel = scene.selectedEntity();
                    if (sel.isValid() && scene.isAlive(sel)) {
                        if (const auto* cp = scene.cameraParams(sel)) {
                            CameraParams next = *cp;
                            next.environment  = "image";
                            next.envImagePath = chosen.string();
                            scene.setCameraParams(sel, next, true);
                        }
                    }
                    pathTracer.resetAccumulation();
                    statusBanner = "Loaded HDRI: " + chosen.filename().string();
                } else {
                    statusBanner = "Failed to load HDRI image";
                }
            }
            break;
        }
        case ui::EditorHostEvent::CycleEnvironmentMode: {
            const u32 nextM = (materials.environmentMode() + 1u) % 3u;
            materials.setEnvironmentMode(nextM);
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                if (const auto* cp = scene.cameraParams(sel)) {
                    CameraParams next = *cp;
                    next.environment = (nextM == 1u) ? "off" : ((nextM == 2u) ? "image" : "default");
                    scene.setCameraParams(sel, next, true);
                }
            }
            pathTracer.resetAccumulation();
            statusBanner = (nextM == 1u) ? "Environment: OFF" : ((nextM == 2u) ? "Environment: HDRI Image" : "Environment: Studio Default");
            break;
        }
        case ui::EditorHostEvent::LinkExternalInstanceFile: {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Instance) {
                std::filesystem::path chosen;
                if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, false)) {
                    InstanceParams np{};
                    np.externalFile = pathToUtf8(chosen);
                    scene.setInstanceParams(sel, np, true);
                    std::vector<u32> changed;
                    std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
                    const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                    if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, true, changed, &statusBanner, &changedParts)) {
                        while (assets.meshlets.size() < assets.canonical.size()) {
                            const u32 idx = static_cast<u32>(assets.meshlets.size());
                            assets.spheres.push_back(assets.canonical[idx].sphere);
                            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                        }
                        for (u32 mi : changed) assets.rebuildMesh(mi);
                        gpuMeshesDirty = true;
                        notifyFileInstanceUpdate(changedParts);
                    }
                }
            }
            break;
        }
        case ui::EditorHostEvent::ReloadExternalInstances: {
            std::vector<u32> changed;
            std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
            const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
            if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, true, changed, &statusBanner, &changedParts)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : changed) assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
                if (!changedParts.empty()) notifyFileInstanceUpdate(changedParts);
                else editorUi.showToast("Updated files", 2.0);
            } else {
                statusBanner = "External File Instances up to date";
                editorUi.showToast("Up to date", 1.8);
            }
            break;
        }
        case ui::EditorHostEvent::ApplyMeshCreaseAngle: {
            std::vector<u32> creaseMeshes;
            resolveSelectedCreaseMeshes(creaseMeshes);
            const f32 targetDeg = std::clamp(editorUi.pendingCreaseDeg(), 0.0f, 180.0f);

            std::vector<EntityId> selEntities;
            auto addSelEnt = [&](EntityId eid) {
                if (eid.isValid() && scene.isAlive(eid) &&
                    std::find(selEntities.begin(), selEntities.end(), eid) == selEntities.end()) {
                    selEntities.push_back(eid);
                }
            };
            addSelEnt(scene.selectedEntity());
            for (EntityId e : scene.selectedEntities()) addSelEnt(e);

            if (!creaseMeshes.empty() || !selEntities.empty()) {
                auto captureCreaseBefore = [&]() {
                    creaseBeforeMeshes.clear();
                    creaseBeforeMeta.clear();
                    for (u32 mIdx : creaseMeshes) {
                        creaseBeforeMeshes.emplace_back(mIdx, assets.canonical[mIdx]);
                    }
                    for (EntityId eid : selEntities) {
                        if (!scene.isAlive(eid)) continue;
                        CreaseEntityMetaBefore m{};
                        m.guid = scene.guids()[scene.toDense(eid)];
                        bool any = false;
                        if (const auto* pp = scene.plantParams(eid)) { m.plant = *pp; any = true; }
                        if (const auto* sap = scene.stockAssetParams(eid)) { m.stock = *sap; any = true; }
                        if (any) creaseBeforeMeta.push_back(std::move(m));
                    }
                    creaseScrubCacheValid = true;
                };
                auto syncOwnerCreaseMeta = [&](f32 deg) {
                    for (EntityId eid : selEntities) {
                        if (!scene.isAlive(eid)) continue;
                        if (const auto* pp = scene.plantParams(eid)) {
                            plants::PlantParams next = *pp;
                            next.creaseAngleDeg = deg;
                            scene.setPlantParams(eid, next, false);
                        }
                        if (const auto* sap = scene.stockAssetParams(eid)) {
                            StockAssetParams next = *sap;
                            next.creaseAngleDeg = deg;
                            scene.setStockAssetParams(eid, next, false);
                        }
                    }
                };

                if (!editorUi.pendingCreaseRecordUndo()) {
                    if (!creaseScrubCacheValid) captureCreaseBefore();
                    // Check if Escape / focus-loss reverted crease to sentinel (< 0) or restored original snapshot
                    if (editorUi.pendingCreaseDeg() < 0.0f && creaseScrubCacheValid) {
                        for (const auto& m : creaseBeforeMeta) {
                            const EntityId eid = scene.findByGuid(m.guid);
                            if (!eid.isValid() || !scene.isAlive(eid)) continue;
                            if (m.plant) scene.setPlantParams(eid, *m.plant, false);
                            if (m.stock) scene.setStockAssetParams(eid, *m.stock, false);
                        }
                        for (const auto& [mIdx, beforeM] : creaseBeforeMeshes) {
                            applyMeshMutation(mIdx, beforeM);
                        }
                        creaseScrubCacheValid = false;
                        creaseBeforeMeshes.clear();
                        creaseBeforeMeta.clear();
                        break;
                    }
                    syncOwnerCreaseMeta(targetDeg);
                    for (u32 mIdx : creaseMeshes) {
                        assets.canonical[mIdx].creaseAngleDeg = targetDeg;
                        mesh_edit::recomputeCreaseNormalsPreservingUvs(assets.canonical[mIdx]);
                        assets.rebuildMesh(mIdx);
                    }
                    compTopoDirty  = true;
                    gpuMeshesDirty = true;
                } else {
                    const f32 beforeDegHint = editorUi.pendingCreaseBeforeDeg();
                    struct CreaseSnap {
                        u32           meshIdx;
                        CanonicalMesh before;
                        CanonicalMesh after;
                    };
                    std::vector<CreaseSnap> meshSnaps;
                    meshSnaps.reserve(creaseMeshes.size());
                    for (u32 mIdx : creaseMeshes) {
                        CanonicalMesh before = assets.canonical[mIdx];
                        bool foundCached = false;
                        if (creaseScrubCacheValid) {
                            for (const auto& [cmIdx, cmSnap] : creaseBeforeMeshes) {
                                if (cmIdx == mIdx) { before = cmSnap; foundCached = true; break; }
                            }
                        }
                        if (!foundCached && beforeDegHint >= 0.0f && std::abs(before.creaseAngleDeg - beforeDegHint) > 1e-4f) {
                            before.creaseAngleDeg = beforeDegHint;
                            mesh_edit::recomputeCreaseNormalsPreservingUvs(before);
                        }
                        assets.canonical[mIdx].creaseAngleDeg = targetDeg;
                        mesh_edit::recomputeCreaseNormalsPreservingUvs(assets.canonical[mIdx]);
                        assets.rebuildMesh(mIdx);
                        for (u32 s = 0; s < scene.count(); ++s) {
                            if (scene.meshIndices()[s] == mIdx) {
                                scene.setMeshIndex(scene.entityIds()[s], mIdx, assets.spheres[mIdx]);
                            }
                        }
                        meshSnaps.push_back({mIdx, std::move(before), assets.canonical[mIdx]});
                    }

                    struct MetaSnap {
                        Guid128                           guid;
                        std::optional<plants::PlantParams> beforePlant;
                        std::optional<plants::PlantParams> afterPlant;
                        std::optional<StockAssetParams>    beforeStock;
                        std::optional<StockAssetParams>    afterStock;
                    };
                    std::vector<MetaSnap> metaSnaps;
                    for (EntityId eid : selEntities) {
                        if (!scene.isAlive(eid)) continue;
                        MetaSnap ms{};
                        ms.guid = scene.guids()[scene.toDense(eid)];
                        const CreaseEntityMetaBefore* cachedM = nullptr;
                        if (creaseScrubCacheValid) {
                            for (const auto& cm : creaseBeforeMeta) {
                                if (cm.guid == ms.guid) { cachedM = &cm; break; }
                            }
                        }
                        bool anyMeta = false;
                        if (const auto* pp = scene.plantParams(eid)) {
                            plants::PlantParams bp = (cachedM && cachedM->plant) ? *cachedM->plant : *pp;
                            if (!cachedM && beforeDegHint >= 0.0f) bp.creaseAngleDeg = beforeDegHint;
                            plants::PlantParams ap = *pp;
                            ap.creaseAngleDeg = targetDeg;
                            scene.setPlantParams(eid, ap, false);
                            ms.beforePlant = std::move(bp);
                            ms.afterPlant  = std::move(ap);
                            anyMeta = true;
                        }
                        if (const auto* sap = scene.stockAssetParams(eid)) {
                            StockAssetParams bs = (cachedM && cachedM->stock) ? *cachedM->stock : *sap;
                            if (!cachedM && beforeDegHint >= 0.0f) bs.creaseAngleDeg = beforeDegHint;
                            StockAssetParams as = *sap;
                            as.creaseAngleDeg = targetDeg;
                            scene.setStockAssetParams(eid, as, false);
                            ms.beforeStock = std::move(bs);
                            ms.afterStock  = std::move(as);
                            anyMeta = true;
                        }
                        if (anyMeta) metaSnaps.push_back(std::move(ms));
                    }
                    creaseScrubCacheValid = false;
                    creaseBeforeMeshes.clear();
                    creaseBeforeMeta.clear();

                    compTopoDirty  = true;
                    gpuMeshesDirty = true;

                    u64 estBytes = 512u;
                    for (const auto& sn : meshSnaps) {
                        estBytes += (sn.before.positions.size() + sn.after.positions.size()) * sizeof(Vec3f) +
                                    (sn.before.indices.size() + sn.after.indices.size()) * sizeof(u32);
                    }
                    HistoryEntry he{};
                    he.label = "Crease Angle";
                    HistoryCustomOp op{};
                    op.approxBytes = estBytes;
                    op.undoFn = [&scene, &applyMeshMutation, meshSnaps, metaSnaps]() mutable {
                        for (const auto& ms : metaSnaps) {
                            const EntityId eid = scene.findByGuid(ms.guid);
                            if (!eid.isValid() || !scene.isAlive(eid)) continue;
                            if (ms.beforePlant) scene.setPlantParams(eid, *ms.beforePlant, false);
                            if (ms.beforeStock) scene.setStockAssetParams(eid, *ms.beforeStock, false);
                        }
                        for (const auto& sn : meshSnaps) applyMeshMutation(sn.meshIdx, sn.before);
                    };
                    op.redoFn = [&scene, &applyMeshMutation, meshSnaps, metaSnaps]() mutable {
                        for (const auto& ms : metaSnaps) {
                            const EntityId eid = scene.findByGuid(ms.guid);
                            if (!eid.isValid() || !scene.isAlive(eid)) continue;
                            if (ms.afterPlant) scene.setPlantParams(eid, *ms.afterPlant, false);
                            if (ms.afterStock) scene.setStockAssetParams(eid, *ms.afterStock, false);
                        }
                        for (const auto& sn : meshSnaps) applyMeshMutation(sn.meshIdx, sn.after);
                    };
                    he.ops.push_back(std::move(op));
                    scene.commitHistory(std::move(he));
                }
                statusBanner = "Crease Angle: " + std::to_string(static_cast<int>(std::lround(targetDeg))) + " deg";
            }
            break;
        }
        case ui::EditorHostEvent::ClearEntityUvTag:
            clearEntityUvTagWithUndo(editorUi.pendingUvClearEntity());
            break;
        case ui::EditorHostEvent::ApplyComponentCoordDelta: {
            Mat4d worldDelta = Mat4d::identity();
            bool useStretch = false, recordUndo = false, isRevert = false, isLive = false;
            Vec3d stretchAxis{}, stretchPivot{};
            f64 stretchRatio = 1.0;
            if (editorUi.consumePendingCompCoordDelta(worldDelta, useStretch, stretchAxis, stretchRatio, stretchPivot,
                                                      recordUndo, isRevert, isLive)) {
                EntityId owner{}; u32 mIdx = kInvalidU32;
                if (ensureComponentTopology(owner, mIdx) && !compSel.empty(editMode)) {
                    if (isRevert) {
                        if (hudCompScrubActive && hudCompScrubMeshIdx == mIdx) {
                            applyMeshMutation(mIdx, std::move(hudCompBeforeMesh));
                            compSel = hudCompBeforeSel;
                        }
                        hudCompScrubActive = false;
                        hudCompScrubMeshIdx = kInvalidU32;
                        break;
                    }
                    if (!hudCompScrubActive || hudCompScrubMeshIdx != mIdx) {
                        hudCompBeforeMesh   = assets.canonical[mIdx];
                        hudCompBeforeSel    = compSel;
                        hudCompAffLogVerts  = compSel.affectedLogicalVertices(assets.canonical[mIdx], compTopo, editMode);
                        hudCompScrubMeshIdx = mIdx;
                        hudCompScrubActive  = true;
                    }
                    const Mat4d& ownerWorld = scene.worldTransforms()[scene.toDense(owner)];
                    const Mat4d invOwnerW   = Mat4d::inverseAffine(ownerWorld);
                    Mat4d effWorldDelta = worldDelta;
                    if (useStretch) {
                        const Vec3d ax = normalize(stretchAxis);
                        const f64 k = stretchRatio - 1.0;
                        Mat4d stretchM = Mat4d::identity();
                        stretchM.m[0]  += k * ax.x * ax.x; stretchM.m[4] += k * ax.x * ax.y; stretchM.m[8]  += k * ax.x * ax.z;
                        stretchM.m[1]  += k * ax.y * ax.x; stretchM.m[5] += k * ax.y * ax.y; stretchM.m[9]  += k * ax.y * ax.z;
                        stretchM.m[2]  += k * ax.z * ax.x; stretchM.m[6] += k * ax.z * ax.y; stretchM.m[10] += k * ax.z * ax.z;
                        effWorldDelta = Mat4d::mulAffine(
                            Mat4d::translation(stretchPivot),
                            Mat4d::mulAffine(stretchM, Mat4d::translation(stretchPivot * -1.0)));
                    }
                    const Mat4d localDelta = Mat4d::mulAffine(invOwnerW, Mat4d::mulAffine(effWorldDelta, ownerWorld));
                    auto& cm = assets.canonical[mIdx];
                    const auto baseTopo = mesh_edit::LogicalMeshTopology::build(hudCompBeforeMesh);
                    mesh_edit::applyLogicalVertexDelta(cm, baseTopo, hudCompAffLogVerts, hudCompBeforeMesh.positions, localDelta);
                    if (recordUndo) {
                        mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
                        commitMeshMutationWithUndo(mIdx, std::move(hudCompBeforeMesh), "Edit Components", hudCompBeforeSel);
                        hudCompScrubActive  = false;
                        hudCompScrubMeshIdx = kInvalidU32;
                    } else {
                        assets.rebuildMesh(mIdx);
                        for (u32 s = 0; s < scene.count(); ++s) {
                            if (scene.meshIndices()[s] == mIdx) scene.setMeshIndex(scene.entityIds()[s], mIdx, assets.spheres[mIdx]);
                        }
                        compTopoDirty  = true;
                        gpuMeshesDirty = true;
                        if (!isLive) {
                            hudCompScrubActive  = false;
                            hudCompScrubMeshIdx = kInvalidU32;
                        }
                    }
                }
            }
            break;
        }
        case ui::EditorHostEvent::ApplySoftSelRadius:
            softSelectionRadius = editorUi.pendingSoftSelRadius();
            statusBanner = "Soft Selection Radius updated";
            break;
        case ui::EditorHostEvent::UvMeshEdited: {
            const u32 mi = editorUi.lastUvEditedMeshIndex();
            if (mi < assets.canonical.size()) {
                CanonicalMesh before{};
                if (editorUi.takeUvBeforeSnapshot(before) && !in.leftDown) {
                    commitMeshMutationWithUndo(mi, std::move(before), "Edit UVs");
                } else {
                    assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                }
            }
            break;
        }
        case ui::EditorHostEvent::SetModeSolid:          setActiveViewportShading(render::ShadingMode::Solid); break;
        case ui::EditorHostEvent::SetModeWire:           setActiveViewportShading(render::ShadingMode::SolidWire); break;
        case ui::EditorHostEvent::SetModeSolidIsoparms:  setActiveViewportShading(render::ShadingMode::SolidIsoparms); break;
        case ui::EditorHostEvent::SetModeWireframeOnly:  setActiveViewportShading(render::ShadingMode::Wireframe); break;
        case ui::EditorHostEvent::SetModeIsoparmsOnly:   setActiveViewportShading(render::ShadingMode::IsoparmsOnly); break;
        case ui::EditorHostEvent::SetModeMeshlets:       setActiveViewportShading(render::ShadingMode::Meshlets); break;
        case ui::EditorHostEvent::SetModeMotion:         setActiveViewportShading(render::ShadingMode::MotionVectors); break;
        case ui::EditorHostEvent::SetModeCurvature:      setActiveViewportShading(render::ShadingMode::Curvature); break;
        case ui::EditorHostEvent::SetModeRender:         setActiveViewportShading(render::ShadingMode::Render); break;
        case ui::EditorHostEvent::SetModeRenderWire:     setActiveViewportShading(render::ShadingMode::RenderWire); break;
        case ui::EditorHostEvent::SetModeRenderIsoparms: setActiveViewportShading(render::ShadingMode::RenderIsoparms); break;
        case ui::EditorHostEvent::SetModeOff:            setActiveViewportShading(render::ShadingMode::Off); break;
        case ui::EditorHostEvent::CycleSurfaceMode:      setActiveViewportShading(cycleSurfaceMode(activeViewportShadingRef())); pathTracer.resetAccumulation(); break;
        case ui::EditorHostEvent::CycleLinesMode:        setActiveViewportShading(cycleLinesMode(activeViewportShadingRef())); break;
        case ui::EditorHostEvent::CycleDlssMode:     cycleDlssMode(); break;
        case ui::EditorHostEvent::ToggleReflex:
            uiState.reflexMode = (uiState.reflexMode + 1u) % 3u;
            streamline.setReflexMode(uiState.reflexMode);
            break;
        case ui::EditorHostEvent::ToggleCoordSpace:  gizmo.toggleCoordSpace(); break;
        case ui::EditorHostEvent::TogglePivotEdit:   gizmo.togglePivotEdit(); break;
        case ui::EditorHostEvent::ToggleQuantize:    gizmo.toggleQuantize(); break;
        case ui::EditorHostEvent::ToggleSnap:        gizmo.toggleSnap(); break;
        case ui::EditorHostEvent::ToggleMarqueeMode: uiState.marqueeMode = !uiState.marqueeMode; break;
        case ui::EditorHostEvent::ToggleQuadView:
            quadView = !quadView;
            updatePaneRects();
            break;
        case ui::EditorHostEvent::CycleActiveViewKind: {
            const ViewKind cur = panes[activePaneIdx].cam.viewKind();
            panes[activePaneIdx].cam.setViewKind(static_cast<ViewKind>((static_cast<u8>(cur) + 1u) % 4u));
            pathTracer.resetAccumulation();
            break;
        }
        case ui::EditorHostEvent::SetEditModeObject:  applyEditModeSwitch(mesh_edit::EditMode::Object); break;
        case ui::EditorHostEvent::SetEditModeVertex:  applyEditModeSwitch(mesh_edit::EditMode::Vertex); break;
        case ui::EditorHostEvent::SetEditModeEdge:    applyEditModeSwitch(mesh_edit::EditMode::Edge); break;
        case ui::EditorHostEvent::SetEditModePolygon: applyEditModeSwitch(mesh_edit::EditMode::Polygon); break;
        case ui::EditorHostEvent::ComponentExtrude:      performComponentExtrude(); break;
        case ui::EditorHostEvent::ComponentDelete:       performComponentDelete(); break;
        case ui::EditorHostEvent::MeshCloseHole:         performMeshCloseHole(); break;
        case ui::EditorHostEvent::MeshBridge:            performMeshBridge(); break;
        case ui::EditorHostEvent::MeshSelectLoop:        performMeshSelectLoop(); break;
        case ui::EditorHostEvent::MeshSelectIsland:      performMeshSelectIsland(); break;
        case ui::EditorHostEvent::MeshInvertSelection:   performMeshInvertSelection(); break;
        case ui::EditorHostEvent::ToggleSoftSelection:   softSelectionEnabled = !softSelectionEnabled; statusBanner = softSelectionEnabled ? "Soft Selection ON" : "Soft Selection OFF"; break;
        case ui::EditorHostEvent::ToggleMeshLineCut: {
            const bool nextOn = !meshLineCutActive;
            cancelPolygonTools();
            meshLineCutActive = nextOn;
            statusBanner = meshLineCutActive ? "Line Cut: click or drag across mesh (V toggles Visible Only, Esc/RMB finishes)" : "Line Cut OFF";
            break;
        }
        case ui::EditorHostEvent::ToggleMeshLineCutVisibleOnly: meshLineCutVisibleOnly = !meshLineCutVisibleOnly; statusBanner = meshLineCutVisibleOnly ? "Line Cut: Visible Only ON" : "Line Cut: Cut Through"; break;
        case ui::EditorHostEvent::MeshAssignFaceMaterial:performMeshAssignFaceMaterial(); break;
        case ui::EditorHostEvent::SelectMaterialMaskPolygons: {
            EntityId owner{}; u32 mIdx = kInvalidU32;
            if (ensureComponentTopology(owner, mIdx)) {
                const auto& cm = assets.canonical[mIdx];
                u16 targetSlot = 0u;
                for (size_t pi = 0; pi < cm.materialPalette.size(); ++pi) {
                    if (cm.materialPalette[pi] == editorUi.activeMaterialIndex()) {
                        targetSlot = static_cast<u16>(pi + 1u);
                        break;
                    }
                }
                if (targetSlot == 0u && !cm.materialPalette.empty()) targetSlot = 1u;
                editMode = mesh_edit::EditMode::Polygon;
                compSel.clear();
                for (u32 t = 0; t < static_cast<u32>(cm.triMaterialIds.size()); ++t) {
                    if (targetSlot != 0u && cm.triMaterialIds[t] == targetSlot) compSel.faces.push_back(t);
                }
                compTopoDirty = true;
                statusBanner = "Selected " + std::to_string(compSel.faces.size()) + " masked polygon(s)";
            }
            break;
        }
        case ui::EditorHostEvent::ConnectOrMakeEditable: performConnectOrMakeEditable(); break;
        case ui::EditorHostEvent::ToggleHiZ:         uiState.enableHiZ = !uiState.enableHiZ; break;
        case ui::EditorHostEvent::ToggleAutoLod:     uiState.enableAutoLod = !uiState.enableAutoLod; break;
        case ui::EditorHostEvent::Populate10k:
            populateStressScene(scene, assets, renderer, 10000, jobs);
            if (pathTracer.isSupported()) dxrBlasDirty = true;
            for (auto& p : panes) p.cam.resetSurfaceMemory();
            editorUi.resetForNewScene();
            break;
        case ui::EditorHostEvent::Populate100k:
            populateStressScene(scene, assets, renderer, 100000, jobs);
            if (pathTracer.isSupported()) dxrBlasDirty = true;
            for (auto& p : panes) p.cam.resetSurfaceMemory();
            editorUi.resetForNewScene();
            break;
        case ui::EditorHostEvent::Populate500k:
            populateStressScene(scene, assets, renderer, 500000, jobs);
            if (pathTracer.isSupported()) dxrBlasDirty = true;
            for (auto& p : panes) p.cam.resetSurfaceMemory();
            editorUi.resetForNewScene();
            break;
        case ui::EditorHostEvent::UiScaleDown:       userUiScale = std::max(userUiScale - 0.125f, 0.75f); break;
        case ui::EditorHostEvent::UiScaleUp:         userUiScale = std::min(userUiScale + 0.125f, 2.0f); break;
        case ui::EditorHostEvent::ToggleVsync:       uiState.vsync = !uiState.vsync; break;
        case ui::EditorHostEvent::FrameSelected:     cmdBus.dispatch("view.frameSelection"); break;
        case ui::EditorHostEvent::DeleteSelected:    cmdBus.dispatch("scene.deleteSelected"); break;
        case ui::EditorHostEvent::GroupSelected:     statusBanner = cmdBus.dispatch("scene.group", {{"ids", scene.selectedRoots()}}).message; break;
        case ui::EditorHostEvent::UngroupSelected:   statusBanner = cmdBus.dispatch("scene.ungroup").message; break;
        case ui::EditorHostEvent::SelectChildren: {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                auto kids = scene.childrenOf(sel);
                if (!kids.empty()) {
                    scene.setSelection(kids);
                    statusBanner = "Selected " + std::to_string(kids.size()) + " child(ren)";
                }
            }
            break;
        }
        case ui::EditorHostEvent::DuplicateSelected: statusBanner = cmdBus.dispatch("scene.duplicate", {{"ids", scene.selectedRoots()}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateInstance:    statusBanner = cmdBus.dispatch("scene.createInstance").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSymmetry:    statusBanner = cmdBus.dispatch("scene.createSymmetry").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCloner:      statusBanner = cmdBus.dispatch("scene.createCloner").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateLight:       statusBanner = cmdBus.dispatch("scene.createLight").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateTarget:      statusBanner = cmdBus.dispatch("scene.createTarget").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCamera: {
            // Place new Camera at current main Perspective pose (+X forward, +Y up, +Z = -right)!
            const ViewportCamera& p0 = panes[0].cam;
            const Vec3f rF = p0.right(), uF = p0.up(), fF = p0.forward();
            const Vec3d pos = p0.positionWorld();
            Mat4d camPose = Mat4d::identity();
            camPose.m[0] = fF.x;  camPose.m[1] = fF.y;  camPose.m[2] = fF.z;
            camPose.m[4] = uF.x;  camPose.m[5] = uF.y;  camPose.m[6] = uF.z;
            camPose.m[8] = -rF.x; camPose.m[9] = -rF.y; camPose.m[10] = -rF.z;
            camPose.m[12] = pos.x; camPose.m[13] = pos.y; camPose.m[14] = pos.z;
            statusBanner = cmdBus.dispatch("scene.createCamera", {{"local", camPose}}).message;
            editorUi.scrollToSelected(scene);
            // Frame contract (OP-14.02): Creating a Camera activates it and promotes Perspective ONLY from Solid* -> Render*!
            const EntityId newCam = scene.selectedEntity();
            if (newCam.isValid() && scene.isAlive(newCam) && scene.kinds()[scene.toDense(newCam)] == EntityKind::Camera) {
                activeCameraEntity = newCam;
                lookThroughCamera  = true;
                syncViewportFromCameraEntity(newCam, panes[0].cam);
                if (const auto* cp = scene.cameraParams(newCam); cp && cp->usePathTracer && cp->realtime && pathTracer.isSupported()) {
                    panes[0].shadingMode = promoteSolidToRender(panes[0].shadingMode);
                    uiState.shadingMode  = activeViewportShadingRef();
                    lastActiveCamRtEnt   = newCam;
                    lastActiveCamLiveRt  = true;
                }
            }
            break;
        }
        case ui::EditorHostEvent::CreateUnite:       statusBanner = cmdBus.dispatch("cad.createUnite").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateBolt:        statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("bolt")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateNut:         statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("nut")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateWasher:      statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("washer")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateGear:        statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("gear")},   {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateTextSpline:  statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("text")},   {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreatePlant:       statusBanner = cmdBus.dispatch("plant.create", {{"preset", std::string("oak")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateStockCar:    spawnStockAsset("car"); break;
        case ui::EditorHostEvent::CreateStockHuman:  spawnStockAsset("human"); break;
        case ui::EditorHostEvent::ReloadStockAsset:  if (scene.selectedEntity().isValid()) reloadStockAsset(scene.selectedEntity()); break;
        case ui::EditorHostEvent::RescaleUp:         statusBanner = cmdBus.dispatch("scene.rescale", {{"factor", 10.0}}).message; break;
        case ui::EditorHostEvent::RescaleDown:       statusBanner = cmdBus.dispatch("scene.rescale", {{"factor", 0.1}}).message; break;
        case ui::EditorHostEvent::AutoPivot: {
            const Vec3d eyeW = panes[activePaneIdx].cam.positionWorld();
            const EntityId apSpline = syncSplineSelOwner();
            EntityId apCompOwner{};
            u32 apCompMesh = kInvalidU32;
            const bool apHasComp = ensureComponentTopology(apCompOwner, apCompMesh);
            if (editMode != mesh_edit::EditMode::Object && apSpline.isValid() && !splineSel.empty()) {
                if (const auto* sd = scene.splineData(apSpline)) {
                    const Mat4d& sw = scene.worldTransforms()[scene.toDense(apSpline)];
                    const auto aff = splineSel.affectedVertices(sd->cage);
                    Vec3d bMin{1e30, 1e30, 1e30}, bMax{-1e30, -1e30, -1e30};
                    auto pushPt = [&](Vec3d p) {
                        bMin.x = std::min(bMin.x, p.x); bMin.y = std::min(bMin.y, p.y); bMin.z = std::min(bMin.z, p.z);
                        bMax.x = std::max(bMax.x, p.x); bMax.y = std::max(bMax.y, p.y); bMax.z = std::max(bMax.z, p.z);
                    };
                    if (splineSel.activeHandle.isValid() && splineSel.activeHandle.segIdx < sd->cage.segments.size()) {
                        const auto& seg = sd->cage.segments[splineSel.activeHandle.segIdx];
                        const u32 vi = splineSel.activeHandle.isStart ? seg.a : seg.b;
                        const Vec3d h = splineSel.activeHandle.isStart ? seg.ha : seg.hb;
                        if (vi < sd->cage.vertices.size()) pushPt(sw.transformPoint(sd->cage.vertices[vi].pos + h));
                    } else {
                        for (u32 vi : aff) {
                            if (vi < sd->cage.vertices.size()) pushPt(sw.transformPoint(sd->cage.vertices[vi].pos));
                        }
                        if (aff.size() == 1 && aff[0] < sd->cage.vertices.size()) {
                            const Vec3d vp = sd->cage.vertices[aff[0]].pos;
                            for (const auto& seg : sd->cage.segments) {
                                if (seg.a == aff[0] && length(seg.ha) > 1e-9) pushPt(sw.transformPoint(vp + seg.ha));
                                if (seg.b == aff[0] && length(seg.hb) > 1e-9) pushPt(sw.transformPoint(vp + seg.hb));
                            }
                        }
                    }
                    if (bMin.x <= bMax.x) {
                        Vec3d best = bMin;
                        f64 bestD2 = -1.0;
                        for (int mask = 0; mask < 8; ++mask) {
                            const Vec3d c{(mask & 1) ? bMax.x : bMin.x, (mask & 2) ? bMax.y : bMin.y, (mask & 4) ? bMax.z : bMin.z};
                            const f64 d2 = dot(c - eyeW, c - eyeW);
                            if (d2 > bestD2) { bestD2 = d2; best = c; }
                        }
                        const Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                                ? Mat4d::polarDecomposeBasis(sw)
                                                : Mat4d::identity();
                        gizmo.setTempComponentPivot(best, basis);
                        statusBanner = "Auto Pivot updated";
                        break;
                    }
                }
            } else if (editMode != mesh_edit::EditMode::Object && apHasComp && !compSel.empty(editMode)) {
                const auto aff = compSel.affectedLogicalVertices(assets.canonical[apCompMesh], compTopo, editMode);
                const Mat4d& ow = scene.worldTransforms()[scene.toDense(apCompOwner)];
                Vec3d bMin{1e30, 1e30, 1e30}, bMax{-1e30, -1e30, -1e30};
                for (u32 lv : aff) {
                    if (lv >= compTopo.logicalPositions.size()) continue;
                    const Vec3f& lp = compTopo.logicalPositions[lv];
                    const Vec3d wp = ow.transformPoint({lp.x, lp.y, lp.z});
                    bMin.x = std::min(bMin.x, wp.x); bMin.y = std::min(bMin.y, wp.y); bMin.z = std::min(bMin.z, wp.z);
                    bMax.x = std::max(bMax.x, wp.x); bMax.y = std::max(bMax.y, wp.y); bMax.z = std::max(bMax.z, wp.z);
                }
                if (bMin.x <= bMax.x) {
                    Vec3d best = bMin;
                    f64 bestD2 = -1.0;
                    for (int mask = 0; mask < 8; ++mask) {
                        const Vec3d c{(mask & 1) ? bMax.x : bMin.x, (mask & 2) ? bMax.y : bMin.y, (mask & 4) ? bMax.z : bMin.z};
                        const f64 d2 = dot(c - eyeW, c - eyeW);
                        if (d2 > bestD2) { bestD2 = d2; best = c; }
                    }
                    const Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                            ? Mat4d::polarDecomposeBasis(ow)
                                            : Mat4d::identity();
                    gizmo.setTempComponentPivot(best, basis);
                    statusBanner = "Auto Pivot updated";
                    break;
                }
            }
            statusBanner = cmdBus.dispatch("scene.autoPivot", {{"eye", eyeW}}).message;
            break;
        }
        case ui::EditorHostEvent::CreateSplineCircle:statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("circle")}, {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSplineSquare:statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("square")}, {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSplineHelix: statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("helix")},  {"viewKind", static_cast<u32>(panes[activePaneIdx].cam.viewKind())}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateExtrude:     statusBanner = cmdBus.dispatch("cad.createExtrude").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateLathe:       statusBanner = cmdBus.dispatch("cad.createLathe").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSweep:       statusBanner = cmdBus.dispatch("cad.createSweep").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateBoolean:     statusBanner = cmdBus.dispatch("cad.createBoolean", {{"op", 1u}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::SplineToggleSmooth:performSplineToggleSmooth(); break;
        case ui::EditorHostEvent::SplineSubdivideSeg:performSplineSubdivideSeg(); break;
        case ui::EditorHostEvent::SplineExtrudeSeg:  performSplineExtrudeSeg(); break;
        case ui::EditorHostEvent::SplineDeleteSel:   performSplineDeleteSel(); break;
        case ui::EditorHostEvent::SplineOutline:     performSplineOutline(-1.0, true); break;
        case ui::EditorHostEvent::SplineBevel:       performSplineBevel(-1.0, true); break;
        case ui::EditorHostEvent::SplineToggleBorder:performSplineToggleBorder(); break;
        case ui::EditorHostEvent::SplineEqualHandles:performSplineHandlesMode(true); break;
        case ui::EditorHostEvent::SplineHardHandles: performSplineHandlesMode(false); break;
        case ui::EditorHostEvent::MorphAddTag:       performMorphAddTag(); break;
        case ui::EditorHostEvent::MorphCapturePose:  performMorphCapturePose(); break;
        case ui::EditorHostEvent::MorphUpdateActivePose: performMorphUpdateActivePose(); break;
        case ui::EditorHostEvent::PhysicsPinSelectedVerts:
        case ui::EditorHostEvent::PhysicsUnpinSelectedVerts: {
            const EntityId sel = scene.selectedEntity();
            const bool doPin = (hostEv == ui::EditorHostEvent::PhysicsPinSelectedVerts);
            if (sel.isValid() && scene.isAlive(sel)) {
                auto* pt = scene.physicsTag(sel);
                const EntityId spSrc = scene.resolveSplineSource(sel);
                const auto* sd = spSrc.isValid() ? scene.splineData(spSrc) : nullptr;
                if (pt && sd) {
                    const SplinePhysicsTag beforePt = *pt;
                    std::vector<u32> verts = splineSel.vertices;
                    if (verts.empty() && !sd->cage.vertices.empty()) {
                        if (doPin) verts.push_back(0u);
                        else { for (u32 i = 0; i < sd->cage.vertices.size(); ++i) verts.push_back(i); }
                    }
                    pt->pinVertices(verts, doPin, sd->cage.vertices.size(), &sd->cage);
                    const SplinePhysicsTag afterPt = *pt;
                    const Guid128 ownerG = scene.guids()[scene.toDense(sel)];
                    HistoryEntry he{}; he.label = doPin ? "Pin Physics Vertices" : "Unpin Physics Vertices";
                    HistoryCustomOp op{}; op.approxBytes = 256u;
                    op.undoFn = [s = &scene, ownerG, beforePt]() { if (EntityId e = s->findByGuid(ownerG); e.isValid()) if (auto* p = s->physicsTag(e)) *p = beforePt; };
                    op.redoFn = [s = &scene, ownerG, afterPt]()  { if (EntityId e = s->findByGuid(ownerG); e.isValid()) if (auto* p = s->physicsTag(e)) *p = afterPt;  };
                    he.ops.push_back(std::move(op));
                    scene.commitHistory(std::move(he));
                    statusBanner = (doPin ? "Pinned " : "Unpinned ") + std::to_string(verts.size()) + " physics vertices";
                    editorUi.showToast(statusBanner);
                }
            }
            break;
        }
        case ui::EditorHostEvent::PhysicsBindCollider: {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                if (auto* pt = scene.physicsTag(sel)) {
                    EntityId colEnt = EntityId::invalid();
                    // Prefer another selected entity, else pick the last non-spline mesh/solid in scene
                    for (u32 i = 0; i < scene.count(); ++i) {
                        const EntityId eid = scene.entityIds()[i];
                        if (eid == sel) continue;
                        if ((scene.flags()[i] & kEntitySelected) != 0) { colEnt = eid; break; }
                    }
                    if (!colEnt.isValid()) {
                        for (i32 i = static_cast<i32>(scene.count()) - 1; i >= 0; --i) {
                            const EntityId eid = scene.entityIds()[static_cast<u32>(i)];
                            if (eid == sel) continue;
                            const EntityKind ek = scene.kinds()[static_cast<u32>(i)];
                            if (ek == EntityKind::Mesh || ek == EntityKind::ParamSolid) { colEnt = eid; break; }
                        }
                    }
                    if (colEnt.isValid() && scene.isAlive(colEnt)) {
                        const Guid128 cg = scene.guids()[scene.toDense(colEnt)];
                        if (std::find(pt->colliderEntityGuids.begin(), pt->colliderEntityGuids.end(), cg) == pt->colliderEntityGuids.end()) {
                            const SplinePhysicsTag beforePt = *pt;
                            pt->colliderEntityGuids.push_back(cg);
                            const SplinePhysicsTag afterPt = *pt;
                            const Guid128 ownerG = scene.guids()[scene.toDense(sel)];
                            HistoryEntry he{};
                            he.label = "Bind Physics Collider";
                            HistoryCustomOp op{};
                            op.approxBytes = 128u;
                            op.undoFn = [s = &scene, ownerG, beforePt]() {
                                if (EntityId e = s->findByGuid(ownerG); e.isValid()) {
                                    if (auto* p = s->physicsTag(e)) *p = beforePt;
                                }
                            };
                            op.redoFn = [s = &scene, ownerG, afterPt]() {
                                if (EntityId e = s->findByGuid(ownerG); e.isValid()) {
                                    if (auto* p = s->physicsTag(e)) *p = afterPt;
                                }
                            };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                        statusBanner = "Bound physics collider: " + scene.names()[scene.toDense(colEnt)];
                    } else {
                        statusBanner = "Select or add a mesh collider entity";
                    }
                    editorUi.showToast(statusBanner);
                }
            }
            break;
        }
        case ui::EditorHostEvent::CurvatureAttachToggle: {
            toggleCurvatureTagWithUndo(scene.selectedEntity(), false);
            break;
        }
        case ui::EditorHostEvent::LoadMaterialTexture: loadMaterialTexture(kMapColor); break;
        case ui::EditorHostEvent::CameraToggleLookThrough: {
            const EntityId sel = scene.selectedEntity();
            if (lookThroughCamera) {
                lookThroughCamera = false;
                panes[activePaneIdx].cam.setRollRad(0.0);
                statusBanner = "Exited Camera View";
            } else if (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Camera) {
                activeCameraEntity = sel;
                lookThroughCamera  = true;
                syncViewportFromCameraEntity(activeCameraEntity, panes[activePaneIdx].cam);
                statusBanner = "Looking through " + scene.names()[scene.toDense(sel)];
            }
            break;
        }
        case ui::EditorHostEvent::CameraCancelExport: {
            exportCancelRequested = true;
            break;
        }
        case ui::EditorHostEvent::CameraExportViewPng: {
            const EntityId sel = scene.selectedEntity();
            EntityId camEnt = (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Camera)
                                  ? sel : activeCameraEntity;
            if (!camEnt.isValid() || !scene.isAlive(camEnt)) { statusBanner = "Select a Camera to Export View PNG"; break; }
            std::filesystem::path chosen;
            if (!gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, L"view.png")) break;
            if (lowerExtension(chosen) != ".png") chosen.replace_extension(".png");
            const CameraParams cp = scene.cameraParams(camEnt) ? *scene.cameraParams(camEnt) : CameraParams{};
            const Vec4f r0 = panes[0].rectPx;
            const u32 vw = std::clamp<u32>(static_cast<u32>(std::max(1.0f, r0.z - r0.x)), 8u, 8192u);
            const u32 vh = std::clamp<u32>(static_cast<u32>(std::max(1.0f, r0.w - r0.y)), 8u, 8192u);
            exportCancelRequested = false;
            activeExportKind = 1u;
            activeExportPct  = 0u;
            std::vector<u8> rgba;
            const bool rendered = renderCameraFrameSync(
                camEnt, vw, vh, cp, static_cast<u32>(cpuInstances.size()), uiState.ptDenoiser, uiState.dlssQuality, rgba,
                [&](u32 done, u32 total) { activeExportPct = total > 0u ? std::min<u32>(99u, (done * 100u) / total) : 0u; });
            activeExportKind = 0u;
            activeExportPct  = 0u;
            const bool saved = rendered && render::VisBufRenderer::saveRgbaToPngFile(chosen, vw, vh, rgba);
            statusBanner = exportCancelRequested ? "View PNG export cancelled"
                         : saved ? ("Exported " + std::to_string(vw) + "x" + std::to_string(vh) + " View PNG")
                                 : "View PNG export failed";
            editorUi.showToast(statusBanner);
            break;
        }
        case ui::EditorHostEvent::CameraRenderPng: {
            const EntityId sel = scene.selectedEntity();
            EntityId camEnt = (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Camera)
                                  ? sel : activeCameraEntity;
            if (!camEnt.isValid() || !scene.isAlive(camEnt)) { statusBanner = "Select a Camera to Render PNG"; break; }
            std::filesystem::path chosen;
            if (!gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, L"render.png")) break;
            if (lowerExtension(chosen) != ".png") chosen.replace_extension(".png");
            // Ensure Camera is enabled and pending CAD/materials are flushed before capture!
            if ((scene.flags()[scene.toDense(camEnt)] & kEntityEnabled) == 0u) {
                scene.setEnabled(camEnt, true);
                scene.evaluateHierarchy(jobs);
            }
            materials.syncFromScene(scene, exePlayerMode ? exePlayerFilesRoot
                                                     : (currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path()));
            const CameraParams cp = scene.cameraParams(camEnt) ? *scene.cameraParams(camEnt) : CameraParams{};
            const u32 rw = std::clamp(cp.resX, 8u, 8192u);
            const u32 rh = std::clamp(cp.resY, 8u, 8192u);
            exportCancelRequested = false;
            activeExportKind = 2u;
            activeExportPct  = 0u;
            std::vector<u8> rgba;
            const bool rendered = renderCameraFrameSync(
                camEnt, rw, rh, cp, static_cast<u32>(cpuInstances.size()), uiState.ptDenoiser, uiState.dlssQuality, rgba,
                [&](u32 done, u32 total) { activeExportPct = total > 0u ? std::min<u32>(99u, (done * 100u) / total) : 0u; });
            activeExportKind = 0u;
            activeExportPct  = 0u;
            const bool saved = rendered && render::VisBufRenderer::saveRgbaToPngFile(chosen, rw, rh, rgba);
            statusBanner = exportCancelRequested ? "Image PNG export cancelled"
                         : saved ? ("Rendered " + std::to_string(rw) + "x" + std::to_string(rh) + " (" + std::to_string(cp.samples) + " spp) PNG")
                                 : "Camera PNG render failed";
            editorUi.showToast(statusBanner);
            break;
        }
        case ui::EditorHostEvent::CameraRenderVideo: {
            const EntityId sel = scene.selectedEntity();
            EntityId camEnt = (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Camera)
                                  ? sel : activeCameraEntity;
            if (!camEnt.isValid() || !scene.isAlive(camEnt)) { statusBanner = "Select a Camera to Render Video"; break; }
            std::filesystem::path chosen;
            if (!gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, L"render.mp4")) break;
            if (lowerExtension(chosen) != ".mp4" && lowerExtension(chosen) != ".avi") chosen.replace_extension(".mp4");
            const CameraParams cp = scene.cameraParams(camEnt) ? *scene.cameraParams(camEnt) : CameraParams{};
            const u32 rw = std::clamp(cp.resX, 16u, 4096u);
            const u32 rh = std::clamp(cp.resY, 16u, 4096u);
            const auto& tl = scene.animation().timeline();
            const i32 fStart = static_cast<i32>(std::floor(tl.startFrame));
            const i32 fEnd   = std::max(fStart, static_cast<i32>(std::ceil(tl.endFrame)));
            const u32 totalFrames = static_cast<u32>(fEnd - fStart + 1);
            constexpr u32 kFixedVideoFps = 60u;
            const f64 savedFrame   = tl.currentFrame;
            const bool wasPlaying  = tl.playing;
            scene.animation().timeline().playing = false;

            render::Mp4VideoWriter videoWriter;
            std::filesystem::path actualOutPath;
            std::string writerErr;
            if (!videoWriter.open(chosen, rw, rh, kFixedVideoFps, &actualOutPath, &writerErr)) {
                scene.animation().timeline().playing = wasPlaying;
                statusBanner = "Video encoder init failed: " + writerErr;
                editorUi.showToast(statusBanner);
                break;
            }

            exportCancelRequested = false;
            activeExportKind = 3u;
            activeExportPct  = 0u;
            bool okStream = true;

            auto evalFrameAndSync = [&](i32 fi) {
                scene.animation().timeline().currentFrame = static_cast<f64>(fi);
                scene.animation().evaluateIntoScene(scene, static_cast<f64>(fi));
                if (!scene.animation().pointTracks().empty()) {
                    std::vector<u32> pdReb;
                    if (scene.animation().evaluatePointDeforms(scene, assets.canonical, static_cast<f64>(fi), &pdReb)) {
                        updateDeformedMeshesFast(pdReb);
                    }
                }
                scene.evaluateHierarchy(jobs);
                if (scene.hasActivePhysics()) {
                    std::vector<u32> physReb;
                    if (scene.stepSplinePhysics(1.0 / 60.0, assets.canonical, physReb, gpuPatchFn)) {
                        bool addedNewMesh = false;
                        while (assets.meshlets.size() < assets.canonical.size()) {
                            const u32 idx = static_cast<u32>(assets.meshlets.size());
                            assets.spheres.push_back(assets.canonical[idx].sphere);
                            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                            addedNewMesh = true;
                        }
                        if (addedNewMesh) gpuMeshesDirty = true;
                        updateDeformedMeshesFast(physReb);
                    }
                }
                if (scene.hasCadGenerators()) {
                    std::vector<u32> rebuilt;
                    if (scene.evaluateCadGenerators(assets.canonical, rebuilt, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                        bool addedNewMesh = false;
                        while (assets.meshlets.size() < assets.canonical.size()) {
                            const u32 idx = static_cast<u32>(assets.meshlets.size());
                            assets.spheres.push_back(assets.canonical[idx].sphere);
                            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                            addedNewMesh = true;
                        }
                        if (addedNewMesh) gpuMeshesDirty = true;
                        std::sort(rebuilt.begin(), rebuilt.end());
                        rebuilt.erase(std::unique(rebuilt.begin(), rebuilt.end()), rebuilt.end());
                        updateDeformedMeshesFast(rebuilt);
                    }
                }
                if (!gpuMeshesDirty &&
            (scene.structureRevision() != lastAssetGcStructRev ||
             scene.historyEvictionRevision() != lastAssetGcHistRev)) {
            syncAssetGarbage();
        }
        if (gpuMeshesDirty) syncGpuMeshes();
                materials.syncFromScene(scene, exePlayerMode ? exePlayerFilesRoot
                                                     : (currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path()));
                const bool fu = scene.syncGpuInstances(scene.gpuOrigin(), jobs, cpuInstances, dirtySlots);
                scene.collectGpuLights(gpuLights);
                dx12.waitIdle();
                auto* scmd = dx12.beginFrameCommands(0u);
                renderer.syncInstances(scmd, 0u, cpuInstances, fu, dirtySlots);
                renderer.syncLights(scmd, 0u, gpuLights);
                dx12.submitFrameCommands(0u);
                dx12.waitIdle();
            };

            // Restore physics to rest and preroll from frame 0 so simulation settles deterministically!
            if (scene.hasActivePhysics()) {
                scene.restoreAllSplinePhysicsToRest();
                if (fStart > 0) {
                    for (i32 pre = 0; pre < fStart && !exportCancelRequested; ++pre) {
                        evalFrameAndSync(pre);
                        pumpExportCancelEvents();
                    }
                }
            }

            std::vector<u8> fr;
            for (i32 fi = fStart; fi <= fEnd; ++fi) {
                if (!pumpExportCancelEvents()) break;
                evalFrameAndSync(fi);
                const u32 fIdx = static_cast<u32>(fi - fStart);
                const bool okFrame = renderCameraFrameSync(
                    camEnt, rw, rh, cp, static_cast<u32>(cpuInstances.size()), uiState.ptDenoiser, uiState.dlssQuality, fr,
                    [&](u32 done, u32 total) {
                        const f64 frac = (static_cast<f64>(fIdx) + (total > 0u ? static_cast<f64>(done) / static_cast<f64>(total) : 1.0)) /
                                         static_cast<f64>(std::max<u32>(totalFrames, 1u));
                        activeExportPct = static_cast<u32>(std::clamp(std::floor(frac * 100.0), 0.0, 99.0));
                    });
                if (!okFrame || !videoWriter.writeFrameRgba(fr.data(), rw, rh)) {
                    okStream = false;
                    break;
                }
            }

            bool saved = false;
            const u32 writtenFrames = videoWriter.framesWritten();
            const bool wasMp4 = videoWriter.isMp4();
            if (exportCancelRequested || !okStream) {
                videoWriter.cancel();
            } else {
                saved = videoWriter.finalize();
            }
            activeExportKind = 0u;
            activeExportPct  = 0u;

            // Unconditionally restore timeline frame, playback state, point deforms & CAD generators!
            scene.animation().timeline().currentFrame = savedFrame;
            scene.animation().timeline().playing      = wasPlaying;
            scene.animation().evaluateIntoScene(scene, savedFrame);
            if (!scene.animation().pointTracks().empty()) {
                std::vector<u32> pdReb;
                if (scene.animation().evaluatePointDeforms(scene, assets.canonical, savedFrame, &pdReb)) {
                    for (u32 mi : pdReb) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                }
            }
            scene.evaluateHierarchy(jobs);
            if (scene.hasCadGenerators()) {
                std::vector<u32> rebuilt;
                if (scene.evaluateCadGenerators(assets.canonical, rebuilt, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                    for (u32 mi : rebuilt) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                }
            }
            if (!gpuMeshesDirty &&
            (scene.structureRevision() != lastAssetGcStructRev ||
             scene.historyEvictionRevision() != lastAssetGcHistRev)) {
            syncAssetGarbage();
        }
        if (gpuMeshesDirty) syncGpuMeshes();

            statusBanner = exportCancelRequested ? "Video export cancelled"
                         : saved ? ("Rendered " + std::to_string(writtenFrames) + " frames (" + std::to_string(rw) + "x" +
                                    std::to_string(rh) + " @ 60 fps) " + (wasMp4 ? "MP4 (H.264)" : "AVI"))
                                 : "Camera Video render failed";
            editorUi.showToast(statusBanner);
            break;
        }
        case ui::EditorHostEvent::UvProjectionEdited: {
            EntityId uvEnt = EntityId::invalid();
            Mat4d beforeP{}, afterP{};
            bool beforeHad = false, recUndo = false;
            if (editorUi.consumeUvProjectionChanged(uvEnt, beforeP, afterP, beforeHad, recUndo)) {
                bool matsEqual = true;
                for (int mi = 0; mi < 16; ++mi) {
                    if (std::abs(beforeP.m[mi] - afterP.m[mi]) > 1e-12) { matsEqual = false; break; }
                }
                const bool isRevert = (!recUndo && matsEqual);
                applyUvProjectionLiveOrUndo(uvEnt, beforeHad, beforeP, isRevert ? beforeHad : true, afterP, recUndo);
            }
            break;
        }
        case ui::EditorHostEvent::MeshRetopoQem:     performMeshRetopo(false); break;
        case ui::EditorHostEvent::MeshIsotropicRemesh: performMeshRetopo(true); break;
        case ui::EditorHostEvent::MeshSubdivide:     performMeshSubdivide(); break;
        case ui::EditorHostEvent::MeshTaubinSmooth:  performMeshTaubinSmooth(); break;
        case ui::EditorHostEvent::MeshSlicePlane:    performMeshSlicePlane(); break;
        case ui::EditorHostEvent::UvSmartUnwrap:     performUvProjection(uv_tools::UvProjectionKind::SmartUnwrap); break;
        case ui::EditorHostEvent::UvProjectBox:      performUvProjection(uv_tools::UvProjectionKind::Box); break;
        case ui::EditorHostEvent::UvProjectPlanar:   performUvProjection(uv_tools::UvProjectionKind::PlanarBestFit); break;
        case ui::EditorHostEvent::UvProjectCylindrical: performUvProjection(uv_tools::UvProjectionKind::Cylindrical); break;
        case ui::EditorHostEvent::UvProjectSpherical:performUvProjection(uv_tools::UvProjectionKind::Spherical); break;
        case ui::EditorHostEvent::UvExportTemplatePng: {
            const EntityId sel = scene.selectedEntity();
            if (!sel.isValid() || !scene.isAlive(sel)) { statusBanner = "Select a mesh to export UV PNG"; break; }
            const u32 mi = scene.meshIndices()[scene.toDense(sel)];
            if (mi >= assets.canonical.size()) { statusBanner = "Selected object has no mesh"; break; }
            std::filesystem::path chosen;
            if (!gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, L"uv_template.png")) break;
            if (lowerExtension(chosen) != ".png") chosen.replace_extension(".png");
            std::vector<u8> rgba;
            const bool ok = uv_tools::renderUvTemplateRgba(assets.canonical[mi], 1024u, 1024u, rgba, false) &&
                            render::VisBufRenderer::saveRgbaToPngFile(chosen, 1024u, 1024u, rgba);
            statusBanner = ok ? ("Exported 1024x1024 UV template: " + chosen.filename().string()) : "UV template export failed";
            editorUi.showToast(statusBanner);
            break;
        }
        case ui::EditorHostEvent::ImportCustomTexture: {
            std::filesystem::path texPath;
            if (gpu::Win32Window::showOpenTextureDialog(mainWin.hwnd(), texPath)) {
                std::ifstream tf(texPath, std::ios::binary | std::ios::ate);
                if (tf) {
                    const std::streamsize sz = tf.tellg();
                    if (sz > 0 && sz <= 64 * 1024 * 1024) {
                        tf.seekg(0, std::ios::beg);
                        TextureAssetRecord rec{};
                        rec.uid  = Guid128{};
                        rec.path = texPath.string();
                        rec.encodedBytes.resize(static_cast<size_t>(sz));
                        tf.read(reinterpret_cast<char*>(rec.encodedBytes.data()), sz);
                        scene.addTextureAsset(std::move(rec));
                        scene.bumpMaterialRevision();
                        statusBanner = "Imported texture: " + texPath.filename().string();
                        editorUi.showToast(statusBanner);
                    }
                }
            }
            break;
        }
        case ui::EditorHostEvent::AnimSetKey:        statusBanner = cmdBus.dispatch("anim.setKey").message; break;
        case ui::EditorHostEvent::AnimDeleteKey:     statusBanner = cmdBus.dispatch("anim.deleteKey").message; break;
        case ui::EditorHostEvent::AnimRemoveTracks: {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                if (scene.animation().removeAllTracksForWithUndo(scene, scene.guids()[scene.toDense(sel)])) {
                    statusBanner = "Removed animation tracks";
                    editorUi.showToast(statusBanner);
                }
            }
            break;
        }
        case ui::EditorHostEvent::AnimTogglePlay:    statusBanner = cmdBus.dispatch("anim.togglePlay").message; break;
        case ui::EditorHostEvent::AnimToggleLoop:    statusBanner = cmdBus.dispatch("anim.toggleLoop").message; break;
        case ui::EditorHostEvent::AnimPrevKey: {
            std::vector<Guid128> selGuids;
            for (EntityId eid : scene.selectedEntities()) {
                if (scene.isAlive(eid)) selGuids.push_back(scene.guids()[scene.toDense(eid)]);
            }
            const f64 f = scene.animation().findPrevKeyFrame(scene.animation().timeline().currentFrame, selGuids);
            statusBanner = cmdBus.dispatch("anim.setFrame", {{"frame", f}}).message;
            break;
        }
        case ui::EditorHostEvent::AnimNextKey: {
            std::vector<Guid128> selGuids;
            for (EntityId eid : scene.selectedEntities()) {
                if (scene.isAlive(eid)) selGuids.push_back(scene.guids()[scene.toDense(eid)]);
            }
            const f64 f = scene.animation().findNextKeyFrame(scene.animation().timeline().currentFrame, selGuids);
            statusBanner = cmdBus.dispatch("anim.setFrame", {{"frame", f}}).message;
            break;
        }
        case ui::EditorHostEvent::ToggleDetachedView:
            if (!detachedWindows.empty()) {
                dx12.waitIdle();
                auto& dw = detachedWindows.back();
                if (gizmoOwnerWindowId == dw.windowId) {
                    if (gizmo.isSplineDragging()) {
                        gizmo.cancelSplineDrag(scene, &splineSel);
                        if (splinePartialDragActive) { splinePartialDragActive = false; scene.markCadDirty(); }
                    } else if (gizmo.isComponentDragging()) {
                        EntityId ow{}; u32 mi = kInvalidU32;
                        if (ensureComponentTopology(ow, mi)) {
                            gizmo.cancelComponentDrag(assets.canonical[mi], &compSel);
                            assets.rebuildMesh(mi);
                            gpuMeshesDirty = true;
                            compTopoDirty  = true;
                        }
                    } else if (gizmo.isUvProjectionDragging()) {
                    const Mat4d origP = gizmo.cancelUvProjectionDrag();
                    applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, origP, uvProjDragBeforeHad, origP, false);
                    gizmoOwnerWindowId = 0u;
                } else if (gizmo.isDragging()) {
                        gizmo.cancelDrag(scene);
                    }
                    gizmoOwnerWindowId = 0u;
                }
                if (activeViewportWindowId == dw.windowId) {
                    activeViewportWindowId = 0u;
                    scene.setSavedShadingMode(shadingModeToSavedCode(panes[activePaneIdx].shadingMode));
                }
                for (u32 pi = 0; pi < 4; ++pi) {
                    pathTracer.freeViewport(100u + dw.windowId * 4u + pi);
                    dw.panes[pi].targets.destroy(dx12);
                }
                dw.compositeTargets.destroy(dx12);
                if (dw.win) dw.win->destroy();
                detachedWindows.pop_back();
            } else {
                DetachedViewportWindow dw{};
                dw.windowId    = nextDetachedWinId++;
                dw.shadingMode = panes[activePaneIdx].shadingMode;
                for (u32 i = 0; i < 4; ++i) {
                    dw.panes[i].cam         = panes[i].cam;
                    dw.panes[i].shadingMode = panes[i].shadingMode;
                }
                dw.activePaneIdx = activePaneIdx;
                dw.win = std::make_unique<gpu::Win32Window>();
                const ViewKind dvk = dw.panes[dw.activePaneIdx].cam.viewKind();
                const std::wstring dtitle = std::wstring(
                    dvk == ViewKind::Top   ? L"Top"
                  : dvk == ViewKind::Right ? L"Right"
                  : dvk == ViewKind::Front ? L"Front"
                                           : L"Perspective") + L" | Frame";
                if (dw.win->create(dx12, dtitle, 800, 600, true, false)) {
                    dw.compositeTargets.resize(dx12, dw.win->width(), dw.win->height());
                    dw.panes[dw.activePaneIdx].targets.resize(dx12, dw.win->width(), dw.win->height());
                    activeViewportWindowId = dw.windowId;
                    scene.setSavedShadingMode(shadingModeToSavedCode(dw.panes[dw.activePaneIdx].shadingMode));
                    detachedWindows.push_back(std::move(dw));
                }
            }
            break;
        case ui::EditorHostEvent::OpenDetachedPane: {
            if (gizmo.isDragging() || marqueeDragging) break; // Reject open during active gestures
            const u32 pIdx = std::min(editorUi.pendingDetachedPaneIdx(), 3u);
            DetachedViewportWindow dw{};
            dw.windowId    = nextDetachedWinId++;
            dw.shadingMode = panes[pIdx].shadingMode;
            for (u32 i = 0; i < 4; ++i) {
                dw.panes[i].cam         = panes[i].cam;
                dw.panes[i].shadingMode = panes[i].shadingMode;
            }
            dw.activePaneIdx = pIdx;
            const ViewKind vk = dw.panes[pIdx].cam.viewKind();
            const std::wstring title = std::wstring(
                                       vk == ViewKind::Top   ? L"Top"
                                     : vk == ViewKind::Right ? L"Right"
                                     : vk == ViewKind::Front ? L"Front"
                                                             : L"Perspective") + L" | Frame";
            dw.win = std::make_unique<gpu::Win32Window>();
            if (dw.win->create(dx12, title, 800, 600, true, false)) {
                dw.compositeTargets.resize(dx12, dw.win->width(), dw.win->height());
                dw.panes[pIdx].targets.resize(dx12, dw.win->width(), dw.win->height());
                activeViewportWindowId = dw.windowId;
                scene.setSavedShadingMode(shadingModeToSavedCode(dw.panes[pIdx].shadingMode));
                detachedWindows.push_back(std::move(dw));
                statusBanner = "Opened detached viewport (#" + std::to_string(detachedWindows.size()) + ")";
            }
            break;
        }
        case ui::EditorHostEvent::ToggleUvWindow:
            toggleToolWindow(ui::StandaloneToolKind::UvEditor);
            break;
        case ui::EditorHostEvent::ToggleUvProjectionMode: {
            if (uvProjectionMode) {
                uvProjectionMode   = false;
                uvProjectionTarget = EntityId::invalid();
                statusBanner       = "UV projection edit OFF";
            } else {
                const EntityId sel = scene.selectedEntity();
                if (sel.isValid() && scene.isAlive(sel)) {
                    const u32 sl = scene.toDense(sel);
                    const u32 mi = scene.meshIndices()[sl];
                    if (mi < assets.canonical.size() && !assets.canonical[mi].hasAuthoredUv) {
                        uvProjectionMode   = true;
                        uvProjectionTarget = sel;
                        gizmo.setPivotEdit(false);
                        statusBanner       = "UV projection edit ON";
                    }
                }
            }
            break;
        }
        case ui::EditorHostEvent::DetachDoc:
        case ui::EditorHostEvent::DetachUvViewer:
        case ui::EditorHostEvent::DetachSceneControl:
        case ui::EditorHostEvent::DetachHelp: {
            const ui::StandaloneToolKind kind =
                (hostEv == ui::EditorHostEvent::DetachDoc)          ? ui::StandaloneToolKind::Doc
              : (hostEv == ui::EditorHostEvent::DetachUvViewer)     ? ui::StandaloneToolKind::UvEditor
              : (hostEv == ui::EditorHostEvent::DetachSceneControl) ? ui::StandaloneToolKind::SceneControl
                                                                    : ui::StandaloneToolKind::Help;
            if (kind == ui::StandaloneToolKind::Doc && editorUi.isDocVisible()) editorUi.toggleDoc();
            if (kind == ui::StandaloneToolKind::SceneControl && editorUi.isSceneControlVisible()) editorUi.toggleSceneControl();
            if (kind == ui::StandaloneToolKind::Help && editorUi.isHelpVisible()) editorUi.toggleHelp();
            openOrFocusToolWindow(kind);
            break;
        }
        case ui::EditorHostEvent::DropOpenFiles: {
            const auto files = std::move(pendingDroppedFiles);
            pendingDroppedFiles.clear();
            for (size_t di = 0; di < files.size(); ++di) {
                loadSceneFile(files[di], di > 0);
            }
            break;
        }
        case ui::EditorHostEvent::DropMergeFiles: {
            const auto files = std::move(pendingDroppedFiles);
            pendingDroppedFiles.clear();
            const u32 undoBefore = scene.undoDepth();
            for (const auto& f : files) {
                loadSceneFile(f, true);
            }
            if (files.size() > 1u) {
                scene.coalesceUndoEntriesSince(undoBefore, "Merge files");
            }
            break;
        }
        default: break;
        }

        // 3. Viewport interaction (Quad-View aware, surface-anchored navigation, Component & Object Gizmo!)
        hoveredPaneIdx = paneIndexAt(in.mouseX, in.mouseY);
        const bool uiBlocksNow     = editorUi.wantsMouse(yogaUi);
        const bool vpGestureActive = mainViewportPressOwned || gizmo.isDragging() || marqueeDragging ||
                                     motionKeyDragging || splineDrawDraggingH || splineDirectDragActive;
        if (!uiBlocksNow && !benchmarkMode &&
            (in.leftJustPressed || in.middleJustPressed || in.rightJustPressed || std::abs(in.wheelDelta) > 1e-4f)) {
            activeViewportWindowId = 0u;
            if (in.leftJustPressed || in.middleJustPressed || in.rightJustPressed) mainViewportPressOwned = true;
        }
        if ((!uiBlocksNow || vpGestureActive) && !benchmarkMode) {
            // Activate inactive pane on pointer press or wheel (never on hover!)
            if (quadView && !vpGestureActive &&
                (in.leftJustPressed || in.middleJustPressed || in.rightJustPressed || std::abs(in.wheelDelta) > 1e-4f)) {
                activePaneIdx = hoveredPaneIdx;
            }
            if (!uiBlocksNow &&
                (in.leftJustPressed || in.middleJustPressed || in.rightJustPressed || std::abs(in.wheelDelta) > 1e-4f)) {
                scene.setSavedActiveViewIndex(static_cast<u8>(activePaneIdx));
                scene.setSavedShadingMode(shadingModeToSavedCode(panes[activePaneIdx].shadingMode));
            }

            ViewportCamera& activeCam = panes[activePaneIdx].cam;
            f32 lx = 0.0f, ly = 0.0f;
            u32 pw = 1, ph = 1;
            localMouseInPane(activePaneIdx, in.mouseX, in.mouseY, lx, ly, pw, ph);

            // Pixel-exact GPU pick helper:
            // - On discrete presses/clicks (`allowSync == true`), queries the active pane's current VisBuf+Depth directly
            //   so orbit/pan/zoom anchors and fast move+clicks never suffer 2-frame async latency or wrong-pane staleness.
            // - On hover/wheel/drag (`allowSync == false`), uses the zero-stall async readback with metadata verification.
            auto resolvePanePick = [&](u32 paneIdx,
                                       f32 lxP,
                                       f32 lyP,
                                       u32 pwP,
                                       u32 phP,
                                       bool allowSync,
                                       render::PickResultCpu& outPk,
                                       Vec3d& outWorld,
                                       f32& outDepth) -> bool {
                outPk    = {};
                outWorld = {};
                outDepth = -1.0f;
                const Vec4f pr = panes[paneIdx].rectPx;
                const u32 rW = static_cast<u32>(std::max(1.0f, pr.z - pr.x));
                const u32 rH = static_cast<u32>(std::max(1.0f, pr.w - pr.y));
                const bool fullMain = (!quadView && rW == mainWin.width() && rH == mainWin.height());
                render::ViewportTargets& pickTargets = fullMain ? mainTargets : panes[paneIdx].targets;
                if (pickTargets.width == 0 || pickTargets.height == 0) return false;

                const u32 cx = static_cast<u32>(std::clamp(lxP, 0.0f, static_cast<f32>(pickTargets.width - 1u)));
                const u32 cy = static_cast<u32>(std::clamp(lyP, 0.0f, static_cast<f32>(pickTargets.height - 1u)));

                Vec3d pickCamPos{};
                bool  validPick = false;
                if (allowSync && pickTargets.visBufValid && renderer.uploadedInstanceCount() > 0u) {
                    if (renderer.pickPixelSync(pickTargets, panes[paneIdx].cam, renderer.uploadedInstanceCount(), cx, cy, outPk)) {
                        pickCamPos = panes[paneIdx].cam.positionWorld();
                        validPick  = (outPk.hitValid != 0u);
                    }
                } else if (renderer.lastPickHasMeta() &&
                           renderer.lastPickPaneTag() == paneIdx &&
                           std::abs(static_cast<i32>(cx) - static_cast<i32>(renderer.lastPickCursorX())) <= 4 &&
                           std::abs(static_cast<i32>(cy) - static_cast<i32>(renderer.lastPickCursorY())) <= 4) {
                    outPk      = renderer.lastPick();
                    pickCamPos = renderer.lastPickCamPosWorld();
                    validPick  = (outPk.hitValid != 0u);
                }
                if (!validPick) return false;
                outWorld = pickCamPos + Vec3d{outPk.hitPosCamRel.x, outPk.hitPosCamRel.y, outPk.hitPosCamRel.z};
                Vec2f tmpPx{};
                if (!panes[paneIdx].cam.projectWorldToScreen(outWorld, pwP, phP, tmpPx, &outDepth)) outDepth = -1.0f;
                return true;
            };

            auto resolveNavAnchor = [&](u32 paneIdx,
                                        f32 lxP,
                                        f32 lyP,
                                        u32 pwP,
                                        u32 phP,
                                        bool allowSync,
                                        bool& outFromSurface,
                                        render::PickResultCpu* outPkOpt = nullptr,
                                        Vec3d* outMeshWorldOpt = nullptr,
                                        bool* outHasMeshHitOpt = nullptr) -> Vec3d {
                render::PickResultCpu tmpPk{};
                Vec3d meshW{};
                f32   meshD = -1.0f;
                const bool hasMesh = resolvePanePick(paneIdx, lxP, lyP, pwP, phP, allowSync, tmpPk, meshW, meshD);
                if (outPkOpt) *outPkOpt = tmpPk;
                if (outMeshWorldOpt) *outMeshWorldOpt = meshW;
                if (outHasMeshHitOpt) *outHasMeshHitOpt = hasMesh;

                Vec3d splineW{};
                f32   splineD = 1e30f;
                const bool hasSpline = pickVisibleSplineWorldPoint(
                    scene, panes[paneIdx].cam, pwP, phP, lxP, lyP, uiState.effUiScale, splineW, &splineD);

                const Vec3d* bestHit = nullptr;
                Vec3d chosenHit{};
                if (hasMesh && hasSpline) {
                    chosenHit = (meshD > 0.0f && meshD <= splineD) ? meshW : splineW;
                    bestHit   = &chosenHit;
                } else if (hasMesh) {
                    chosenHit = meshW;
                    bestHit   = &chosenHit;
                } else if (hasSpline) {
                    chosenHit = splineW;
                    bestHit   = &chosenHit;
                }
                return panes[paneIdx].cam.resolveNavigationAnchor(
                    lxP, lyP, pwP, phP, bestHit, scene.count() > 0u, &outFromSurface);
            };

            // Non-blocking async surface hit for live gizmo snap / hover (zero stalls!)
            render::PickResultCpu pk{};
            Vec3d pickWorld{};
            f32   pickSurfDepth = -1.0f;
            bool  hasPickWorld  = resolvePanePick(activePaneIdx, lx, ly, pw, ph, false, pk, pickWorld, pickSurfDepth);

            const bool playerNavAllowed = !exePlayerMode || sceneControlHost.defaultNavigationEnabled();

            // Capture exact press anchor for right-drag cursor-anchored zoom!
            if (playerNavAllowed && in.rightJustPressed) {
                bool fromSurf = false;
                const Vec3d anchorW = resolveNavAnchor(activePaneIdx, lx, ly, pw, ph, true, fromSurf);
                if (fromSurf) activeCam.rememberSurfacePoint(anchorW);
                mainRightZoomAnchorValid = true;
                mainRightZoomAnchor      = anchorW;
                mainRightZoomAnchorPx    = {lx, ly};
            }

            // Middle-press captures pre-pan pose & exact pan depth; qualifying short middle-click restores it & toggles Quad-View!
            if (playerNavAllowed && in.middleJustPressed) {
                prePanPose      = activeCam.capturePose();
                prePanPoseValid = true;
                bool fromSurf = false;
                const Vec3d anchorW = resolveNavAnchor(activePaneIdx, lx, ly, pw, ph, true, fromSurf);
                if (fromSurf) activeCam.rememberSurfacePoint(anchorW);
                const Vec3f fwd = activeCam.forward();
                const f64 projD = dot(anchorW - activeCam.positionWorld(), Vec3d{fwd.x, fwd.y, fwd.z});
                panSurfaceDepth = (std::isfinite(projD) && projD > 0.05) ? projD : -1.0;
            }
            if (in.middleClicked && !exePlayerMode) {
                if (prePanPoseValid) {
                    activeCam.restorePose(prePanPose);
                    prePanPoseValid = false;
                }
                quadView = !quadView;
                updatePaneRects();
                statusBanner = quadView ? "Quad-View" : (std::string("Single-View (") + viewKindLabel(panes[activePaneIdx].cam.viewKind()) + ")");
            } else if (!exePlayerMode && splineDragToolMode != 0 && splineDragToolEntity.isValid() && scene.isAlive(splineDragToolEntity)) {
                // Live interactive diagonal viewport drag (dx - dy)/sqrt(2) for Spline Outline (1) and Spline Bevel (2)!
                const f64 diagPx = (static_cast<f64>(in.mouseX - splineDragToolStartX) -
                                    static_cast<f64>(in.mouseY - splineDragToolStartY)) * 0.7071067811865475;
                const f64 stepScale = std::max(activeCam.worldPerPixelAt(scene.worldTransforms()[scene.toDense(splineDragToolEntity)].translationVec(), ph), 1e-4);
                const f64 val = (splineDragToolMode == 1u) ? (diagPx * stepScale) : std::max(0.0, diagPx * stepScale);
                if (std::abs(val - splineDragToolVal) > 1e-6) {
                    splineDragToolVal = val;
                    SplineNodeData preview = splineDragToolBefore;
                    if (splineDragToolMode == 1u && std::abs(val) > 1e-5) {
                        spline_edit::outlineSplineSelection(preview.cage, splineDragToolSegs, val, in.shiftDown);
                        statusBanner = "Spline Outline: " + std::to_string(static_cast<i64>(std::llround(val * 1000.0))) + " mm (Shift rings, Click apply / Esc cancel)";
                    } else if (splineDragToolMode == 2u && val > 1e-5) {
                        spline_edit::bevelSplineVertices(preview.cage, splineDragToolVerts, val);
                        statusBanner = "Spline Bevel: " + std::to_string(static_cast<i64>(std::llround(val * 1000.0))) + " mm (Click apply / Esc cancel)";
                    }
                    scene.setSplineData(splineDragToolEntity, preview, false);
                }
                if (in.leftJustPressed) {
                    if (std::abs(splineDragToolVal) > 1e-5) {
                        if (const auto* cur = scene.splineData(splineDragToolEntity)) {
                            SplineNodeData after = *cur;
                            scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                            scene.setSplineData(splineDragToolEntity, after, true);
                        }
                        if (splineDragToolMode == 2u) splineSel.clear();
                        statusBanner = (splineDragToolMode == 1u) ? "Applied Spline Outline" : "Applied Spline Bevel";
                    } else {
                        scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                        statusBanner = "Cancelled spline tool (0)";
                    }
                    splineDragToolMode = 0u;
                } else if (in.rightJustPressed) {
                    scene.setSplineData(splineDragToolEntity, splineDragToolBefore, false);
                    splineDragToolMode = 0u;
                    statusBanner = "Cancelled spline tool";
                }
            } else if (splineDrawDraggingH && splineDrawActive && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                // W3.4: Interactive symmetric Bezier handle pull while dragging after placing ANY Spline Draw point (including the 1st draft point!)
                if (const auto* sd = scene.splineData(splineDrawEntity); sd && splineDrawLastVert < sd->cage.vertices.size()) {
                    const Mat4d& sw = scene.worldTransforms()[scene.toDense(splineDrawEntity)];
                    const Vec3d anchorW = sw.transformPoint(sd->cage.vertices[splineDrawLastVert].pos);
                    Vec3d rayO{}, rayD{};
                    activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                    const Vec3f cf = activeCam.forward();
                    Vec3d planeN{cf.x, cf.y, cf.z};
                    if (activeCam.isOrtho()) {
                        const ViewKind vk = activeCam.viewKind();
                        planeN = (vk == ViewKind::Top) ? Vec3d{0.0, 1.0, 0.0}
                               : (vk == ViewKind::Front ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 0.0, 1.0});
                    }
                    const f64 den = dot(rayD, planeN);
                    if (std::abs(den) > 1e-8) {
                        const Vec3d hitW = rayO + rayD * (dot(anchorW - rayO, planeN) / den);
                        const Vec3d handleL = Mat4d::inverseAffine(sw).transformVector(hitW - anchorW);
                        if (length(handleL) > 1e-4) {
                            splineDrawPendingOutH   = handleL;
                            splineDrawHasPendingOut = true;
                            SplineNodeData next = *sd;
                            bool touchedSeg = false;
                            for (auto& seg : next.cage.segments) {
                                if (seg.b == splineDrawLastVert) {
                                    seg.hb = -handleL;
                                    seg.hasSoft = true;
                                    seg.soft = true;
                                    touchedSeg = true;
                                } else if (seg.a == splineDrawLastVert) {
                                    seg.ha = handleL;
                                    seg.hasSoft = true;
                                    seg.soft = true;
                                    touchedSeg = true;
                                }
                            }
                            if (touchedSeg) scene.setSplineData(splineDrawEntity, next, false);
                        }
                    }
                }
                if (!in.leftDown) {
                    // Commit single Undo entry AFTER handle drag completes so dragged Bezier handles are captured in Undo/Redo!
                    if (splineDrawHasPendingUndo && scene.isAlive(splineDrawEntity)) {
                        if (const auto* cur = scene.splineData(splineDrawEntity)) {
                            const SplineNodeData finalData = *cur;
                            if (splineDrawPendingWasDraft) {
                                const u32 slDr = scene.toDense(splineDrawEntity);
                                EntityCreateDesc redoDesc{};
                                redoDesc.guid        = scene.guids()[slDr];
                                redoDesc.name        = scene.names()[slDr];
                                redoDesc.kind        = EntityKind::Spline;
                                redoDesc.local       = scene.localTransforms()[slDr];
                                redoDesc.pivot       = scene.localPivots()[slDr];
                                redoDesc.colorRgba8  = scene.colors()[slDr];
                                redoDesc.materialId  = scene.materialIds()[slDr];
                                redoDesc.localSphere = scene.localSpheres()[slDr];
                                redoDesc.splineData  = finalData;
                                const Guid128 dg = redoDesc.guid;
                                HistoryEntry he{}; he.label = "Draw Spline";
                                HistoryCustomOp op{}; op.approxBytes = 1024u;
                                op.undoFn = [&scene, dg]() {
                                    if (EntityId e = scene.findByGuid(dg); e.isValid()) scene.destroyEntity(e);
                                };
                                op.redoFn = [&scene, redoDesc]() {
                                    EntityId e = scene.createEntity(redoDesc);
                                    scene.selectSingle(e);
                                };
                                he.ops.push_back(std::move(op));
                                scene.commitHistory(std::move(he));
                            } else {
                                scene.setSplineData(splineDrawEntity, splineDrawUndoBefore, false);
                                scene.setSplineData(splineDrawEntity, finalData, true);
                            }
                        }
                        splineDrawHasPendingUndo  = false;
                        splineDrawPendingWasDraft = false;
                    }
                    splineDrawDraggingH = false;
                }
            } else if (splineDirectDragActive && splineDirectDragEntity.isValid() && scene.isAlive(splineDirectDragEntity)) {
                // W3.4: Direct interactive Bezier handle drag (preserving ratios, valence >= 3 stars, and mid-drag Ctrl/Shift latch!)
                // & ortho first-press vertex drag (with single-vertex Auto-Weld on release!)
                if (in.leftDown) {
                    if (splineDirectDragIsHandle || in.dragged) {
                        const Mat4d& sw = scene.worldTransforms()[scene.toDense(splineDirectDragEntity)];
                        const Mat4d invSw = Mat4d::inverseAffine(sw);
                        Vec3d rayO{}, rayD{};
                        activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                        const f64 den = dot(rayD, splineDirectDragPlaneN);
                        if (std::abs(den) > 1e-8) {
                            const Vec3d hitW = rayO + rayD * (dot(splineDirectDragAnchorW - rayO, splineDirectDragPlaneN) / den);
                            const Vec3d hitL = invSw.transformPoint(hitW);
                            if (splineDirectDragIsHandle) {
                                const auto hRef = splineDirectDragHandle;
                                const bool breakTan = in.ctrlDown || in.shiftDown;
                                if (!splineDirectDragModified) {
                                    splineDirectDragWasBroken = breakTan;
                                    splineDirectDragLatch     = splineDirectDragBefore;
                                } else if (breakTan != splineDirectDragWasBroken) {
                                    // Latch current live handle configuration so toggling Ctrl/Shift mid-drag NEVER jumps!
                                    splineDirectDragWasBroken = breakTan;
                                    if (const auto* curLive = scene.splineData(splineDirectDragEntity)) {
                                        splineDirectDragLatch = *curLive;
                                    }
                                }
                                SplineNodeData next = splineDirectDragLatch;
                                if (hRef.isValid() && hRef.segIdx < next.cage.segments.size()) {
                                    const auto& seg = next.cage.segments[hRef.segIdx];
                                    const u32 anchorV = hRef.isStart ? seg.a : seg.b;
                                    if (anchorV < next.cage.vertices.size()) {
                                        const Vec3d hVec = hitL - next.cage.vertices[anchorV].pos;
                                        spline_edit::moveSplineHandle(next.cage, hRef.segIdx, hRef.isStart, hVec, !breakTan);
                                        next.cage.segments[hRef.segIdx].hasSoft = true;
                                        next.cage.segments[hRef.segIdx].soft    = !breakTan;
                                        splineDirectDragModified = true;
                                        scene.setSplineData(splineDirectDragEntity, next, false);
                                    }
                                }
                            } else {
                                SplineNodeData next = splineDirectDragBefore;
                                const Vec3d deltaL = hitL - splineDirectDragStartHitL;
                                if (length(deltaL) > 1e-6) {
                                    const auto aff = splineSel.affectedVertices(next.cage);
                                    for (u32 vi : aff) {
                                        if (vi < next.cage.vertices.size()) {
                                            next.cage.vertices[vi].pos = next.cage.vertices[vi].pos + deltaL;
                                        }
                                    }
                                    splineDirectDragModified = true;
                                    scene.setSplineData(splineDirectDragEntity, next, false);
                                }
                            }
                        }
                    }
                } else {
                    if (splineDirectDragModified) {
                        if (const auto* cur = scene.splineData(splineDirectDragEntity)) {
                            SplineNodeData after = *cur;
                            // Single-vertex Move Auto-Weld on direct vertex drag release (OP-09.06!)
                            if (!splineDirectDragIsHandle && splineSel.vertices.size() == 1 && splineSel.segments.empty()) {
                                const u32 welded = spline_edit::autoWeldSplineVertex(after.cage, splineSel.vertices[0]);
                                if (welded != kInvalidU32) {
                                    splineSel.vertices = {welded};
                                    splineSel.segments.clear();
                                    splineSel.activeHandle.clear();
                                }
                            }
                            scene.setSplineData(splineDirectDragEntity, splineDirectDragBefore, false);
                            scene.setSplineData(splineDirectDragEntity, after, true);
                        }
                        statusBanner = splineDirectDragIsHandle ? "Edited spline tangent" : "Moved spline vertex";
                    } else if (!splineDirectDragIsHandle && splineDirectDragVert != kInvalidU32 &&
                               (in.shiftDown || in.ctrlDown)) {
                        // Un-dragged Shift/Ctrl click on an ortho spline vertex toggles/adds cleanly!
                        splineSel.selectVertex(splineDirectDragVert, in.shiftDown, in.ctrlDown);
                    }
                    splineDirectDragActive   = false;
                    splineDirectDragModified = false;
                    splineDirectDragEntity   = EntityId::invalid();
                }
            } else if (motionKeyDragging && motionKeyEntity.isValid() && scene.isAlive(motionKeyEntity)) {
                // Interactive 3D Motion Path keyframe & spatial Bezier handle dragging (camera-facing plane + 1 Undo!)
                if (in.keyPressed == VK_ESCAPE) {
                    scene.animation().tracksMut() = motionKeyBeforeTracks;
                    scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    motionKeyDragging  = false;
                    motionKeyDragMoved = false;
                    motionKeyDragPart  = 0u;
                    motionKeyBeforeTracks.clear();
                    mainViewportPressOwned = false;
                    statusBanner = "Cancelled motion path edit";
                } else if (in.leftDown) {
                    if (std::hypot(in.mouseX - motionKeyPressPx.x, in.mouseY - motionKeyPressPx.y) > 1.5f) {
                        motionKeyDragMoved = true;
                    }
                    if (motionKeyDragMoved) {
                        Vec3d rayO{}, rayD{};
                        activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                        const f64 den = dot(rayD, motionKeyPlaneN);
                        if (std::abs(den) > 1e-8) {
                            const Vec3d hitW = rayO + rayD * (dot(motionKeyStartW - rayO, motionKeyPlaneN) / den);
                            const u32 sl = scene.toDense(motionKeyEntity);
                            const Mat4d parentW   = scene.animation().evaluateParentWorldAt(scene, motionKeyEntity, motionKeyFrame);
                            const Mat4d invParent = Mat4d::inverseAffine(parentW);
                            const Guid128 g = scene.guids()[sl];
                            constexpr AnimChannelKind kChs[3] = {AnimChannelKind::PosX, AnimChannelKind::PosY, AnimChannelKind::PosZ};
                            if (motionKeyDragPart == 0u) {
                                const Vec3d localP = invParent.transformPoint(hitW);
                                const f64 pArr[3] = {localP.x, localP.y, localP.z};
                                for (int a = 0; a < 3; ++a) {
                                    bool updatedExisting = false;
                                    if (auto* tr = scene.animation().findTrack(g, kChs[a])) {
                                        for (auto& kf : tr->keys) {
                                            if (std::abs(kf.frame - motionKeyFrame) <= 0.25) {
                                                kf.value = pArr[a];
                                                updatedExisting = true;
                                                break;
                                            }
                                        }
                                        if (updatedExisting) tr->recomputeAutoTangents();
                                    }
                                    if (!updatedExisting) {
                                        scene.animation().setKey(g, kChs[a], motionKeyFrame, pArr[a], InterpMode::CubicBezier);
                                    }
                                }
                                statusBanner = "Motion Key @" + std::to_string(static_cast<i64>(std::llround(motionKeyFrame)));
                            } else {
                                const Vec3d tanLocal = invParent.transformVector(hitW - motionKeyAnchorW);
                                const f64 tanLen = length(tanLocal);
                                const bool breakTan = in.ctrlDown || in.shiftDown;
                                Vec3d oppLocal{};
                                if (!breakTan && tanLen > 1e-9 && motionKeyDragOppLen > 1e-9) {
                                    oppLocal = tanLocal * (-motionKeyDragOppLen / tanLen);
                                }
                                const f64 comps[3] = {tanLocal.x, tanLocal.y, tanLocal.z};
                                const f64 oppC[3]  = {oppLocal.x, oppLocal.y, oppLocal.z};
                                for (int a = 0; a < 3; ++a) {
                                    if (auto* tr = scene.animation().findTrack(g, kChs[a])) {
                                        for (auto& kf : tr->keys) {
                                            if (std::abs(kf.frame - motionKeyFrame) <= 0.25) {
                                                kf.interp      = InterpMode::CubicBezier;
                                                kf.autoTangent = false;
                                                if (motionKeyDragPart == 1u) {
                                                    kf.inTangent.y  = comps[a];
                                                    kf.hasInTangent = true;
                                                    if (!breakTan && motionKeyDragOppLen > 1e-9) {
                                                        kf.outTangent.y  = oppC[a];
                                                        kf.hasOutTangent = true;
                                                    }
                                                } else {
                                                    kf.outTangent.y  = comps[a];
                                                    kf.hasOutTangent = true;
                                                    if (!breakTan && motionKeyDragOppLen > 1e-9) {
                                                        kf.inTangent.y  = oppC[a];
                                                        kf.hasInTangent = true;
                                                    }
                                                }
                                                break;
                                            }
                                        }
                                    }
                                }
                                statusBanner = (motionKeyDragPart == 1u) ? "Motion In-Tangent" : "Motion Out-Tangent";
                            }
                            scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                        }
                    }
                } else {
                    if (motionKeyDragMoved) {
                        const auto beforeTracks = motionKeyBeforeTracks;
                        const auto afterTracks  = scene.animation().tracks();
                        HistoryEntry he{};
                        he.label = (motionKeyDragPart == 0u) ? "Move 3D Motion Path Key" : "Edit 3D Motion Path Tangent";
                        HistoryCustomOp op{};
                        op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u;
                        op.undoFn = [s = &scene, beforeTracks]() {
                            s->animation().tracksMut() = beforeTracks;
                            s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame);
                        };
                        op.redoFn = [s = &scene, afterTracks]() {
                            s->animation().tracksMut() = afterTracks;
                            s->animation().evaluateIntoScene(*s, s->animation().timeline().currentFrame);
                        };
                        he.ops.push_back(std::move(op));
                        scene.commitHistory(std::move(he));
                        statusBanner = he.label;
                    }
                    motionKeyDragging  = false;
                    motionKeyDragMoved = false;
                    motionKeyDragPart  = 0u;
                    motionKeyBeforeTracks.clear();
                }
            } else if (gizmo.isSplineDragging() && gizmoOwnerWindowId == 0u) {
                if (in.leftDown) {
                    const bool mainSnapOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                    gizmo.updateSplineDrag(scene, splineSel, activeCam, pw, ph, lx, ly, false, assets.canonical,
                                           in.ctrlDown || in.shiftDown, pickSurfDepth, mainSnapOcc);
                    const EntityId spOwn = syncSplineSelOwner();
                    if (spOwn.isValid() && scene.isAlive(spOwn)) {
                        // Held-control partial cell update on multi-cell SplinePatch (evaluates ONLY incident cells during drag!)
                        const EntityId patchSurf = resolveSplinePatchSurfaceOwner(spOwn);
                        const SplineNodeData* sdDrag = scene.splineData(spOwn);
                        if (sdDrag && patchSurf.isValid() && scene.isAlive(patchSurf) &&
                            (sdDrag->isSurfacePatch || scene.kinds()[scene.toDense(patchSurf)] == EntityKind::SplinePatch) &&
                            sdDrag->cage.sourceCells.size() > 1 && !splineSel.vertices.empty()) {
                            const u32 slotD = scene.toDense(patchSurf);
                            const u32 miD   = (slotD < scene.count()) ? scene.meshIndices()[slotD] : kInvalidU32;
                            if (miD < assets.canonical.size()) {
                                SplinePatchOptions pOpts{};
                                if (const auto* pp = scene.splinePatchParams(patchSurf)) {
                                    pOpts.mode     = pp->mode;
                                    pOpts.subdiv   = std::clamp(pp->subdiv, 1u, kFastPatchMaxSubdiv);
                                    pOpts.autoLod  = pp->autoLod;
                                    pOpts.lodScale = pp->autoLod ? pp->runtimeLodScale : 1.0f;
                                } else {
                                    pOpts.mode     = sdDrag->patchMode;
                                    pOpts.subdiv   = std::clamp(sdDrag->subdiv, 1u, kFastPatchMaxSubdiv);
                                    pOpts.autoLod  = sdDrag->autoLod;
                                    pOpts.lodScale = sdDrag->autoLod ? sdDrag->runtimeLodScale : 1.0f;
                                }
                                if (evaluateSplinePatchIncidentCells(sdDrag->cage, pOpts, splineSel.vertices, assets.canonical[miD])) {
                                    const u32 rebMi = miD;
                                    updateDeformedMeshesFast({&rebMi, 1});
                                    splinePartialDragActive = true;
                                }
                            }
                        }
                        const EntityId mOwn = scene.resolveMorphOwner(spOwn);
                        if (auto* mt = mOwn.isValid() ? scene.morphTag(mOwn) : nullptr;
                            mt && mt->enabled && mt->isSplineDomain && mt->mode == MorphMode::Solve && !mt->poses.empty()) {
                            if (!morphSolveDragActive) {
                                morphSolveDragActive = true;
                                morphSolveDragOwner  = mOwn;
                                morphSolveDragBefore = *mt;
                            }
                            if (const auto* sd = scene.splineData(spOwn)) {
                                std::vector<u32> tgtVerts = splineSel.affectedVertices(sd->cage);
                                if (splineSel.activeHandle.isValid() && splineSel.activeHandle.segIdx < sd->cage.segments.size()) {
                                    const auto& s = sd->cage.segments[splineSel.activeHandle.segIdx];
                                    tgtVerts.push_back(splineSel.activeHandle.isStart ? s.a : s.b);
                                }
                                std::sort(tgtVerts.begin(), tgtVerts.end());
                                tgtVerts.erase(std::unique(tgtVerts.begin(), tgtVerts.end()), tgtVerts.end());
                                std::vector<std::pair<u32, Vec3f>> tgts;
                                for (u32 vi : tgtVerts) {
                                    if (vi < sd->cage.vertices.size()) {
                                        const Vec3d& p = sd->cage.vertices[vi].pos;
                                        tgts.push_back({vi, {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)}});
                                    }
                                }
                                if (!tgts.empty() && mt->solveWeightsFromTargets(tgts)) {
                                    SplineNodeData solved = *sd;
                                    if (mt->evaluateSpline(solved.cage)) {
                                        scene.setSplineData(spOwn, solved, false);
                                    }
                                }
                            }
                        }
                    }
                } else {
                    const EntityId spOwn = syncSplineSelOwner();
                    const u32 undoBefore = scene.undoDepth();
                    spline_edit::SplineSelection beforeSpSel = splineSel;
                    u32 weldedV = kInvalidU32;
                    const bool committedSp = gizmo.endSplineDrag(scene, splineSel, &weldedV, &beforeSpSel);
                    if (committedSp && weldedV != kInvalidU32) {
                        statusBanner = "Auto-welded spline vertex #" + std::to_string(weldedV);
                    }
                    if (committedSp && spOwn.isValid() && scene.isAlive(spOwn)) {
                        const Guid128 spGuid = scene.guids()[scene.toDense(spOwn)];
                        const spline_edit::SplineSelection afterSpSel = splineSel;
                        const mesh_edit::EditMode savedMode = editMode;
                        HistoryEntry extraHe{}; extraHe.label = "Edit Spline";
                        HistoryCustomOp selOp{}; selOp.approxBytes = 256u;
                        selOp.undoFn = [&scene, &splineSel, &splineSelOwner, &editMode, spGuid, beforeSpSel, savedMode]() {
                            if (EntityId e = scene.findByGuid(spGuid); e.isValid() && scene.isAlive(e)) {
                                splineSelOwner = e; splineSel = beforeSpSel;
                                if (savedMode != mesh_edit::EditMode::Object) editMode = savedMode;
                            }
                        };
                        selOp.redoFn = [&scene, &splineSel, &splineSelOwner, spGuid, afterSpSel]() {
                            if (EntityId e = scene.findByGuid(spGuid); e.isValid() && scene.isAlive(e)) {
                                splineSelOwner = e; splineSel = afterSpSel;
                            }
                        };
                        extraHe.ops.push_back(std::move(selOp));
                        if (morphSolveDragActive && morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                            if (const auto* afterMt = scene.morphTag(morphSolveDragOwner)) {
                                const Guid128 mGuid = scene.guids()[scene.toDense(morphSolveDragOwner)];
                                const MorphTag beforeM = morphSolveDragBefore;
                                const MorphTag afterM  = *afterMt;
                                HistoryCustomOp mOp{}; mOp.approxBytes = 1024u;
                                mOp.undoFn = [&scene, mGuid, beforeM]() { if (EntityId e = scene.findByGuid(mGuid); e.isValid()) if (auto* m = scene.morphTag(e)) { *m = beforeM; scene.markCadDirty(); } };
                                mOp.redoFn = [&scene, mGuid, afterM]()  { if (EntityId e = scene.findByGuid(mGuid); e.isValid()) if (auto* m = scene.morphTag(e)) { *m = afterM;  scene.markCadDirty(); } };
                                extraHe.ops.push_back(std::move(mOp));
                            }
                        }
                        scene.commitHistory(std::move(extraHe));
                        scene.coalesceUndoEntriesSince(undoBefore, morphSolveDragActive ? "Morph Solve" : "Edit Spline");
                    }
                    morphSolveDragActive = false;
                    morphSolveDragOwner  = EntityId::invalid();
                    if (splinePartialDragActive) {
                        // Final canonical rebuild after held-control partial cell drag!
                        splinePartialDragActive = false;
                        if (spOwn.isValid() && scene.isAlive(spOwn)) {
                            if (const auto* sdFin = scene.splineData(spOwn)) {
                                scene.setSplineData(spOwn, *sdFin, false);
                            }
                        }
                    }
                    // In MorphMode::Edit, user explicitly commits via "Commit Pose" button (no silent overwrite on drag!).
                }
            } else if (gizmo.isComponentDragging() && gizmoOwnerWindowId == 0u) {
                EntityId ow{}; u32 mi = kInvalidU32;
                if (ensureComponentTopology(ow, mi)) {
                    if (in.leftDown) {
                        const bool mainSnapOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                        if (gizmo.updateComponentDrag(scene, assets.canonical[mi], compTopo, activeCam, pw, ph, lx, ly, false, assets.canonical, pickSurfDepth, mainSnapOcc)) {
                            const EntityId mOwn = scene.resolveMorphOwner(ow);
                            if (auto* mt = mOwn.isValid() ? scene.morphTag(mOwn) : nullptr;
                                mt && mt->enabled && !mt->isSplineDomain && mt->mode == MorphMode::Solve && !mt->poses.empty()) {
                                if (!morphSolveDragActive) {
                                    morphSolveDragActive = true;
                                    morphSolveDragOwner  = mOwn;
                                    morphSolveDragBefore = *mt;
                                }
                                std::vector<std::pair<u32, Vec3f>> tgts;
                                const auto aff = compSel.affectedLogicalVertices(assets.canonical[mi], compTopo, editMode);
                                for (u32 lv : aff) {
                                    if (lv < compTopo.logicalToAliases.size()) {
                                        for (u32 vi : compTopo.logicalToAliases[lv]) {
                                            if (vi < assets.canonical[mi].positions.size()) {
                                                tgts.push_back({vi, assets.canonical[mi].positions[vi]});
                                            }
                                        }
                                    }
                                }
                                if (!tgts.empty() && mt->solveWeightsFromTargets(tgts)) {
                                    mt->evaluatePolygon(assets.canonical[mi]);
                                    assets.canonical[mi].computeCreaseNormals();
                                    assets.canonical[mi].recomputeBounds();
                                }
                            }
                            const u32 rebMi = mi;
                            updateDeformedMeshesFast({&rebMi, 1});
                            compTopoDirty = true;
                        }
                    } else {
                        CanonicalMesh beforeMesh{};
                        mesh_edit::ComponentSelection beforeSel{};
                        u32 weldedVert = kInvalidU32;
                        bool needGpuRebuild = false;
                        std::optional<std::pair<EntityId, MorphTag>> beforeMorphOpt;
                        if (morphSolveDragActive && morphSolveDragOwner.isValid()) {
                            beforeMorphOpt = std::make_pair(morphSolveDragOwner, morphSolveDragBefore);
                        }
                        if (gizmo.endComponentDrag(assets.canonical[mi], compSel, editMode, beforeMesh,
                                                   &weldedVert, &beforeSel, &needGpuRebuild)) {
                            commitMeshMutationWithUndo(mi, std::move(beforeMesh),
                                                       morphSolveDragActive ? "Morph Solve"
                                                       : (weldedVert != kInvalidU32 ? "Move & Auto-Weld Vertex" : "Edit Components"),
                                                       beforeSel, beforeMorphOpt);
                            if (weldedVert != kInvalidU32) statusBanner = "Auto-welded vertex #" + std::to_string(weldedVert);
                        } else if (needGpuRebuild) {
                            assets.rebuildMesh(mi);
                            for (u32 s = 0; s < scene.count(); ++s) {
                                if (scene.meshIndices()[s] == mi) {
                                    scene.setMeshIndex(scene.entityIds()[s], mi, assets.spheres[mi]);
                                }
                            }
                            compTopoDirty  = true;
                            gpuMeshesDirty = true;
                        }
                        morphSolveDragActive = false;
                        morphSolveDragOwner  = EntityId::invalid();
                    }
                } else {
                    gizmo.clearHover();
                }
            } else if (meshLineCutDragging && meshLineCutWindowId == 0u) {
                EntityId ow{}; u32 mi = kInvalidU32;
                const bool okComp = ensureComponentTopology(ow, mi);
                if (!in.leftDown) {
                    meshLineCutDragging = false;
                    if (okComp && meshLineCutActive) {
                        const u32 cutPane = std::min<u32>(meshLineCutPaneIdx, 3u);
                        f32 clx = 0.0f, cly = 0.0f; u32 cpw = 1u, cph = 1u;
                        localMouseInPane(cutPane, in.mouseX, in.mouseY, clx, cly, cpw, cph);
                        const bool cOcc = isSurfaceSnapShadingMode(panes[cutPane].shadingMode);
                        render::PickResultCpu endPk{};
                        Vec3d endW{}; f32 endD = -1.0f;
                        const bool endSurf = resolvePanePick(cutPane, clx, cly, cpw, cph, true, endPk, endW, endD) &&
                                             (endPk.entityRaw == ow.raw);
                        const MeshLineCutPoint endPt = sampleLineCutPoint(
                            ow, mi, panes[cutPane].cam, cpw, cph, uiState.effUiScale, clx, cly, endSurf, endPk, cOcc, 0u, cutPane);
                        const f32 dragDistPx = std::hypot(endPt.screenPx.x - meshLineCutDragStart.screenPx.x,
                                                          endPt.screenPx.y - meshLineCutDragStart.screenPx.y);
                        if (dragDistPx > 3.5f) {
                            // Drag-to-cut (works even across background or past viewport/window edges!)
                            executeMeshLineCutSegment(ow, mi, panes[cutPane].cam, cpw, cph, meshLineCutDragStart, endPt);
                            meshLineCutPts.clear();
                        } else {
                            // Click-to-chain polyline cut (coalesced into 1 Undo when finished!)
                            if (!meshLineCutPts.empty() &&
                                (meshLineCutPts.back().windowId != 0u || meshLineCutPts.back().paneIdx != cutPane)) {
                                meshLineCutPts.clear();
                            }
                            if (meshLineCutPts.empty()) {
                                meshLineCutSessionUndoDep = scene.undoDepth();
                                meshLineCutHasSessionUndo = true;
                            }
                            meshLineCutPts.push_back(meshLineCutDragStart);
                            if (meshLineCutPts.size() >= 2u) {
                                executeMeshLineCutSegment(ow, mi, panes[cutPane].cam, cpw, cph,
                                                          meshLineCutPts[meshLineCutPts.size() - 2u], meshLineCutPts.back());
                            } else {
                                statusBanner = "Line Cut: click next point or drag across mesh (V toggles Visible Only, Esc/RMB finishes)";
                            }
                        }
                    }
                }
            } else if (meshBridgeDragging && meshBridgeWindowId == 0u) {
                EntityId ow{}; u32 mi = kInvalidU32;
                const bool okComp = ensureComponentTopology(ow, mi);
                const bool bOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                render::PickResultCpu bPk{};
                Vec3d bW{}; f32 bD = -1.0f;
                const bool bSurf = resolvePanePick(activePaneIdx, lx, ly, pw, ph, false, bPk, bW, bD) && (bPk.entityRaw == ow.raw);
                if (okComp) {
                    updatePolygonToolHover(ow, mi, activeCam, pw, ph, uiState.effUiScale, lx, ly, bSurf, bPk, bOcc);
                }
                if (!in.leftDown) {
                    meshBridgeDragging = false;
                    if (okComp && meshBridgeActive) {
                        const MeshComponentHover endE = pickMeshComponentScreen(
                            scene, assets, ow, compTopo, mesh_edit::EditMode::Edge, activeCam, pw, ph, uiState.effUiScale,
                            lx, ly, bSurf, bPk, bOcc);
                        const f32 dragD = std::hypot(in.mouseX - mainLeftPressPx.x, in.mouseY - mainLeftPressPx.y);
                        if (dragD > 4.0f && meshBridgeHasEdgeA) {
                            if (endE.valid && isBoundaryEdgeInTopo(compTopo, endE.edge) && !(endE.edge == meshBridgeEdgeA)) {
                                const mesh_edit::ComponentSelection beforeSel = compSel;
                                CanonicalMesh before = assets.canonical[mi];
                                const u32 added = mesh_edit::bridgeEdges(assets.canonical[mi], meshBridgeEdgeA, endE.edge);
                                if (added > 0) {
                                    meshBridgeHasEdgeA  = false;
                                    meshBridgeHasPreSel = false;
                                    meshBridgeHoverEdges.clear();
                                    commitMeshMutationWithUndo(mi, std::move(before), "Bridge Edges", beforeSel);
                                    statusBanner = "Bridged 2 edges (+" + std::to_string(added) + " tris)";
                                } else {
                                    statusBanner = "Bridge failed: overlapping or invalid pair (first edge kept active)";
                                }
                            } else {
                                statusBanner = "Bridge: release on a second open boundary edge (first edge kept active)";
                            }
                        }
                    }
                }
            } else if (gizmo.isUvProjectionDragging() && gizmoOwnerWindowId == 0u) {
                if (in.leftDown) {
                    Mat4d nextLocal{};
                    if (gizmo.updateUvProjectionDrag(activeCam, pw, ph, lx, ly, false, nextLocal)) {
                        applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, nextLocal, true, nextLocal, false);
                    }
                } else {
                    Mat4d beforeL{}, afterL{};
                    if (gizmo.endUvProjectionDrag(beforeL, afterL)) {
                        applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, beforeL, true, afterL, true);
                    }
                }
            } else if (gizmo.isDragging() && gizmoOwnerWindowId == 0u) {
                if (in.leftDown) {
                    const bool mainSnapOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                    gizmo.updateDrag(scene, activeCam, pw, ph, lx, ly, false, assets.canonical, pickSurfDepth, mainSnapOcc);
                } else {
                    gizmo.endDrag(scene, cmdBus);
                }
            } else if (marqueeDragging) {
                marqueeRectPx.z = in.mouseX;
                marqueeRectPx.w = in.mouseY;
                if (!in.leftDown) {
                    marqueeDragging = false;
                    const Vec4f r = panes[activePaneIdx].rectPx;
                    const f32 rx0 = std::min(marqueeRectPx.x, marqueeRectPx.z) - r.x;
                    const f32 ry0 = std::min(marqueeRectPx.y, marqueeRectPx.w) - r.y;
                    const f32 rx1 = std::max(marqueeRectPx.x, marqueeRectPx.z) - r.x;
                    const f32 ry1 = std::max(marqueeRectPx.y, marqueeRectPx.w) - r.y;
                    if (rx1 > rx0 + 3.0f && ry1 > ry0 + 3.0f) {
                        const EntityId mSplineId = syncSplineSelOwner();
                        EntityId mCompOwner{}; u32 mCompMeshIdx = kInvalidU32;
                        const bool mHasComp = ensureComponentTopology(mCompOwner, mCompMeshIdx);
                        auto inRect = [&](Vec2f p) { return p.x >= rx0 && p.x <= rx1 && p.y >= ry0 && p.y <= ry1; };

                        if (mSplineId.isValid() && editMode != mesh_edit::EditMode::Object) {
                            // Component Marquee for Spline vertices/segments!
                            if (const auto* sd = scene.splineData(mSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(mSplineId)];
                                if (!marqueeAddLatched && !marqueeToggleLatched) splineSel.clear();
                                if (editMode == mesh_edit::EditMode::Vertex) {
                                    for (u32 vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                                        Vec2f px{};
                                        if (activeCam.projectWorldToScreen(sw.transformPoint(sd->cage.vertices[vi].pos), pw, ph, px) && inRect(px)) {
                                            splineSel.selectVertex(vi, true, marqueeToggleLatched);
                                        }
                                    }
                                } else if (editMode == mesh_edit::EditMode::Edge) {
                                    for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                                        const auto& s = sd->cage.segments[si];
                                        if (s.a >= sd->cage.vertices.size() || s.b >= sd->cage.vertices.size()) continue;
                                        const Vec3d mid = spline_edit::evalCubic(sd->cage.vertices[s.a].pos, s.ha, s.hb, sd->cage.vertices[s.b].pos, 0.5);
                                        Vec2f px{};
                                        if (activeCam.projectWorldToScreen(sw.transformPoint(mid), pw, ph, px) && inRect(px)) {
                                            splineSel.selectSegment(si, true, marqueeToggleLatched);
                                        }
                                    }
                                }
                                statusBanner = "Marquee selected " + std::to_string(splineSel.vertices.size()) + " spline pts";
                            }
                        } else if (mHasComp) {
                            // Component Marquee for Polygon Vertex / Edge / Polygon modes (OP-10.02: visibility-occluded in Solid/Render;
                            // Edge requires BOTH endpoints in rect; Polygon requires ALL 3 triangle vertices in rect!)
                            const CanonicalMesh& cm = assets.canonical[mCompMeshIdx];
                            const Mat4d& ow = scene.worldTransforms()[scene.toDense(mCompOwner)];
                            const Mat4d invOw = Mat4d::inverseAffine(ow);
                            const bool mCheckOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                            if (!marqueeAddLatched && !marqueeToggleLatched) compSel.clear();
                            if (editMode == mesh_edit::EditMode::Vertex) {
                                for (u32 v = 0; v < compTopo.logicalPositions.size(); ++v) {
                                    const Vec3f& lp = compTopo.logicalPositions[v];
                                    Vec2f px{};
                                    if (activeCam.projectWorldToScreen(ow.transformPoint({lp.x, lp.y, lp.z}), pw, ph, px) && inRect(px)) {
                                        if (mCheckOcc && isLocalPointOccludedByOwnMesh(cm, ow, invOw, activeCam, {lp.x, lp.y, lp.z}, v, kInvalidU32, &compTopo)) continue;
                                        compSel.selectVertex(v, true, marqueeToggleLatched);
                                    }
                                }
                                statusBanner = "Marquee selected " + std::to_string(compSel.vertices.size()) + " vertices";
                            } else if (editMode == mesh_edit::EditMode::Edge) {
                                for (const auto& e : compTopo.uniqueEdges) {
                                    const Vec3f& pa = compTopo.logicalPositions[e.a];
                                    const Vec3f& pb = compTopo.logicalPositions[e.b];
                                    Vec2f p0{}, p1{};
                                    if (activeCam.projectWorldToScreen(ow.transformPoint({pa.x, pa.y, pa.z}), pw, ph, p0) &&
                                        activeCam.projectWorldToScreen(ow.transformPoint({pb.x, pb.y, pb.z}), pw, ph, p1) &&
                                        inRect(p0) && inRect(p1)) {
                                        const Vec3d mid{(pa.x + pb.x) * 0.5, (pa.y + pb.y) * 0.5, (pa.z + pb.z) * 0.5};
                                        if (mCheckOcc && isLocalPointOccludedByOwnMesh(cm, ow, invOw, activeCam, mid, e.a, e.b, &compTopo)) continue;
                                        compSel.selectEdge(e, true, marqueeToggleLatched);
                                    }
                                }
                                statusBanner = "Marquee selected " + std::to_string(compSel.edges.size()) + " edges";
                            } else if (editMode == mesh_edit::EditMode::Polygon) {
                                const u32 tc = static_cast<u32>(cm.indices.size() / 3);
                                for (u32 ti = 0; ti < tc; ++ti) {
                                    const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                                    const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                                    const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                                    Vec2f p0{}, p1{}, p2{};
                                    if (activeCam.projectWorldToScreen(ow.transformPoint({a.x, a.y, a.z}), pw, ph, p0) &&
                                        activeCam.projectWorldToScreen(ow.transformPoint({b.x, b.y, b.z}), pw, ph, p1) &&
                                        activeCam.projectWorldToScreen(ow.transformPoint({c.x, c.y, c.z}), pw, ph, p2) &&
                                        inRect(p0) && inRect(p1) && inRect(p2)) {
                                        const Vec3d cen{(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0, (a.z + b.z + c.z) / 3.0};
                                        if (mCheckOcc && isLocalPointOccludedByOwnMesh(cm, ow, invOw, activeCam, cen, kInvalidU32, kInvalidU32, nullptr)) continue;
                                        compSel.selectFace(ti, true, marqueeToggleLatched);
                                    }
                                }
                                statusBanner = "Marquee selected " + std::to_string(compSel.faces.size()) + " faces";
                            }
                        } else {
                            // Object-mode GPU Marquee over 64-bit Visibility Buffer!
                            const bool fullMain = (!quadView &&
                                                   static_cast<u32>(std::max(1.0f, r.z - r.x)) == mainWin.width() &&
                                                   static_cast<u32>(std::max(1.0f, r.w - r.y)) == mainWin.height());
                            render::ViewportTargets& pickTargets = fullMain ? mainTargets : panes[activePaneIdx].targets;
                            const u32 x0 = static_cast<u32>(std::clamp(rx0, 0.0f, static_cast<f32>(pickTargets.width - 1)));
                            const u32 y0 = static_cast<u32>(std::clamp(ry0, 0.0f, static_cast<f32>(pickTargets.height - 1)));
                            const u32 x1 = static_cast<u32>(std::clamp(rx1, 0.0f, static_cast<f32>(pickTargets.width - 1)));
                            const u32 y1 = static_cast<u32>(std::clamp(ry1, 0.0f, static_cast<f32>(pickTargets.height - 1)));
                            auto hits = renderer.marqueeSelectSync(pickTargets, x0, y0, x1, y1, renderer.uploadedInstanceCount());
                            collectMarqueeVisibleSplines(scene, activeCam, pw, ph, rx0, ry0, rx1, ry1, hits);
                            // Also include Lights/Cameras/Targets & edge-on planar meshes whose projected centers/bounds fall inside the marquee!
                            {
                                std::unordered_set<u64> seenH;
                                seenH.reserve(hits.size() + 32u);
                                for (EntityId h : hits) seenH.insert(h.raw);
                                const auto& ids = scene.entityIds();
                                const auto& ks  = scene.kinds();
                                const auto& ws  = scene.worldTransforms();
                                const auto& ms  = scene.meshIndices();
                                for (u32 i = 0; i < scene.count(); ++i) {
                                    if (!scene.isSlotVisibleEffective(i) || seenH.contains(ids[i].raw)) continue;
                                    const EntityKind ek = ks[i];
                                    if (ek == EntityKind::Light || ek == EntityKind::Camera || ek == EntityKind::Target) {
                                        Vec2f sp{};
                                        if (activeCam.projectWorldToScreen(ws[i].translationVec(), pw, ph, sp) && inRect(sp)) {
                                            hits.push_back(ids[i]);
                                            seenH.insert(ids[i].raw);
                                        }
                                    } else if (ms[i] < assets.canonical.size() && assets.canonical[ms[i]].bounds.min.x <= assets.canonical[ms[i]].bounds.max.x) {
                                        const auto& b = assets.canonical[ms[i]].bounds;
                                        const Vec3f ext = b.max - b.min;
                                        const f32 minE = std::min({ext.x, ext.y, ext.z});
                                        const f32 maxE = std::max({ext.x, ext.y, ext.z});
                                        if (minE <= maxE * 0.02f) {
                                            const Vec3f c = b.center();
                                            Vec2f sp{};
                                            if (activeCam.projectWorldToScreen(ws[i].transformPoint({c.x, c.y, c.z}), pw, ph, sp) && inRect(sp)) {
                                                hits.push_back(ids[i]);
                                                seenH.insert(ids[i].raw);
                                            }
                                        }
                                    }
                                }
                            }
                            std::string mode = marqueeAddLatched ? "add" : (marqueeToggleLatched ? "toggle" : "replace");
                            cmdBus.dispatch("scene.selectMany", {{"entities", std::move(hits)}, {"mode", mode}});
                            statusBanner = "GPU Marquee selected " + std::to_string(scene.selectedCount()) + " objs";
                        }
                    }
                }
            } else {
                EntityId compOwner{}; u32 compMeshIdx = kInvalidU32;
                const bool hasCompTarget = ensureComponentTopology(compOwner, compMeshIdx);
                const EntityId activeSplineId = syncSplineSelOwner();

                // Live hover hit-test on Spline, Component, or Object Gizmo (OP-10.01: tests hovered quad pane; hides during polygon tools!)
                const bool polyToolHidesGizmo = meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive;
                const u32 gPane = quadView ? std::min<u32>(hoveredPaneIdx, 3u) : activePaneIdx;
                f32 glx = lx, gly = ly; u32 gpw = pw, gph = ph;
                if (gPane != activePaneIdx) localMouseInPane(gPane, in.mouseX, in.mouseY, glx, gly, gpw, gph);
                const ViewportCamera& gCam = panes[gPane].cam;
                if (!in.mouseInside || uiBlocksNow || polyToolHidesGizmo) {
                    gizmo.clearHover();
                } else if (editMode != mesh_edit::EditMode::Object && activeSplineId.isValid() && !splineSel.empty()) {
                    const SplineNodeData* sd = scene.splineData(activeSplineId);
                    Vec3d spPivot{};
                    bool allowRS = false;
                    if (sd && spline_edit::computeSplineSelectionFrame(sd->cage, splineSel,
                                                                       scene.worldTransforms()[scene.toDense(activeSplineId)],
                                                                       spPivot, allowRS)) {
                        Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                          ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(activeSplineId)])
                                          : Mat4d::identity();
                        if (gizmo.hasTempCompPivot()) {
                            spPivot = gizmo.tempCompPivotWorld();
                            if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                                basis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                            }
                        }
                        const bool allowScale = allowRS && !gizmo.pivotEdit();
                        const bool allowRot   = allowRS || gizmo.pivotEdit();
                        gizmo.hitTestFrame(spPivot, basis, allowScale, allowRot, gCam, gpw, gph, uiState.effUiScale, glx, gly);
                    } else {
                        gizmo.clearHover();
                    }
                } else if (hasCompTarget) {
                    Vec3d compPivot{};
                    if (mesh_edit::computeComponentFrame(assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                         scene.worldTransforms()[scene.toDense(compOwner)], compPivot)) {
                        const bool loneVert = (editMode == mesh_edit::EditMode::Vertex && compSel.vertices.size() == 1);
                        Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                          ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(compOwner)])
                                          : Mat4d::identity();
                        if (gizmo.hasTempCompPivot()) {
                            compPivot = gizmo.tempCompPivotWorld();
                            if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                                basis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                            }
                        }
                        const bool allowScale = !loneVert && !gizmo.pivotEdit();
                        const bool allowRot   = !loneVert || gizmo.pivotEdit();
                        gizmo.hitTestFrame(compPivot, basis, allowScale, allowRot, gCam, gpw, gph, uiState.effUiScale, glx, gly);
                    } else {
                        gizmo.clearHover();
                    }
                } else if (uvProjectionMode && uvProjectionTarget.isValid() && scene.isAlive(uvProjectionTarget)) {
                    const u32 sl = scene.toDense(uvProjectionTarget);
                    const u32 mi = scene.meshIndices()[sl];
                    const auto* sp = scene.splinePatchParams(uvProjectionTarget);
                    if (mi < assets.canonical.size() && !assets.canonical[mi].hasAuthoredUv) {
                        const Mat4d& ow = scene.worldTransforms()[sl];
                        const Mat4d lp  = assets.canonical[mi].hasCustomUvProjection ? assets.canonical[mi].uvProjectionMatrix
                                        : ((sp && sp->hasCustomUvProjection) ? sp->uvProjectionMatrix : SceneStore::initialCubicProjectionForWorld(ow));
                        const Mat4d bw  = Mat4d::mulAffine(ow, lp);
                        const Mat4d bb  = (gizmo.coordSpace() == editor::CoordSpace::Object) ? Mat4d::polarDecomposeBasis(bw) : Mat4d::identity();
                        gizmo.hitTestFrame(bw.translationVec(), bb, true, true, gCam, gpw, gph, uiState.effUiScale, glx, gly);
                    } else {
                        gizmo.clearHover();
                    }
                } else if (gPane == 0u && lookThroughCamera && activeCameraEntity.isValid() &&
                           scene.selectedCount() == 1u && scene.selectedEntity() == activeCameraEntity) {
                    gizmo.clearHover();
                } else {
                    gizmo.hitTest(scene, gCam, gpw, gph, uiState.effUiScale, glx, gly);
                }

                // W3.3 + W3.4: Live component, spline & polygon tool hover highlight across active/hovered viewport pane!
                meshCompHover.clear();
                splineCtrlHover.clear();
                meshBridgeHoverEdges.clear();
                meshCloseHoleHoverEdges.clear();
                meshLoopSelectHoverEdges.clear();
                if (meshBridgeActive && meshBridgeHasEdgeA) meshBridgeHoverEdges.push_back(meshBridgeEdgeA);
                if (in.mouseInside && !uiBlocksNow && !in.leftDown && !in.middleDown && !in.rightDown &&
                    gizmo.hoveredPart() == editor::GizmoPart::None && editMode != mesh_edit::EditMode::Object) {
                    const u32 hPane = std::min<u32>(hoveredPaneIdx, 3u);
                    if (panes[hPane].shadingMode != render::ShadingMode::Off) {
                        f32 hlx = 0.0f, hly = 0.0f; u32 hpw = 1, hph = 1;
                        localMouseInPane(hPane, in.mouseX, in.mouseY, hlx, hly, hpw, hph);
                        const ViewportCamera& hCam = panes[hPane].cam;
                        render::PickResultCpu hPk{};
                        Vec3d hWorld{};
                        f32 hDepth = -1.0f;
                        const bool hHasPick = resolvePanePick(hPane, hlx, hly, hpw, hph, false, hPk, hWorld, hDepth);
                        if (activeSplineId.isValid()) {
                            if (editMode == mesh_edit::EditMode::Polygon) {
                                const EntityId patchSurf = resolveSplinePatchSurfaceOwner(activeSplineId);
                                if (patchSurf.isValid() && scene.isAlive(patchSurf) && hHasPick && hPk.entityRaw == patchSurf.raw) {
                                    const u32 pmIdx = scene.meshIndices()[scene.toDense(patchSurf)];
                                    if (pmIdx < assets.canonical.size()) {
                                        const u32 cTri = assets.meshlets[pmIdx].resolveCanonicalTriangle(hPk.meshletAndTri >> 8u, hPk.meshletAndTri & 0xFFu);
                                        if (cTri < assets.canonical[pmIdx].triCellIds.size()) {
                                            splineCtrlHover.valid       = true;
                                            splineCtrlHover.owner       = patchSurf;
                                            splineCtrlHover.patchCellId = assets.canonical[pmIdx].triCellIds[cTri];
                                        }
                                    }
                                }
                            }
                            if (!splineCtrlHover.valid) {
                                if (const SplineNodeData* sd = scene.splineData(activeSplineId)) {
                                    const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                    auto projFn = [&](Vec3d wp, Vec2f& outPx) { return hCam.projectWorldToScreen(wp, hpw, hph, outPx); };
                                    const auto hit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, hlx, hly, 11.0f * uiState.effUiScale);
                                    if (hit.kind != spline_edit::SplinePickKind::None) {
                                        splineCtrlHover.valid         = true;
                                        splineCtrlHover.owner         = activeSplineId;
                                        splineCtrlHover.kind          = hit.kind;
                                        splineCtrlHover.index         = hit.index;
                                        splineCtrlHover.handleIsStart = hit.handleIsStart;
                                    }
                                }
                            }
                        } else if (hasCompTarget) {
                            const bool hCheckOcc = isSurfaceSnapShadingMode(panes[hPane].shadingMode);
                            if (meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive) {
                                updatePolygonToolHover(compOwner, compMeshIdx, hCam, hpw, hph, uiState.effUiScale,
                                                       hlx, hly, hHasPick && hPk.entityRaw == compOwner.raw, hPk, hCheckOcc);
                            } else {
                                meshCompHover = pickMeshComponentScreen(
                                    scene, assets, compOwner, compTopo, editMode, hCam, hpw, hph, uiState.effUiScale,
                                    hlx, hly, hHasPick, hPk, hCheckOcc);
                            }
                        }
                    }
                }

                bool captured = false;
                if (!exePlayerMode && in.leftJustPressed && !in.rightDown) {
                    if (splineDrawActive) {
                        // Press places point & dragging before release pulls out smooth Bezier handles!
                        // Ctrl+Click an existing spline's open endpoint continues drawing from it.
                        Vec3d rayO{}, rayD{};
                        activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                        const Vec3f cf = activeCam.forward();
                        Vec3d planeN{cf.x, cf.y, cf.z};
                        Vec3d planePt = activeCam.targetWorld();
                        if (activeCam.isOrtho()) {
                            const ViewKind vk = activeCam.viewKind();
                            planeN = (vk == ViewKind::Top) ? Vec3d{0.0, 1.0, 0.0}
                                   : (vk == ViewKind::Front ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 0.0, 1.0});
                            planePt = {0.0, 0.0, 0.0};
                        }
                        bool continuedExisting = false;
                        if (in.ctrlDown && activeSplineId.isValid()) {
                            if (const auto* sd = scene.splineData(activeSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                auto projFn = [&](Vec3d wp, Vec2f& outPx) { return activeCam.projectWorldToScreen(wp, pw, ph, outPx); };
                                const auto hit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, lx, ly, 12.0f * uiState.effUiScale);
                                if (hit.kind == spline_edit::SplinePickKind::Vertex) {
                                    if (splineDrawEntity == activeSplineId && splineDrawLastVert != kInvalidU32 &&
                                        splineDrawLastVert != hit.index && splineDrawLastVert < sd->cage.vertices.size()) {
                                        // Ctrl+Click another vertex on the same spline connects a real cubic segment!
                                        SplineNodeData next = *sd;
                                        const Vec3d pa = next.cage.vertices[splineDrawLastVert].pos;
                                        const Vec3d pb = next.cage.vertices[hit.index].pos;
                                        SplineSegment seg{};
                                        seg.id = "s" + std::to_string(next.cage.segments.size());
                                        seg.a  = splineDrawLastVert;
                                        seg.b  = hit.index;
                                        seg.ha = splineDrawHasPendingOut ? splineDrawPendingOutH : Vec3d{0.0, 0.0, 0.0};
                                        seg.hb = Vec3d{0.0, 0.0, 0.0};
                                        if (splineDrawHasPendingOut) { seg.hasSoft = true; seg.soft = true; }
                                        splineDrawHasPendingOut = false;
                                        next.cage.segments.push_back(std::move(seg));
                                        scene.setSplineData(splineDrawEntity, next, true);
                                        splineDrawLastVert = hit.index;
                                        splineSel.selectVertex(hit.index, false, false);
                                        statusBanner = "Spline Draw: connected segment to vertex #" + std::to_string(hit.index);
                                    } else {
                                        splineDrawEntity   = activeSplineId;
                                        splineDrawIsDraft  = false;
                                        splineDrawLastVert = hit.index;
                                        splineSel.selectVertex(hit.index, false, false);
                                        statusBanner       = "Spline Draw: continuing from vertex #" + std::to_string(hit.index);
                                    }
                                    continuedExisting = true;
                                }
                            }
                        }
                        if (!continuedExisting) {
                            if (splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity) && splineDrawLastVert != kInvalidU32) {
                                if (const auto* sd = scene.splineData(splineDrawEntity); sd && splineDrawLastVert < sd->cage.vertices.size()) {
                                    planePt = scene.worldTransforms()[scene.toDense(splineDrawEntity)].transformPoint(sd->cage.vertices[splineDrawLastVert].pos);
                                }
                            }
                            const f64 denom = dot(rayD, planeN);
                            if (std::abs(denom) > 1e-8) {
                                const Vec3d hitW = rayO + rayD * (dot(planePt - rayO, planeN) / denom);
                                if (!splineDrawEntity.isValid() || !scene.isAlive(splineDrawEntity)) {
                                    // Deferred Undo: 1st lone point is a draft entity until the 1st segment is placed!
                                    EntityCreateDesc d{};
                                    d.name  = "Spline_" + std::to_string(scene.count() + 1);
                                    d.kind  = EntityKind::Spline;
                                    if (!activeCam.isOrtho()) {
                                        const Vec3f cr = activeCam.right();
                                        const Vec3f cu = activeCam.up();
                                        const Vec3d col0{cr.x, cr.y, cr.z};
                                        const Vec3d col1{cu.x, cu.y, cu.z};
                                        const Vec3d col2 = cross(col0, col1);
                                        Mat4d cfMat = Mat4d::identity();
                                        cfMat.m[0] = col0.x; cfMat.m[1] = col0.y; cfMat.m[2]  = col0.z;
                                        cfMat.m[4] = col1.x; cfMat.m[5] = col1.y; cfMat.m[6]  = col1.z;
                                        cfMat.m[8] = col2.x; cfMat.m[9] = col2.y; cfMat.m[10] = col2.z;
                                        d.local = cfMat;
                                        d.pivot = Mat4d::inverseAffine(cfMat);
                                    } else {
                                        const ViewKind vk = activeCam.viewKind();
                                        Mat4d of = Mat4d::identity();
                                        if (vk == ViewKind::Top) {
                                            of.m[5] = 0.0;  of.m[6] = 1.0;
                                            of.m[9] = -1.0; of.m[10] = 0.0;
                                        } else if (vk == ViewKind::Front) {
                                            of.m[0] = 0.0;  of.m[2] = -1.0;
                                            of.m[8] = 1.0;  of.m[10] = 0.0;
                                        }
                                        d.local = of;
                                        d.pivot = Mat4d::identity();
                                    }
                                    const Vec3d v0 = Mat4d::inverseAffine(d.local).transformPoint(hitW);
                                    d.splineData.cage.version = 4;
                                    d.splineData.cage.vertices.push_back({"v0", v0});
                                    d.localSphere = {static_cast<f32>(v0.x), static_cast<f32>(v0.y), static_cast<f32>(v0.z), 0.5f};
                                    splineDrawEntity        = scene.createEntity(d);
                                    splineDrawIsDraft       = true;
                                    splineDrawLastVert      = 0u;
                                    splineDrawHasPendingOut = false;
                                    scene.selectSingle(splineDrawEntity);
                                    splineSel.clear();
                                    splineSel.selectVertex(0u, false, false);
                                    editorUi.scrollToSelected(scene);
                                    statusBanner = "Spline Draw: placed start point (drag for handle, Enter/Esc cancel)";
                                    splineDrawDraggingH = true;
                                } else if (const auto* sd = scene.splineData(splineDrawEntity)) {
                                    const u32 slDr = scene.toDense(splineDrawEntity);
                                    const Mat4d& sw = scene.worldTransforms()[slDr];
                                    const Vec3d hitL = Mat4d::inverseAffine(sw).transformPoint(hitW);
                                    bool closeLoop = false;
                                    if (sd->cage.vertices.size() >= 3) {
                                        Vec2f startPx{};
                                        if (activeCam.projectWorldToScreen(sw.transformPoint(sd->cage.vertices[0].pos), pw, ph, startPx)) {
                                            if (std::hypot(startPx.x - lx, startPx.y - ly) <= 12.0f * uiState.effUiScale) {
                                                closeLoop = true;
                                            }
                                        }
                                    }
                                    const bool hadPrevOut = splineDrawHasPendingOut;
                                    const Vec3d prevOutH  = splineDrawPendingOutH;
                                    splineDrawHasPendingOut = false;
                                    SplineNodeData next = *sd;
                                    const u32 nv = spline_edit::appendSplinePoint(next.cage, hitL, splineDrawLastVert, closeLoop, in.shiftDown);
                                    if (hadPrevOut && !next.cage.segments.empty()) {
                                        auto& newSeg   = next.cage.segments.back();
                                        newSeg.ha      = prevOutH;
                                        newSeg.hasSoft = true;
                                        newSeg.soft    = true;
                                    }
                                    if (splineDrawIsDraft) {
                                        // First real segment: stage live and commit 1 Undo on release (so dragged handle is included!)
                                        scene.setSplineData(splineDrawEntity, next, false);
                                        splineDrawIsDraft         = false;
                                        splineDrawHasPendingUndo  = !closeLoop;
                                        splineDrawPendingWasDraft = !closeLoop;
                                        if (closeLoop) {
                                            EntityCreateDesc redoDesc{};
                                            redoDesc.guid        = scene.guids()[slDr];
                                            redoDesc.name        = scene.names()[slDr];
                                            redoDesc.kind        = EntityKind::Spline;
                                            redoDesc.local       = scene.localTransforms()[slDr];
                                            redoDesc.pivot       = scene.localPivots()[slDr];
                                            redoDesc.colorRgba8  = scene.colors()[slDr];
                                            redoDesc.materialId  = scene.materialIds()[slDr];
                                            redoDesc.localSphere = scene.localSpheres()[slDr];
                                            redoDesc.splineData  = next;
                                            const Guid128 dg = redoDesc.guid;
                                            HistoryEntry he{}; he.label = "Draw Spline";
                                            HistoryCustomOp op{}; op.approxBytes = 1024u;
                                            op.undoFn = [&scene, dg]() {
                                                if (EntityId e = scene.findByGuid(dg); e.isValid()) scene.destroyEntity(e);
                                            };
                                            op.redoFn = [&scene, redoDesc]() {
                                                EntityId e = scene.createEntity(redoDesc);
                                                scene.selectSingle(e);
                                            };
                                            he.ops.push_back(std::move(op));
                                            scene.commitHistory(std::move(he));
                                        }
                                    } else if (closeLoop) {
                                        scene.setSplineData(splineDrawEntity, next, true);
                                    } else {
                                        splineDrawUndoBefore      = *sd;
                                        splineDrawHasPendingUndo  = true;
                                        splineDrawPendingWasDraft = false;
                                        scene.setSplineData(splineDrawEntity, next, false);
                                    }
                                    splineDrawLastVert = nv;
                                    splineSel.selectVertex(nv, false, false);
                                    if (closeLoop) {
                                        splineDrawActive    = false;
                                        splineDrawDraggingH = false;
                                        splineDrawIsDraft   = false;
                                        splineDrawEntity    = EntityId::invalid();
                                        splineDrawLastVert  = kInvalidU32;
                                        statusBanner        = "Closed drawn spline loop";
                                    } else {
                                        splineDrawDraggingH = true;
                                        statusBanner = "Spline Draw: point #" + std::to_string(nv) + " (drag for Bezier handle)";
                                    }
                                }
                            }
                        }
                        captured = true;
                    } else if (meshLineCutActive && hasCompTarget) {
                        const bool cOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                        render::PickResultCpu startPk{};
                        Vec3d startW{}; f32 startD = -1.0f;
                        const bool startSurf = resolvePanePick(activePaneIdx, lx, ly, pw, ph, true, startPk, startW, startD) &&
                                               (startPk.entityRaw == compOwner.raw);
                        meshLineCutDragStart = sampleLineCutPoint(
                            compOwner, compMeshIdx, activeCam, pw, ph, uiState.effUiScale, lx, ly, startSurf, startPk, cOcc, 0u, activePaneIdx);
                        meshLineCutDragging = true;
                        meshLineCutWindowId = 0u;
                        meshLineCutPaneIdx  = activePaneIdx;
                        captured            = true;
                    } else if (meshBridgeActive && hasCompTarget) {
                        mainLeftPressPx = {in.mouseX, in.mouseY};
                        const bool bOcc = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                        render::PickResultCpu bPk{};
                        Vec3d bW{}; f32 bD = -1.0f;
                        const bool bSurf = resolvePanePick(activePaneIdx, lx, ly, pw, ph, true, bPk, bW, bD) &&
                                           (bPk.entityRaw == compOwner.raw);
                        const MeshComponentHover bHit = pickMeshComponentScreen(
                            scene, assets, compOwner, compTopo, mesh_edit::EditMode::Edge, activeCam, pw, ph, uiState.effUiScale,
                            lx, ly, bSurf, bPk, bOcc);
                        if (bHit.valid && isBoundaryEdgeInTopo(compTopo, bHit.edge)) {
                            if (!meshBridgeHasEdgeA) {
                                meshBridgeEdgeA    = bHit.edge;
                                meshBridgeHasEdgeA = true;
                                compSel.selectEdge(bHit.edge, false, false);
                                meshBridgeDragging = true;
                                meshBridgeWindowId = 0u;
                                statusBanner = "Bridge: drag or click second boundary edge to connect";
                                captured = true;
                            } else if (!(bHit.edge == meshBridgeEdgeA)) {
                                const mesh_edit::ComponentSelection beforeSel = compSel;
                                CanonicalMesh before = assets.canonical[compMeshIdx];
                                const u32 added = mesh_edit::bridgeEdges(assets.canonical[compMeshIdx], meshBridgeEdgeA, bHit.edge);
                                if (added > 0) {
                                    meshBridgeHasEdgeA  = false;
                                    meshBridgeHasPreSel = false;
                                    meshBridgeHoverEdges.clear();
                                    commitMeshMutationWithUndo(compMeshIdx, std::move(before), "Bridge Edges", beforeSel);
                                    statusBanner = "Bridged 2 edges (+" + std::to_string(added) + " tris)";
                                } else {
                                    statusBanner = "Bridge failed: overlapping or invalid pair (first edge kept active)";
                                }
                                captured = true;
                            } else {
                                captured = true;
                            }
                        } else if (bHit.valid) {
                            statusBanner = "Bridge requires open boundary edges";
                            captured = true;
                        } else {
                            captured = false; // Allow orbit on empty space
                        }
                    } else if (splineLineCutActive || meshCloseHoleActive || meshLoopSelectActive) {
                        captured = false; // Handled on clean click release below (drag still orbits!)
                    } else if (uiState.marqueeMode || in.altDown) {
                        // Frame contract: Alt+Left-Drag = Marquee in every viewport & mode (Shift adds, Ctrl toggles latched!)
                        marqueeDragging      = true;
                        marqueeAddLatched    = in.shiftDown;
                        marqueeToggleLatched = in.ctrlDown;
                        marqueeRectPx        = {in.mouseX, in.mouseY, in.mouseX, in.mouseY};
                        captured             = true;
                    } else {
                        // W3.4: Explicit gizmo scale arms beat nearby controls; otherwise active spline handles (any view)
                        // and orthographic spline vertices permit direct first-press dragging (HTML FrameSpline parity!)
                        const auto gPartNow = gizmo.hoveredPart();
                        const bool isExplicitScaleHit =
                            (gPartNow == editor::GizmoPart::ScaleX || gPartNow == editor::GizmoPart::ScaleY ||
                             gPartNow == editor::GizmoPart::ScaleZ);
                        if (activeSplineId.isValid() && editMode != mesh_edit::EditMode::Object && !isExplicitScaleHit) {
                            if (const SplineNodeData* sd = scene.splineData(activeSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                auto projFn = [&](Vec3d wp, Vec2f& outPx) { return activeCam.projectWorldToScreen(wp, pw, ph, outPx); };
                                const auto spHit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, lx, ly, 11.0f * uiState.effUiScale);
                                const bool hitHandle = (spHit.kind == spline_edit::SplinePickKind::Handle);
                                const auto hasSpVert = [&](u32 vi) {
                                    return std::find(splineSel.vertices.begin(), splineSel.vertices.end(), vi) != splineSel.vertices.end();
                                };
                                const bool hitOrthoVert =
                                    (spHit.kind == spline_edit::SplinePickKind::Vertex &&
                                     gPartNow == editor::GizmoPart::None &&
                                     (activeCam.isOrtho() || hasSpVert(spHit.index)));
                                if (hitOrthoVert && activeCam.isOrtho() && !in.shiftDown && !in.ctrlDown) {
                                    // OP-05.09: Ordinary orthographic spline direct drag uses lastGizmoOp (E/R/T)!
                                    if (!hasSpVert(spHit.index)) {
                                        splineSel.selectVertex(spHit.index, false, false);
                                    }
                                    Vec3d tmpP{};
                                    bool allowRS = false;
                                    spline_edit::computeSplineSelectionFrame(sd->cage, splineSel, sw, tmpP, allowRS);
                                    const editor::GizmoPart viewPart = gizmo.resolveViewDragPart(
                                        allowRS && !gizmo.pivotEdit(), allowRS || gizmo.pivotEdit());
                                    if (gizmo.beginSplineDragEx(scene, activeSplineId, splineSel, activeCam, pw, ph,
                                                                uiState.effUiScale, lx, ly, false, false, viewPart)) {
                                        gizmoOwnerWindowId = 0u;
                                        captured = true;
                                    }
                                } else if (hitHandle || hitOrthoVert) {
                                    const Vec3f cf = activeCam.forward();
                                    Vec3d pN{cf.x, cf.y, cf.z};
                                    if (activeCam.isOrtho()) {
                                        const ViewKind vk = activeCam.viewKind();
                                        pN = (vk == ViewKind::Top) ? Vec3d{0.0, 1.0, 0.0}
                                           : (vk == ViewKind::Front ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 0.0, 1.0});
                                    }
                                    Vec3d anchorW = sw.translationVec();
                                    if (hitHandle && spHit.index < sd->cage.segments.size()) {
                                        const auto& seg = sd->cage.segments[spHit.index];
                                        const u32 av = spHit.handleIsStart ? seg.a : seg.b;
                                        if (av < sd->cage.vertices.size()) anchorW = sw.transformPoint(sd->cage.vertices[av].pos);
                                        splineSel.selectHandle({spHit.index, spHit.handleIsStart});
                                        splineDirectDragHandle = {spHit.index, spHit.handleIsStart};
                                        splineDirectDragVert   = kInvalidU32;
                                    } else if (spHit.index < sd->cage.vertices.size()) {
                                        anchorW = sw.transformPoint(sd->cage.vertices[spHit.index].pos);
                                        if (!hasSpVert(spHit.index) && !in.shiftDown && !in.ctrlDown) {
                                            splineSel.selectVertex(spHit.index, false, false);
                                        }
                                        splineDirectDragHandle = {};
                                        splineDirectDragVert   = spHit.index;
                                    }
                                    Vec3d rO{}, rD{};
                                    activeCam.screenToWorldRay(lx, ly, pw, ph, rO, rD);
                                    const f64 den = dot(rD, pN);
                                    const Vec3d startW = (std::abs(den) > 1e-8) ? (rO + rD * (dot(anchorW - rO, pN) / den)) : anchorW;
                                    splineDirectDragActive    = true;
                                    splineDirectDragIsHandle  = hitHandle;
                                    splineDirectDragEntity    = activeSplineId;
                                    splineDirectDragBefore    = *sd;
                                    splineDirectDragPlaneN    = pN;
                                    splineDirectDragAnchorW   = anchorW;
                                    splineDirectDragStartHitL = Mat4d::inverseAffine(sw).transformPoint(startW);
                                    splineDirectDragModified  = false;
                                    captured                  = true;
                                }
                            }
                        }
                        if (!captured && editMode != mesh_edit::EditMode::Object && activeSplineId.isValid() && !splineSel.empty() &&
                            gizmo.beginSplineDragEx(scene, activeSplineId, splineSel, activeCam, pw, ph, uiState.effUiScale, lx, ly,
                                                    in.ctrlDown, in.shiftDown)) {
                            gizmoOwnerWindowId = 0u;
                            captured = true;
                        } else if (!captured && hasCompTarget &&
                            gizmo.beginComponentDragEx(scene, compOwner, assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                       activeCam, pw, ph, uiState.effUiScale, lx, ly,
                                                       softSelectionEnabled, softSelectionRadius, in.ctrlDown, in.shiftDown)) {
                            gizmoOwnerWindowId = 0u;
                            assets.rebuildMesh(compMeshIdx);
                            gpuMeshesDirty = true;
                            captured = true;
                        } else if (!captured && uvProjectionMode && uvProjectionTarget.isValid() && scene.isAlive(uvProjectionTarget)) {
                            const u32 sl = scene.toDense(uvProjectionTarget);
                            const u32 mi = scene.meshIndices()[sl];
                            const auto* sp = scene.splinePatchParams(uvProjectionTarget);
                            if (mi < assets.canonical.size() && !assets.canonical[mi].hasAuthoredUv) {
                                const Mat4d& ow = scene.worldTransforms()[sl];
                                uvProjDragBeforeHad = assets.canonical[mi].hasCustomUvProjection || (sp && sp->hasCustomUvProjection);
                                const Mat4d lp = assets.canonical[mi].hasCustomUvProjection ? assets.canonical[mi].uvProjectionMatrix
                                               : ((sp && sp->hasCustomUvProjection) ? sp->uvProjectionMatrix : SceneStore::initialCubicProjectionForWorld(ow));
                                if (gizmo.beginUvProjectionDrag(ow, lp, activeCam, pw, ph, uiState.effUiScale, lx, ly)) {
                                    gizmoOwnerWindowId = 0u;
                                    captured = true;
                                }
                            }
                        } else if (!captured && !hasCompTarget &&
                                   !(activePaneIdx == 0u && lookThroughCamera && activeCameraEntity.isValid() &&
                                     scene.selectedCount() == 1u && scene.selectedEntity() == activeCameraEntity) &&
                                   gizmo.beginDrag(scene, activeCam, pw, ph, uiState.effUiScale, lx, ly, in.ctrlDown, assets.canonical)) {
                            gizmoOwnerWindowId = 0u;
                            captured = true;
                        } else if (!captured && editMode == mesh_edit::EditMode::Object && scene.animation().hasTracks()) {
                            // Hit-test 3D Motion Path spatial Bezier handles first, then keyframe diamonds!
                            const EntityId selM = scene.selectedEntity();
                            std::vector<Vec3d> pathPts, keyPts;
                            std::vector<f64> keyFrames;
                            if (selM.isValid() && scene.isAlive(selM) &&
                                scene.animation().sampleEntityMotionPath(scene, selM, 48u, pathPts, keyPts, &keyFrames)) {
                                const f32 hitRad = 10.0f * uiState.effUiScale;
                                f32 bestD = hitRad;
                                size_t bestIdx = keyPts.size();
                                u8 bestPart = 0u;
                                Vec3d bestStartW{};
                                Vec3d bestAnchorW{};
                                f64 bestOppLen = 0.0;

                                const u32 slM = scene.toDense(selM);
                                const Guid128 gM = scene.guids()[slM];
                                const auto* tx = scene.animation().findTrack(gM, AnimChannelKind::PosX);
                                const auto* ty = scene.animation().findTrack(gM, AnimChannelKind::PosY);
                                const auto* tz = scene.animation().findTrack(gM, AnimChannelKind::PosZ);
                                auto findKfAt = [](const AnimationTrack* tr, f64 f) -> const Keyframe* {
                                    if (!tr) return nullptr;
                                    for (const auto& k : tr->keys) if (std::abs(k.frame - f) <= 0.25) return &k;
                                    return nullptr;
                                };

                                for (size_t ki = 0; ki < keyPts.size() && ki < keyFrames.size(); ++ki) {
                                    const f64 kfFrame = keyFrames[ki];
                                    const Mat4d parentW = scene.animation().evaluateParentWorldAt(scene, selM, kfFrame);
                                    const Keyframe* kx = findKfAt(tx, kfFrame);
                                    const Keyframe* ky = findKfAt(ty, kfFrame);
                                    const Keyframe* kz = findKfAt(tz, kfFrame);
                                    const Vec3d inLocal{kx ? kx->inTangent.y : 0.0, ky ? ky->inTangent.y : 0.0, kz ? kz->inTangent.y : 0.0};
                                    const Vec3d outLocal{kx ? kx->outTangent.y : 0.0, ky ? ky->outTangent.y : 0.0, kz ? kz->outTangent.y : 0.0};
                                    if (ki > 0 && length(inLocal) > 1e-6) {
                                        const Vec3d inW = keyPts[ki] + parentW.transformVector(inLocal);
                                        Vec2f hp{};
                                        if (activeCam.projectWorldToScreen(inW, pw, ph, hp, nullptr, false)) {
                                            const f32 d = std::hypot(hp.x - lx, hp.y - ly);
                                            if (d <= bestD) { bestD = d; bestIdx = ki; bestPart = 1u; bestStartW = inW; bestAnchorW = keyPts[ki]; bestOppLen = length(outLocal); }
                                        }
                                    }
                                    if (ki + 1 < keyPts.size() && length(outLocal) > 1e-6) {
                                        const Vec3d outW = keyPts[ki] + parentW.transformVector(outLocal);
                                        Vec2f hp{};
                                        if (activeCam.projectWorldToScreen(outW, pw, ph, hp, nullptr, false)) {
                                            const f32 d = std::hypot(hp.x - lx, hp.y - ly);
                                            if (d <= bestD) { bestD = d; bestIdx = ki; bestPart = 2u; bestStartW = outW; bestAnchorW = keyPts[ki]; bestOppLen = length(inLocal); }
                                        }
                                    }
                                    Vec2f px{};
                                    if (activeCam.projectWorldToScreen(keyPts[ki], pw, ph, px, nullptr, false)) {
                                        const f32 d = std::hypot(px.x - lx, px.y - ly);
                                        if (d <= bestD) { bestD = d; bestIdx = ki; bestPart = 0u; bestStartW = keyPts[ki]; bestAnchorW = keyPts[ki]; bestOppLen = 0.0; }
                                    }
                                }
                                if (bestIdx < keyPts.size()) {
                                    motionKeyDragging     = true;
                                    motionKeyDragMoved    = false;
                                    motionKeyDragPart     = bestPart;
                                    motionKeyEntity       = selM;
                                    motionKeyFrame        = keyFrames[bestIdx];
                                    motionKeyStartW       = bestStartW;
                                    motionKeyAnchorW      = bestAnchorW;
                                    motionKeyDragOppLen   = bestOppLen;
                                    motionKeyPressPx      = {in.mouseX, in.mouseY};
                                    motionKeyPlaneN       = normalize(activeCam.targetWorld() - activeCam.positionWorld());
                                    if (length(motionKeyPlaneN) < 1e-6) motionKeyPlaneN = {0.0, 0.0, 1.0};
                                    motionKeyBeforeTracks = scene.animation().tracks();
                                    captured              = true;
                                }
                            }
                        }
                    }
                }

                if (!captured && playerNavAllowed) {
                    // On fresh uncaptured left-press (not chorded with right), lock cursor-anchored orbit pivot & record press origin for Ortho marquee!
                    if (in.leftJustPressed && !in.rightDown) {
                        mainLeftPressPx = {in.mouseX, in.mouseY};
                        bool fromSurf = false;
                        render::PickResultCpu pressPk{};
                        Vec3d pressMeshW{};
                        bool pressHasMesh = false;
                        const Vec3d anchorW = resolveNavAnchor(
                            activePaneIdx, lx, ly, pw, ph, true, fromSurf, &pressPk, &pressMeshW, &pressHasMesh);
                        mainPressPick         = pressPk;
                        mainPressPickValid    = true;
                        mainPressPickWorld    = pressMeshW;
                        mainPressPickHasWorld = pressHasMesh;
                        if (!activeCam.isOrtho()) {
                            mainOrbitAnchor  = activeCam.beginOrbitDrag(anchorW, fromSurf);
                            mainOrbitAccumDx = 0.0;
                            mainOrbitAccumDy = 0.0;
                        } else if (fromSurf) {
                            activeCam.rememberSurfacePoint(anchorW);
                        }
                    }

                    const bool lookAroundHeld = mainViewportPressOwned && in.leftDown && in.rightDown;
                    if (mainLookAroundActive && !lookAroundHeld) {
                        mainLookAroundActive = false;
                        if (mainViewportPressOwned && in.leftDown && !activeCam.isOrtho()) {
                            bool fromSurf = false;
                            const Vec3d anchorW = resolveNavAnchor(activePaneIdx, lx, ly, pw, ph, false, fromSurf);
                            mainOrbitAnchor  = activeCam.beginOrbitDrag(anchorW, fromSurf);
                            mainOrbitAccumDx = 0.0;
                            mainOrbitAccumDy = 0.0;
                        } else if (mainViewportPressOwned && in.rightDown) {
                            bool fromSurf = false;
                            mainRightZoomAnchorPx    = {lx, ly};
                            mainRightZoomAnchor      = resolveNavAnchor(activePaneIdx, lx, ly, pw, ph, false, fromSurf);
                            mainRightZoomAnchorValid = true;
                        }
                    }

                    const bool orthoLeftMarqueeDrag = mainViewportPressOwned && in.leftDown && in.dragged && !in.rightDown && activeCam.isOrtho();
                    const bool navHeld = (mainViewportPressOwned && (lookAroundHeld || (in.leftDown && in.dragged && !orthoLeftMarqueeDrag) || in.middleDown || in.rightDown)) || in.touchPanning;
                    mainWin.updateEdgePointerLock(mainViewportPressOwned && (lookAroundHeld || (in.leftDown && in.dragged && !orthoLeftMarqueeDrag) || in.middleDown || in.rightDown));
                    bool camMovedByDrag = false;
                    if (lookAroundHeld) {
                        mainLookAroundActive = true;
                        if (!activeCam.isOrtho() && (std::abs(in.mouseDeltaX) > 1e-4f || std::abs(in.mouseDeltaY) > 1e-4f)) {
                            activeCam.lookAround(static_cast<f64>(in.mouseDeltaX) * 0.006,
                                                 static_cast<f64>(in.mouseDeltaY) * 0.006);
                            camMovedByDrag = true;
                        }
                    } else if (in.touchPanning) {
                        if (std::abs(in.touchPanDeltaX) > 1e-4f || std::abs(in.touchPanDeltaY) > 1e-4f) {
                            activeCam.pan(in.touchPanDeltaX, in.touchPanDeltaY, static_cast<f32>(ph), panSurfaceDepth);
                            camMovedByDrag = true;
                        }
                    } else if (mainViewportPressOwned && in.leftDown && in.dragged) {
                        if (activeCam.isOrtho()) {
                            // OP-05.09 & OP-09.05: In Ortho component mode with active selection, direct drag uses lastGizmoOp (E/R/T)
                            // AND supports Ctrl+drag Copy / Shift+drag Extrude on selected spline segments/vertex-groups!
                            bool startedCompViewDrag = false;
                            if (editMode != mesh_edit::EditMode::Object) {
                                f32 plx = lx, ply = ly;
                                u32 ppw = pw, pph = ph;
                                localMouseInPane(activePaneIdx, mainLeftPressPx.x, mainLeftPressPx.y, plx, ply, ppw, pph);
                                if (activeSplineId.isValid() && !splineSel.empty()) {
                                    if (const auto* sd = scene.splineData(activeSplineId)) {
                                        const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                        Vec3d tmpP{};
                                        bool allowRS = false;
                                        spline_edit::computeSplineSelectionFrame(sd->cage, splineSel, sw, tmpP, allowRS);
                                        const editor::GizmoPart vp = gizmo.resolveViewDragPart(
                                            allowRS && !gizmo.pivotEdit(), allowRS || gizmo.pivotEdit());
                                        if (gizmo.beginSplineDragEx(scene, activeSplineId, splineSel, activeCam, ppw, pph,
                                                                    uiState.effUiScale, plx, ply, in.ctrlDown, in.shiftDown, vp)) {
                                            gizmoOwnerWindowId = 0u;
                                            startedCompViewDrag = true;
                                        }
                                    }
                                } else if (hasCompTarget && !compSel.empty(editMode)) {
                                    const auto aff = compSel.affectedLogicalVertices(assets.canonical[compMeshIdx], compTopo, editMode);
                                    const bool loneV = (editMode == mesh_edit::EditMode::Vertex && aff.size() == 1);
                                    const editor::GizmoPart vp = gizmo.resolveViewDragPart(
                                        !loneV && !gizmo.pivotEdit(), !loneV || gizmo.pivotEdit());
                                    if (gizmo.beginComponentDragEx(scene, compOwner, assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                                   activeCam, ppw, pph, uiState.effUiScale, plx, ply,
                                                                   softSelectionEnabled, softSelectionRadius, in.ctrlDown, in.shiftDown, vp)) {
                                        gizmoOwnerWindowId = 0u;
                                        assets.rebuildMesh(compMeshIdx);
                                        gpuMeshesDirty = true;
                                        startedCompViewDrag = true;
                                    }
                                }
                            }
                            (void)startedCompViewDrag;
                        } else if (!(activePaneIdx == 0u && lookThroughCamera && scene.isCameraNavigationOwnedByAnimation(activeCameraEntity))) {
                            mainOrbitAccumDx += static_cast<f64>(in.mouseDeltaX);
                            mainOrbitAccumDy += static_cast<f64>(in.mouseDeltaY);
                            if (mainOrbitAnchor.valid) {
                                activeCam.updateOrbitDrag(mainOrbitAnchor, mainOrbitAccumDx * 0.006, mainOrbitAccumDy * 0.006);
                            } else {
                                activeCam.orbit(in.mouseDeltaX * 0.006, in.mouseDeltaY * 0.006);
                            }
                            camMovedByDrag = true;
                        }
                    } else if (mainViewportPressOwned && in.middleDown &&
                               !(activePaneIdx == 0u && lookThroughCamera && scene.isCameraNavigationOwnedByAnimation(activeCameraEntity))) {
                        activeCam.pan(in.mouseDeltaX, in.mouseDeltaY, static_cast<f32>(ph), panSurfaceDepth);
                        camMovedByDrag = true;
                    } else if (mainViewportPressOwned && in.rightDown && in.dragged &&
                               !(activePaneIdx == 0u && lookThroughCamera && scene.isCameraNavigationOwnedByAnimation(activeCameraEntity))) {
                        // Frame contract: Right-drag = cursor-anchored Zoom!
                        const f64 zoomDelta = static_cast<f64>(in.mouseDeltaX - in.mouseDeltaY) * 0.025;
                        if (std::abs(zoomDelta) > 1e-6) {
                            activeCam.zoomAtCursor(zoomDelta,
                                                   mainRightZoomAnchorPx.x, mainRightZoomAnchorPx.y,
                                                   pw, ph,
                                                   mainRightZoomAnchorValid ? &mainRightZoomAnchor : nullptr,
                                                   false);
                            camMovedByDrag = true;
                        }
                    }
                    bool camMovedByWheel = false;
                    if (std::abs(in.wheelDelta) > 1e-4f && !uiBlocksNow &&
                        !(activePaneIdx == 0u && lookThroughCamera && scene.isCameraNavigationOwnedByAnimation(activeCameraEntity))) {
                        bool wheelFromSurf = false;
                        const Vec3d wheelAnchor = resolveNavAnchor(activePaneIdx, lx, ly, pw, ph, false, wheelFromSurf);
                        activeCam.zoomAtCursor(in.wheelDelta, lx, ly, pw, ph, &wheelAnchor, wheelFromSurf);
                        camMovedByWheel = true;
                    }
                    gizmo.setDpiScale(uiState.osDpiScale);
                    if (activeCam.isOrtho()) {
                        gizmo.recordOrthoQuantStep(activeCam, ph, uiState.osDpiScale);
                    } else if (!gizmo.hasLastOrthoQuantStep()) {
                        gizmo.recordOrthoQuantStep(panes[1].cam, ph, uiState.osDpiScale);
                    }
                    // Camera Look-Through writeback: navigating in Camera View moves the Camera entity smoothly with continuous pivot & 0 Undo!
                    if (lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity)) {
                        if (navHeld && camMovedByDrag) {
                            if (!lookThroughNavActive) {
                                lookThroughNavActive      = true;
                                lookThroughNavBeforeLocal = scene.localTransforms()[scene.toDense(activeCameraEntity)];
                            }
                            syncCameraEntityFromViewport(activeCameraEntity, activeCam, false);
                            scene.markCameraNavigated(activeCameraEntity);
                        } else if (!navHeld && lookThroughNavActive) {
                            syncCameraEntityFromViewport(activeCameraEntity, activeCam, false);
                            scene.markCameraNavigated(activeCameraEntity);
                            lookThroughNavActive = false;
                        }
                        if (camMovedByWheel && !lookThroughNavActive) {
                            syncCameraEntityFromViewport(activeCameraEntity, activeCam, false);
                            scene.markCameraNavigated(activeCameraEntity);
                        }
                    }
                    if (!exePlayerMode && in.rightClicked && !in.dragged && mainViewportPressOwned) {
                        if (splineDrawActive) {
                            if (splineDrawIsDraft && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity)) {
                                scene.destroyEntity(splineDrawEntity);
                                splineSel.clear();
                            }
                            splineDrawActive        = false;
                            splineDrawDraggingH     = false;
                            splineDrawHasPendingOut = false;
                            splineDrawIsDraft       = false;
                            splineDrawEntity        = EntityId::invalid();
                            splineDrawLastVert      = kInvalidU32;
                            statusBanner            = "Finished Spline Draw";
                        } else if (meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive) {
                            cancelPolygonTools();
                            statusBanner = "Polygon tool finished";
                        } else if (softSelectionEnabled && editMode == mesh_edit::EditMode::Vertex) {
                            softSelectionEnabled = false;
                            statusBanner = "Soft Selection OFF";
                        } else {
                            const Vec4f vpR = panes[activePaneIdx].rectPx;
                            if (in.mouseX >= vpR.x && in.mouseX <= vpR.z && in.mouseY >= vpR.y && in.mouseY <= vpR.w) {
                                const CanonicalMesh* activeMeshPtr = nullptr;
                                bool hasMotionKeyHit = false;
                                f64 motionHitFrame = -1e9;
                                EntityId motionHitEnt = EntityId::invalid();
                                const EntityId selM = scene.selectedEntity();
                                if (selM.isValid() && scene.isAlive(selM)) {
                                    const u32 slM = scene.toDense(selM);
                                    const u32 miM = scene.meshIndices()[slM];
                                    if (miM < assets.canonical.size()) activeMeshPtr = &assets.canonical[miM];
                                    if (scene.animation().hasTracks()) {
                                        const f32 hr = 10.0f * uiState.effUiScale;
                                        f32 bestD = hr;
                                        for (EntityId cand : scene.selectedEntities()) {
                                            if (!cand.isValid() || !scene.isAlive(cand)) continue;
                                            std::vector<Vec3d> curvePts, keyPts;
                                            std::vector<f64> keyFrames;
                                            scene.animation().sampleEntityMotionPath(scene, cand, 48u, curvePts, keyPts, &keyFrames);
                                            for (size_t ki = 0; ki < keyPts.size() && ki < keyFrames.size(); ++ki) {
                                                Vec2f px{};
                                                if (activeCam.projectWorldToScreen(keyPts[ki], pw, ph, px, nullptr, false)) {
                                                    const f32 d = std::hypot(px.x - lx, px.y - ly);
                                                    if (d <= bestD) {
                                                        bestD           = d;
                                                        hasMotionKeyHit = true;
                                                        motionHitFrame  = keyFrames[ki];
                                                        motionHitEnt    = cand;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                                editorUi.openViewportContextMenu(in.mouseX, in.mouseY, scene, editMode, &splineSel, activeMeshPtr,
                                                                 hasMotionKeyHit, motionHitFrame, motionHitEnt);
                            }
                        }
                    }
                    // Viewport double-click: Connected island / loop / spline chain selection!
                    // Note: On splines, click #1 places the gizmo directly on top of the clicked vertex, so check spline double-click
                    // regardless of gizmo.hoveredPart() (OP-09.09)!
                    if (!exePlayerMode && in.leftDoubleClicked && !splineDrawActive) {
                        bool handledSplineDbl = false;
                        if (editMode != mesh_edit::EditMode::Object && activeSplineId.isValid()) {
                            if (const auto* sd = scene.splineData(activeSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                auto projFn = [&](Vec3d wp, Vec2f& outPx) { return activeCam.projectWorldToScreen(wp, pw, ph, outPx); };
                                const u8 mask = (editMode == mesh_edit::EditMode::Edge) ? 0x5u : 0x7u;
                                const auto hit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, lx, ly, 12.0f * uiState.effUiScale, mask);
                                if (hit.kind == spline_edit::SplinePickKind::Vertex ||
                                    hit.kind == spline_edit::SplinePickKind::Segment ||
                                    hit.kind == spline_edit::SplinePickKind::Handle) {
                                    const u32 seedV = (hit.kind == spline_edit::SplinePickKind::Vertex)
                                                          ? hit.index
                                                          : (hit.kind == spline_edit::SplinePickKind::Handle
                                                                 ? (hit.handleIsStart ? sd->cage.segments[hit.index].a : sd->cage.segments[hit.index].b)
                                                                 : sd->cage.segments[hit.index].a);
                                    std::vector<u32> q{seedV};
                                    std::unordered_set<u32> visV{seedV};
                                    std::unordered_set<u32> visS;
                                    while (!q.empty()) {
                                        const u32 curV = q.back(); q.pop_back();
                                        for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                                            const auto& seg = sd->cage.segments[si];
                                            if (seg.a == curV || seg.b == curV) {
                                                visS.insert(si);
                                                const u32 nb = (seg.a == curV) ? seg.b : seg.a;
                                                if (visV.insert(nb).second) q.push_back(nb);
                                            }
                                        }
                                    }
                                    if (!in.shiftDown && !in.ctrlDown) splineSel.clear();
                                    if (editMode == mesh_edit::EditMode::Vertex) {
                                        for (u32 v : visV) splineSel.selectVertex(v, !in.ctrlDown, in.ctrlDown);
                                        statusBanner = "Connected spline (" + std::to_string(splineSel.vertices.size()) + " verts)";
                                    } else {
                                        for (u32 si : visS) splineSel.selectSegment(si, !in.ctrlDown, in.ctrlDown);
                                        statusBanner = "Connected spline (" + std::to_string(splineSel.segments.size()) + " segs)";
                                    }
                                    handledSplineDbl = true;
                                }
                            }
                        }
                        if (!handledSplineDbl && hasCompTarget) {
                            // Canonical HTML OP-10.10: double-click in Vertex/Edge/Polygon selects connected island (even over gizmo & in Wireframe!)
                            performMeshSelectIsland(&activeCam, lx, ly, pw, ph, uiState.effUiScale, in.shiftDown);
                        }
                    }
                    if (!exePlayerMode && in.leftClicked && mainViewportPressOwned && gizmo.hoveredPart() == editor::GizmoPart::None) {
                        if (mainPressPickValid) {
                            pk           = mainPressPick;
                            hasPickWorld = mainPressPickHasWorld;
                            pickWorld    = mainPressPickWorld;
                        } else {
                            hasPickWorld = resolvePanePick(activePaneIdx, lx, ly, pw, ph, true, pk, pickWorld, pickSurfDepth);
                        }
                        bool handledSplineClick = false;
                        // Spline Draw is handled directly on leftJustPressed + drag handle pull above.
                        if (splineDrawActive) handledSplineClick = true;

                        // B. Interactive 2-click Spline Line Cut across active spline!
                        if (!handledSplineClick && splineLineCutActive && activeSplineId.isValid()) {
                            if (!splineLineCutHasStart) {
                                splineLineCutStartPx  = {lx, ly};
                                splineLineCutHasStart = true;
                                statusBanner          = "Spline Line Cut: click end point across curve";
                                handledSplineClick    = true;
                            } else if (const auto* sd = scene.splineData(activeSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                const Mat4d invW = Mat4d::inverseAffine(sw);
                                const Aabb3f cageBox = spline_edit::computeCageAabb(sd->cage);
                                const Vec3f cCtr = (cageBox.min.x <= cageBox.max.x) ? cageBox.center() : Vec3f{0.0f, 0.0f, 0.0f};
                                const Vec3d refW = sw.transformPoint(Vec3d{cCtr.x, cCtr.y, cCtr.z});
                                const Vec3f cf = activeCam.forward();
                                const Vec3d planeN{cf.x, cf.y, cf.z};
                                auto unprojOnPlane = [&](Vec2f sp, Vec3d& outLocal) -> bool {
                                    Vec3d rO{}, rD{};
                                    activeCam.screenToWorldRay(sp.x, sp.y, pw, ph, rO, rD);
                                    const f64 den = dot(rD, planeN);
                                    if (std::abs(den) < 1e-8) return false;
                                    outLocal = invW.transformPoint(rO + rD * (dot(refW - rO, planeN) / den));
                                    return true;
                                };
                                Vec3d cutA{}, cutB{};
                                if (isMorphTopologyLocked(activeSplineId)) {
                                    statusBanner = "Morph active: switch to Modelling mode for topology edits";
                                } else if (unprojOnPlane(splineLineCutStartPx, cutA) && unprojOnPlane({lx, ly}, cutB)) {
                                    SplineNodeData next = *sd;
                                    const Vec3d viewDirL = normalize(invW.transformVector(planeN));
                                    bool isPatchSurface = (scene.kinds()[scene.toDense(activeSplineId)] == EntityKind::SplinePatch);
                                    for (EntityId p = scene.parentOf(activeSplineId); !isPatchSurface && p.isValid() && scene.isAlive(p); p = scene.parentOf(p)) {
                                        if (scene.kinds()[scene.toDense(p)] == EntityKind::SplinePatch) isPatchSurface = true;
                                    }
                                    const std::span<const u32> restricted =
                                        (editMode == mesh_edit::EditMode::Edge && !splineSel.segments.empty())
                                            ? std::span<const u32>(splineSel.segments)
                                            : std::span<const u32>{};
                                    const u32 cuts = spline_edit::splineLineCut(next.cage, cutA, cutB, viewDirL, restricted, isPatchSurface);
                                    if (cuts > 0) {
                                        scene.setSplineData(activeSplineId, next, true);
                                        statusBanner = "Spline Line Cut: split " + std::to_string(cuts) + " segment(s)";
                                    } else {
                                        statusBanner = "Spline Line Cut: no intersection";
                                    }
                                }
                                splineLineCutHasStart = false;
                                splineLineCutActive   = false;
                                handledSplineClick    = true;
                            }
                        }

                        // C. SplinePatch Polygon mode: click any triangle on patch surface to select entire source cell!
                        if (!handledSplineClick && activeSplineId.isValid() && editMode == mesh_edit::EditMode::Polygon) {
                            const EntityId patchSurf = resolveSplinePatchSurfaceOwner(activeSplineId);
                            const u32 sSlot = (patchSurf.isValid() && scene.isAlive(patchSurf)) ? scene.toDense(patchSurf) : kInvalidU32;
                            const u32 pmIdx = (sSlot < scene.count()) ? scene.meshIndices()[sSlot] : kInvalidU32;
                            if (pmIdx < assets.canonical.size() && hasPickWorld && pk.entityRaw == patchSurf.raw) {
                                const auto& pcm = assets.canonical[pmIdx];
                                const u32 canonTri = assets.meshlets[pmIdx].resolveCanonicalTriangle(pk.meshletAndTri >> 8u, pk.meshletAndTri & 0xFFu);
                                if (canonTri < pcm.triCellIds.size()) {
                                    const u32 cid = pcm.triCellIds[canonTri];
                                    if (!in.shiftDown && !in.ctrlDown) {
                                        selectedPatchCells.clear();
                                        compSel.clear();
                                    }
                                    auto itC = std::find(selectedPatchCells.begin(), selectedPatchCells.end(), cid);
                                    if (in.ctrlDown && itC != selectedPatchCells.end()) selectedPatchCells.erase(itC);
                                    else if (itC == selectedPatchCells.end()) selectedPatchCells.push_back(cid);
                                    // Mirror cell triangles into compSel.faces for cyan highlight overlay & extrusion normals
                                    compSel.meshIndex = pmIdx;
                                    compSel.faces.clear();
                                    std::unordered_set<u32> cSet(selectedPatchCells.begin(), selectedPatchCells.end());
                                    for (u32 t = 0; t < pcm.triCellIds.size(); ++t) {
                                        if (cSet.contains(pcm.triCellIds[t])) compSel.faces.push_back(t);
                                    }
                                    statusBanner = "SplinePatch cell #" + std::to_string(cid) + " (" + std::to_string(selectedPatchCells.size()) + " selected)";
                                    handledSplineClick = true;
                                }
                            }
                        }

                        if (!handledSplineClick && editMode != mesh_edit::EditMode::Object && activeSplineId.isValid()) {
                            if (const SplineNodeData* sd = scene.splineData(activeSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                auto projFn = [&](Vec3d wp, Vec2f& outPx) {
                                    return activeCam.projectWorldToScreen(wp, pw, ph, outPx);
                                };
                                // Mode-aware pick mask: Vertex = Handle+Vert (+Segment on Ctrl split); Edge = Handle+Segment; Polygon = cells only
                                const u8 spMask = (editMode == mesh_edit::EditMode::Vertex)
                                                      ? (in.ctrlDown ? 0x7u : 0x3u)
                                                      : (editMode == mesh_edit::EditMode::Edge ? 0x5u : 0x0u);
                                const auto hit = (spMask != 0u)
                                    ? spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, lx, ly, 11.0f * uiState.effUiScale, spMask)
                                    : spline_edit::SplinePickHit{};
                                if (hit.kind == spline_edit::SplinePickKind::Handle) {
                                    splineSel.selectHandle({hit.index, hit.handleIsStart});
                                    handledSplineClick = true;
                                } else if (hit.kind == spline_edit::SplinePickKind::Vertex) {
                                    // Canonical HTML: In Vertex mode, Ctrl+click another existing vertex while 1 vertex is selected connects them!
                                    if (editMode == mesh_edit::EditMode::Vertex && in.ctrlDown && !in.shiftDown &&
                                        splineSel.vertices.size() == 1 && splineSel.segments.empty() &&
                                        splineSel.vertices[0] != hit.index && !isMorphTopologyLocked(activeSplineId)) {
                                        const u32 aV = splineSel.vertices[0];
                                        const u32 bV = hit.index;
                                        bool existsSeg = false;
                                        for (const auto& s : sd->cage.segments) {
                                            if ((s.a == aV && s.b == bV) || (s.a == bV && s.b == aV)) { existsSeg = true; break; }
                                        }
                                        if (!existsSeg) {
                                            SplineNodeData next = *sd;
                                            SplineSegment ns{};
                                            ns.a = aV; ns.b = bV;
                                            next.cage.segments.push_back(ns);
                                            next.cage.sourceCells.clear();
                                            scene.setSplineData(activeSplineId, next, true);
                                            splineSel.selectVertex(bV, false, false);
                                            statusBanner = "Connected spline vertices";
                                        } else {
                                            splineSel.selectVertex(hit.index, false, true);
                                        }
                                    } else {
                                        splineSel.selectVertex(hit.index, in.shiftDown, in.ctrlDown);
                                    }
                                    handledSplineClick = true;
                                } else if (hit.kind == spline_edit::SplinePickKind::Segment) {
                                    // Canonical HTML: Ctrl+click curve splits ONLY in Vertex mode (Edge mode Ctrl+click toggles segment selection!)
                                    if (in.ctrlDown && editMode == mesh_edit::EditMode::Vertex) {
                                        if (isMorphTopologyLocked(activeSplineId)) {
                                            statusBanner = "Morph active: switch to Modelling mode for topology edits";
                                        } else {
                                            SplineNodeData next = *sd;
                                            const u32 nv = spline_edit::subdivideSegmentAt(next.cage, hit.index, hit.segmentT);
                                            if (nv != kInvalidU32) {
                                                scene.setSplineData(activeSplineId, next, true);
                                                splineSel.selectVertex(nv, false, false);
                                                statusBanner = "Inserted spline point #" + std::to_string(nv);
                                            }
                                        }
                                    } else {
                                        splineSel.selectSegment(hit.index, in.shiftDown, in.ctrlDown);
                                    }
                                    handledSplineClick = true;
                                } else if (in.ctrlDown && !in.shiftDown && editMode == mesh_edit::EditMode::Vertex) {
                                    // Canonical HTML: Vertex-mode Ctrl+click empty space appends a new vertex connected to lone selected vertex!
                                    if (isMorphTopologyLocked(activeSplineId)) {
                                        statusBanner = "Morph active: switch to Modelling mode for topology edits";
                                        handledSplineClick = true;
                                    } else {
                                        SplineNodeData next = *sd;
                                        const u32 fromV = (splineSel.vertices.size() == 1) ? splineSel.vertices[0] : kInvalidU32;
                                        Vec3d rayO{}, rayD{};
                                        activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                                        const Vec3d refW = (fromV != kInvalidU32 && fromV < next.cage.vertices.size())
                                            ? sw.transformPoint(next.cage.vertices[fromV].pos)
                                            : sw.translationVec();
                                        const Vec3f cf = activeCam.forward();
                                        Vec3d planeN{cf.x, cf.y, cf.z};
                                        if (activeCam.isOrtho()) {
                                            const ViewKind vk = activeCam.viewKind();
                                            planeN = (vk == ViewKind::Top) ? Vec3d{0.0, 1.0, 0.0}
                                                   : (vk == ViewKind::Front ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 0.0, 1.0});
                                        }
                                        const f64 denom = dot(rayD, planeN);
                                        if (std::abs(denom) > 1e-8) {
                                            const Vec3d hitW = rayO + rayD * (dot(refW - rayO, planeN) / denom);
                                            const Vec3d hitL = Mat4d::inverseAffine(sw).transformPoint(hitW);
                                            const u32 nv = spline_edit::appendSplinePoint(next.cage, hitL, fromV, false, false);
                                            scene.setSplineData(activeSplineId, next, true);
                                            splineSel.selectVertex(nv, false, false);
                                            statusBanner = "Appended spline point #" + std::to_string(nv);
                                            handledSplineClick = true;
                                        }
                                    }
                                } else if (!in.shiftDown && !in.ctrlDown) {
                                    // AGENTS.md: plain component miss clears component selection & gizmo WITHOUT deselecting the object!
                                    splineSel.clear();
                                    selectedPatchCells.clear();
                                    compSel.clear();
                                    gizmo.clearHover();
                                    gizmo.clearTempComponentPivot();
                                    handledSplineClick = true;
                                }
                            }
                        }

                        if (!handledSplineClick && hasCompTarget) {
                            const bool checkOcc   = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                            const bool hasSurfHit = (hasPickWorld && pk.entityRaw == compOwner.raw);
                            if (meshLineCutActive || meshBridgeActive) {
                                // Handled on leftJustPressed / drag release above
                            } else if (meshCloseHoleActive) {
                                // OP-10.09: compute candidate rim fresh at click position (independent of hover timing!)
                                const MeshComponentHover eHit = pickMeshComponentScreen(
                                    scene, assets, compOwner, compTopo, mesh_edit::EditMode::Edge, activeCam, pw, ph, uiState.effUiScale,
                                    lx, ly, hasSurfHit, pk, checkOcc);
                                if (eHit.valid && isBoundaryEdgeInTopo(compTopo, eHit.edge)) {
                                    if (isMorphTopologyLocked(compOwner)) {
                                        statusBanner = "Morph active: switch to Modelling mode for topology edits";
                                    } else {
                                        const mesh_edit::ComponentSelection beforeSel = compSel;
                                        CanonicalMesh before = assets.canonical[compMeshIdx];
                                        const u32 added = mesh_edit::closeBoundaryHole(assets.canonical[compMeshIdx], eHit.edge);
                                        if (added > 0) {
                                            meshCloseHoleHoverEdges.clear();
                                            commitMeshMutationWithUndo(compMeshIdx, std::move(before), "Close Hole", beforeSel);
                                            statusBanner = "Closed hole (+" + std::to_string(added) + " tris)";
                                        } else {
                                            statusBanner = "Cannot close hole on this boundary";
                                        }
                                    }
                                }
                            } else if (meshLoopSelectActive) {
                                const MeshComponentHover eHit = pickMeshComponentScreen(
                                    scene, assets, compOwner, compTopo, mesh_edit::EditMode::Edge, activeCam, pw, ph, uiState.effUiScale,
                                    lx, ly, hasSurfHit, pk, checkOcc);
                                if (eHit.valid) {
                                    auto loop = mesh_edit::selectEdgeLoop(assets.canonical[compMeshIdx], compTopo, eHit.edge);
                                    if (!loop.empty()) {
                                        if (editMode == mesh_edit::EditMode::Vertex) {
                                            if (!in.shiftDown) compSel.vertices.clear();
                                            for (const auto& e : loop) {
                                                compSel.selectVertex(e.a, true, false);
                                                compSel.selectVertex(e.b, true, false);
                                            }
                                            statusBanner = "Selected vertex loop (" + std::to_string(compSel.vertices.size()) + " verts)";
                                        } else {
                                            if (!in.shiftDown) compSel.edges.clear();
                                            for (const auto& e : loop) compSel.selectEdge(e, true, false);
                                            statusBanner = "Selected edge loop (" + std::to_string(compSel.edges.size()) + " edges)";
                                        }
                                    }
                                }
                            } else if (editMode == mesh_edit::EditMode::Vertex && in.ctrlDown &&
                                       performCtrlInsertVertex(compOwner, compMeshIdx, activeCam, pw, ph, uiState.effUiScale,
                                                               lx, ly, hasSurfHit, pk, checkOcc, in.shiftDown)) {
                                // Handled (either toggled existing vertex or inserted on edge/face!)
                            } else {
                                const MeshComponentHover compHit = pickMeshComponentScreen(
                                    scene, assets, compOwner, compTopo, editMode, activeCam, pw, ph, uiState.effUiScale,
                                    lx, ly, hasSurfHit, pk, checkOcc);
                                if (compHit.valid) {
                                    if (editMode == mesh_edit::EditMode::Vertex)       compSel.selectVertex(compHit.logicalVert, in.shiftDown, in.ctrlDown);
                                    else if (editMode == mesh_edit::EditMode::Edge)    compSel.selectEdge(compHit.edge, in.shiftDown, in.ctrlDown);
                                    else if (editMode == mesh_edit::EditMode::Polygon) compSel.selectFace(compHit.triIndex, in.shiftDown, in.ctrlDown);
                                } else {
                                    // OP-10.02: clicking a different inactive mesh in component mode switches active mesh!
                                    EntityId otherMesh = EntityId::invalid();
                                    if (!in.shiftDown && !in.ctrlDown) {
                                        if (hasPickWorld && pk.hitValid != 0u && pk.entityRaw != compOwner.raw) {
                                            const EntityId cand = scene.resolvePickedOccurrence(pk.instanceIdx, EntityId{pk.entityRaw});
                                            if (cand.isValid() && scene.isAlive(cand) && cand != compOwner &&
                                                scene.kinds()[scene.toDense(cand)] == EntityKind::Mesh) {
                                                otherMesh = cand;
                                            }
                                        } else if (!checkOcc) {
                                            const EntityId cand = pickEdgeOnOrWireMeshEntity(scene, assets, activeCam, pw, ph, uiState.effUiScale, lx, ly, false);
                                            if (cand.isValid() && scene.isAlive(cand) && cand != compOwner &&
                                                scene.kinds()[scene.toDense(cand)] == EntityKind::Mesh) {
                                                otherMesh = cand;
                                            }
                                        }
                                    }
                                    if (otherMesh.isValid()) {
                                        cmdBus.dispatch("scene.selectMany", {{"entities", std::vector<EntityId>{otherMesh}}, {"mode", std::string("replace")}});
                                        compSel.clear();
                                        selectedPatchCells.clear();
                                        compTopoDirty = true;
                                        gizmo.clearHover();
                                        gizmo.clearTempComponentPivot();
                                        editorUi.scrollToSelected(scene);
                                    } else if (!in.shiftDown && !in.ctrlDown) {
                                        compSel.clear();
                                        selectedPatchCells.clear();
                                        gizmo.clearHover();
                                        gizmo.clearTempComponentPivot();
                                    }
                                }
                            }
                        } else if (!handledSplineClick) {
                            const EntityId rawFrontHit = pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid();
                            ActiveSymmetryOccurrence clickedSymOcc{};
                            const EntityId frontHit = pk.hitValid
                                                          ? scene.resolvePickedOccurrence(pk.instanceIdx, rawFrontHit, &clickedSymOcc)
                                                          : EntityId::invalid();
                            f32 meshDepth = 1e30f;
                            if (pk.hitValid && hasPickWorld) {
                                Vec2f tmpPx{};
                                f32 md = 0.0f;
                                if (activeCam.projectWorldToScreen(pickWorld, pw, ph, tmpPx, &md)) meshDepth = md;
                            }
                            // W3.7: Scene Helpers (Sunlight / PointLight / Camera / Target) are drawn as overlays and reliably pickable!
                            f32 helperDepth = 1e30f;
                            const EntityId helperHit = editor::TransformGizmo::pickSceneHelper(
                                scene, activeCam, pw, ph, uiState.effUiScale, lx, ly,
                                lookThroughCamera ? activeCameraEntity : EntityId::invalid(), &helperDepth);
                            Vec3d spW{};
                            f32 spDepth = 1e30f;
                            EntityId spEntity = EntityId::invalid();
                            const bool hasSpHit = pickVisibleSplineWorldPoint(
                                scene, activeCam, pw, ph, lx, ly, uiState.effUiScale, spW, &spDepth, &spEntity);
                            EntityId resolved = EntityId::invalid();
                            ActiveSymmetryOccurrence resolvedSymOcc{};
                            const u32 spSlot = spEntity.isValid() ? scene.toDense(spEntity) : kInvalidU32;
                            const bool spSelected = spSlot < scene.count() && (scene.flags()[spSlot] & kEntitySelected) != 0u;
                            if (helperHit.isValid()) {
                                resolved       = helperHit;
                                resolvedSymOcc = {};
                            } else if (hasSpHit && spEntity.isValid() &&
                                (!pk.hitValid || spDepth < meshDepth + 1e-3f) &&
                                !(pk.hitValid && spSelected)) {
                                resolved       = spEntity;
                                resolvedSymOcc = {};
                            } else {
                                resolved = stackPicker.resolveClick(
                                    scene, assets.canonical, activeCam, pw, ph, lx, ly, frontHit, clickedSymOcc, &resolvedSymOcc);
                                // W3.8: Edge-on planar mesh (e.g. Disk/Plane in Front/Right ortho) & wireframe fallback!
                                if (!resolved.isValid() && panes[activePaneIdx].shadingMode != render::ShadingMode::Off) {
                                    const bool edgeOnly = isSurfaceSnapShadingMode(panes[activePaneIdx].shadingMode);
                                    resolved = pickEdgeOnOrWireMeshEntity(scene, assets, activeCam, pw, ph, uiState.effUiScale, lx, ly, edgeOnly, &resolvedSymOcc);
                                }
                            }
                            if (resolved.isValid()) {
                                std::string mode = in.shiftDown ? "add" : (in.ctrlDown ? "toggle" : "replace");
                                cmdBus.dispatch("scene.selectMany", {{"entities", std::vector<EntityId>{resolved}}, {"mode", mode}});
                                if (mode == "replace" && resolvedSymOcc.active && resolved == resolvedSymOcc.sourceId) {
                                    scene.setActiveSymmetryOccurrence(resolvedSymOcc);
                                }
                                triggerBoundsFlash();
                                editorUi.scrollToSelected(scene);
                            } else if (!in.shiftDown && !in.ctrlDown) {
                                cmdBus.dispatch("scene.clearSelection");
                                gizmo.clearHover();
                                gizmo.clearTempComponentPivot();
                                stackPicker.reset();
                                for (auto& dwin : detachedWindows) dwin.stackPicker.reset();
                            }
                        }
                    }
                }
            }
        } else if (gizmo.isDragging() && gizmoOwnerWindowId == 0u && !in.leftDown) {
            if (gizmo.isSplineDragging()) {
                gizmo.endSplineDrag(scene, splineSel);
            } else if (gizmo.isComponentDragging()) {
                EntityId ow{}; u32 mi = kInvalidU32;
                if (ensureComponentTopology(ow, mi)) {
                    CanonicalMesh beforeMesh{};
                    mesh_edit::ComponentSelection beforeSel{};
                    u32 weldedVert = kInvalidU32;
                    bool needGpuRebuild = false;
                    if (gizmo.endComponentDrag(assets.canonical[mi], compSel, editMode, beforeMesh,
                                               &weldedVert, &beforeSel, &needGpuRebuild)) {
                        commitMeshMutationWithUndo(mi, std::move(beforeMesh),
                                                   weldedVert != kInvalidU32 ? "Move & Auto-Weld Vertex" : "Edit Components",
                                                   beforeSel);
                    } else if (needGpuRebuild) {
                        assets.rebuildMesh(mi);
                        for (u32 s = 0; s < scene.count(); ++s) {
                            if (scene.meshIndices()[s] == mi) scene.setMeshIndex(scene.entityIds()[s], mi, assets.spheres[mi]);
                        }
                        compTopoDirty  = true;
                        gpuMeshesDirty = true;
                    }
                }
            } else {
                gizmo.endDrag(scene, cmdBus);
            }
        }
        if (!in.leftDown && !in.middleDown && !in.rightDown && !in.touchActive) {
            mainViewportPressOwned = false;
            mainOrbitAnchor.valid  = false;
            mainPressPickValid     = false;
            mainPressPickHasWorld  = false;
        }
        if (lookThroughNavActive && !in.leftDown && !in.middleDown && !in.rightDown && !in.touchPanning) {
            if (lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity)) {
                syncCameraEntityFromViewport(activeCameraEntity, panes[activePaneIdx].cam, false);
            }
            lookThroughNavActive = false;
        }
        } // if (!mainMin)

        // Full independent editor interaction for every detached viewport OS window
        // (3D Gizmo, Helpers, Marquee, Click-Stack, Touch, Orbit/Pan/Right-Zoom, Shading 1..8, DXR!)
        for (auto& dw : detachedWindows) {
            if (!dw.win || dw.win->isMinimized()) continue;
            const auto& din = dw.win->input();
            const u32 dwW = std::max(dw.win->width(), 1u);
            const u32 dwH = std::max(dw.win->height(), 1u);
            const f32 dUiScale = dw.win->dpiScale() * userUiScale;

            if (din.focusLost) {
                if (gizmoOwnerWindowId == dw.windowId) {
                    if (gizmo.isSplineDragging()) {
                        gizmo.cancelSplineDrag(scene, &splineSel);
                        if (splinePartialDragActive) { splinePartialDragActive = false; scene.markCadDirty(); }
                    } else if (gizmo.isComponentDragging()) {
                        EntityId ow{}; u32 mi = kInvalidU32;
                        if (ensureComponentTopology(ow, mi)) {
                            gizmo.cancelComponentDrag(assets.canonical[mi], &compSel);
                            assets.rebuildMesh(mi);
                            gpuMeshesDirty = true;
                            compTopoDirty  = true;
                        }
                    } else if (gizmo.isUvProjectionDragging()) {
                    const Mat4d origP = gizmo.cancelUvProjectionDrag();
                    applyUvProjectionLiveOrUndo(uvProjectionTarget, uvProjDragBeforeHad, origP, uvProjDragBeforeHad, origP, false);
                    gizmoOwnerWindowId = 0u;
                } else if (gizmo.isDragging()) {
                        gizmo.cancelDrag(scene);
                    }
                    gizmoOwnerWindowId = 0u;
                }
                if (meshLineCutDragging && meshLineCutWindowId == dw.windowId) meshLineCutDragging = false;
                if (meshBridgeDragging && meshBridgeWindowId == dw.windowId)   meshBridgeDragging  = false;
                dw.marqueeDragging    = false;
                dw.orbitAnchor.valid  = false;
                gizmo.clearHover();
            }

            u32 hoveredDwPane = dw.activePaneIdx;
            if (dw.quadView) {
                const u32 col = (din.mouseX >= static_cast<f32>(dwW) * 0.5f) ? 1u : 0u;
                const u32 row = (din.mouseY >= static_cast<f32>(dwH) * 0.5f) ? 1u : 0u;
                hoveredDwPane = row * 2u + col;
                if (din.leftJustPressed || din.middleJustPressed || din.rightJustPressed || std::abs(din.wheelDelta) > 1e-4f) {
                    dw.activePaneIdx = hoveredDwPane;
                }
            }
            if (din.focusGained || din.leftJustPressed || din.middleJustPressed || din.rightJustPressed ||
                std::abs(din.wheelDelta) > 1e-4f || din.keyPressed != 0u) {
                activeViewportWindowId = dw.windowId;
                scene.setSavedShadingMode(shadingModeToSavedCode(dw.panes[dw.activePaneIdx].shadingMode));
            }
            ViewportCamera& dCam = dw.panes[dw.activePaneIdx].cam;
            const bool dSnapOcc = isSurfaceSnapShadingMode(dw.panes[dw.activePaneIdx].shadingMode);
            EntityId dCompOwner{}; u32 dCompMeshIdx = kInvalidU32;
            const bool dHasCompTarget = ensureComponentTopology(dCompOwner, dCompMeshIdx);
            const EntityId dActiveSplineId = syncSplineSelOwner();
            const u32 paneW = dw.quadView ? std::max(dwW / 2u, 1u) : dwW;
            const u32 paneH = dw.quadView ? std::max(dwH / 2u, 1u) : dwH;
            const f32 paneOx = dw.quadView ? ((dw.activePaneIdx & 1u) ? static_cast<f32>(paneW) : 0.0f) : 0.0f;
            const f32 paneOy = dw.quadView ? ((dw.activePaneIdx >= 2u) ? static_cast<f32>(paneH) : 0.0f) : 0.0f;
            const f32 dlx = din.mouseX - paneOx;
            const f32 dly = din.mouseY - paneOy;

            auto resolveDetachedNavAnchor = [&](bool allowSync, bool& outFromSurf, render::PickResultCpu* outPkOpt = nullptr) -> Vec3d {
                render::PickResultCpu dPk{};
                bool hasMesh = false;
                Vec3d meshW{};
                f32   meshD = -1.0f;
                auto& dTargets = dw.panes[dw.activePaneIdx].targets;
                if (allowSync && dTargets.visBufValid && dTargets.width > 0 && dTargets.height > 0 && renderer.uploadedInstanceCount() > 0u) {
                    const u32 dcx = static_cast<u32>(std::clamp(dlx, 0.0f, static_cast<f32>(dTargets.width - 1u)));
                    const u32 dcy = static_cast<u32>(std::clamp(dly, 0.0f, static_cast<f32>(dTargets.height - 1u)));
                    if (renderer.pickPixelSync(dTargets, dCam, renderer.uploadedInstanceCount(), dcx, dcy, dPk) && dPk.hitValid != 0u) {
                        meshW   = dCam.positionWorld() + Vec3d{dPk.hitPosCamRel.x, dPk.hitPosCamRel.y, dPk.hitPosCamRel.z};
                        Vec2f tmpPx{};
                        if (!dCam.projectWorldToScreen(meshW, paneW, paneH, tmpPx, &meshD)) meshD = -1.0f;
                        hasMesh = true;
                    }
                }
                if (outPkOpt) *outPkOpt = dPk;
                Vec3d splineW{};
                f32   splineD = 1e30f;
                const bool hasSpline = pickVisibleSplineWorldPoint(scene, dCam, paneW, paneH, dlx, dly, dUiScale, splineW, &splineD);
                const Vec3d* bestHit = nullptr;
                Vec3d chosen{};
                if (hasMesh && hasSpline) {
                    chosen  = (meshD > 0.0f && meshD <= splineD) ? meshW : splineW;
                    bestHit = &chosen;
                } else if (hasMesh) {
                    chosen  = meshW;
                    bestHit = &chosen;
                } else if (hasSpline) {
                    chosen  = splineW;
                    bestHit = &chosen;
                }
                return dCam.resolveNavigationAnchor(dlx, dly, paneW, paneH, bestHit, scene.count() > 0u, &outFromSurf);
            };

            if (din.middleJustPressed) {
                dw.prePanPose      = dCam.capturePose();
                dw.prePanPoseValid = true;
                bool fromSurf = false;
                const Vec3d anchorW = resolveDetachedNavAnchor(true, fromSurf);
                if (fromSurf) dCam.rememberSurfacePoint(anchorW);
                const Vec3f fwd = dCam.forward();
                const f64 projD = dot(anchorW - dCam.positionWorld(), Vec3d{fwd.x, fwd.y, fwd.z});
                dw.panSurfaceDepth = (std::isfinite(projD) && projD > 0.05) ? projD : -1.0;
            }
            if (din.rightJustPressed) {
                bool fromSurf = false;
                const Vec3d anchorW = resolveDetachedNavAnchor(true, fromSurf);
                if (fromSurf) dCam.rememberSurfacePoint(anchorW);
                dw.hasRightZoomAnchor = true;
                dw.rightZoomAnchor    = anchorW;
                dw.rightZoomAnchorPx  = {dlx, dly};
            }

            bool dCaptured = false;
            if (gizmo.isSplineDragging() && gizmoOwnerWindowId == dw.windowId) {
                if (din.leftDown) {
                    gizmo.updateSplineDrag(scene, splineSel, dCam, paneW, paneH, dlx, dly, false, assets.canonical,
                                           din.ctrlDown || din.shiftDown, -1.0f, dSnapOcc);
                    const EntityId spOwn = syncSplineSelOwner();
                    if (spOwn.isValid() && scene.isAlive(spOwn)) {
                        const EntityId patchSurf = resolveSplinePatchSurfaceOwner(spOwn);
                        const SplineNodeData* sdDrag = scene.splineData(spOwn);
                        if (sdDrag && patchSurf.isValid() && scene.isAlive(patchSurf) &&
                            (sdDrag->isSurfacePatch || scene.kinds()[scene.toDense(patchSurf)] == EntityKind::SplinePatch) &&
                            sdDrag->cage.sourceCells.size() > 1 && !splineSel.vertices.empty()) {
                            const u32 slotD = scene.toDense(patchSurf);
                            const u32 miD   = (slotD < scene.count()) ? scene.meshIndices()[slotD] : kInvalidU32;
                            if (miD < assets.canonical.size()) {
                                SplinePatchOptions pOpts{};
                                if (const auto* pp = scene.splinePatchParams(patchSurf)) {
                                    pOpts.mode     = pp->mode;
                                    pOpts.subdiv   = std::clamp(pp->subdiv, 1u, kFastPatchMaxSubdiv);
                                    pOpts.autoLod  = pp->autoLod;
                                    pOpts.lodScale = pp->autoLod ? pp->runtimeLodScale : 1.0f;
                                } else {
                                    pOpts.mode     = sdDrag->patchMode;
                                    pOpts.subdiv   = std::clamp(sdDrag->subdiv, 1u, kFastPatchMaxSubdiv);
                                    pOpts.autoLod  = sdDrag->autoLod;
                                    pOpts.lodScale = sdDrag->autoLod ? sdDrag->runtimeLodScale : 1.0f;
                                }
                                if (evaluateSplinePatchIncidentCells(sdDrag->cage, pOpts, splineSel.vertices, assets.canonical[miD])) {
                                    const u32 rebMi = miD;
                                    updateDeformedMeshesFast({&rebMi, 1});
                                    splinePartialDragActive = true;
                                }
                            }
                        }
                        const EntityId mOwn = scene.resolveMorphOwner(spOwn);
                        if (auto* mt = mOwn.isValid() ? scene.morphTag(mOwn) : nullptr;
                            mt && mt->enabled && mt->isSplineDomain && mt->mode == MorphMode::Solve && !mt->poses.empty()) {
                            if (!morphSolveDragActive) {
                                morphSolveDragActive = true;
                                morphSolveDragOwner  = mOwn;
                                morphSolveDragBefore = *mt;
                            }
                            if (const auto* sd = scene.splineData(spOwn)) {
                                std::vector<u32> tgtVerts = splineSel.affectedVertices(sd->cage);
                                if (splineSel.activeHandle.isValid() && splineSel.activeHandle.segIdx < sd->cage.segments.size()) {
                                    const auto& s = sd->cage.segments[splineSel.activeHandle.segIdx];
                                    tgtVerts.push_back(splineSel.activeHandle.isStart ? s.a : s.b);
                                }
                                std::sort(tgtVerts.begin(), tgtVerts.end());
                                tgtVerts.erase(std::unique(tgtVerts.begin(), tgtVerts.end()), tgtVerts.end());
                                std::vector<std::pair<u32, Vec3f>> tgts;
                                for (u32 vi : tgtVerts) {
                                    if (vi < sd->cage.vertices.size()) {
                                        const Vec3d& p = sd->cage.vertices[vi].pos;
                                        tgts.push_back({vi, {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)}});
                                    }
                                }
                                if (!tgts.empty() && mt->solveWeightsFromTargets(tgts)) {
                                    SplineNodeData solved = *sd;
                                    if (mt->evaluateSpline(solved.cage)) {
                                        scene.setSplineData(spOwn, solved, false);
                                    }
                                }
                            }
                        }
                    }
                } else {
                    const EntityId spOwn = syncSplineSelOwner();
                    const u32 undoBefore = scene.undoDepth();
                    spline_edit::SplineSelection beforeSpSel = splineSel;
                    u32 weldedV = kInvalidU32;
                    const bool committedSp = gizmo.endSplineDrag(scene, splineSel, &weldedV, &beforeSpSel);
                    if (committedSp && weldedV != kInvalidU32) {
                        statusBanner = "Auto-welded spline vertex #" + std::to_string(weldedV);
                    }
                    if (committedSp && spOwn.isValid() && scene.isAlive(spOwn)) {
                        const Guid128 spGuid = scene.guids()[scene.toDense(spOwn)];
                        const spline_edit::SplineSelection afterSpSel = splineSel;
                        const mesh_edit::EditMode savedMode = editMode;
                        HistoryEntry extraHe{}; extraHe.label = "Edit Spline";
                        HistoryCustomOp selOp{}; selOp.approxBytes = 256u;
                        selOp.undoFn = [&scene, &splineSel, &splineSelOwner, &editMode, spGuid, beforeSpSel, savedMode]() {
                            if (EntityId e = scene.findByGuid(spGuid); e.isValid() && scene.isAlive(e)) {
                                splineSelOwner = e; splineSel = beforeSpSel;
                                if (savedMode != mesh_edit::EditMode::Object) editMode = savedMode;
                            }
                        };
                        selOp.redoFn = [&scene, &splineSel, &splineSelOwner, spGuid, afterSpSel]() {
                            if (EntityId e = scene.findByGuid(spGuid); e.isValid() && scene.isAlive(e)) {
                                splineSelOwner = e; splineSel = afterSpSel;
                            }
                        };
                        extraHe.ops.push_back(std::move(selOp));
                        if (morphSolveDragActive && morphSolveDragOwner.isValid() && scene.isAlive(morphSolveDragOwner)) {
                            if (const auto* afterMt = scene.morphTag(morphSolveDragOwner)) {
                                const Guid128 mGuid = scene.guids()[scene.toDense(morphSolveDragOwner)];
                                const MorphTag beforeM = morphSolveDragBefore;
                                const MorphTag afterM  = *afterMt;
                                HistoryCustomOp mOp{}; mOp.approxBytes = 1024u;
                                mOp.undoFn = [&scene, mGuid, beforeM]() { if (EntityId e = scene.findByGuid(mGuid); e.isValid()) if (auto* m = scene.morphTag(e)) { *m = beforeM; scene.markCadDirty(); } };
                                mOp.redoFn = [&scene, mGuid, afterM]()  { if (EntityId e = scene.findByGuid(mGuid); e.isValid()) if (auto* m = scene.morphTag(e)) { *m = afterM;  scene.markCadDirty(); } };
                                extraHe.ops.push_back(std::move(mOp));
                            }
                        }
                        scene.commitHistory(std::move(extraHe));
                        scene.coalesceUndoEntriesSince(undoBefore, morphSolveDragActive ? "Morph Solve" : "Edit Spline");
                    }
                    morphSolveDragActive = false;
                    morphSolveDragOwner  = EntityId::invalid();
                    if (splinePartialDragActive) {
                        splinePartialDragActive = false;
                        if (spOwn.isValid() && scene.isAlive(spOwn)) {
                            if (const auto* sdFin = scene.splineData(spOwn)) {
                                scene.setSplineData(spOwn, *sdFin, false);
                            }
                        }
                    }
                    gizmoOwnerWindowId = 0u;
                }
                dCaptured = true;
            } else if (gizmo.isComponentDragging() && gizmoOwnerWindowId == dw.windowId) {
                if (dHasCompTarget) {
                    if (din.leftDown) {
                        if (gizmo.updateComponentDrag(scene, assets.canonical[dCompMeshIdx], compTopo, dCam, paneW, paneH, dlx, dly, false, assets.canonical, -1.0f, dSnapOcc)) {
                            const EntityId mOwn = scene.resolveMorphOwner(dCompOwner);
                            if (auto* mt = mOwn.isValid() ? scene.morphTag(mOwn) : nullptr;
                                mt && mt->enabled && !mt->isSplineDomain && mt->mode == MorphMode::Solve && !mt->poses.empty()) {
                                if (!morphSolveDragActive) {
                                    morphSolveDragActive = true;
                                    morphSolveDragOwner  = mOwn;
                                    morphSolveDragBefore = *mt;
                                }
                                std::vector<std::pair<u32, Vec3f>> tgts;
                                const auto aff = compSel.affectedLogicalVertices(assets.canonical[dCompMeshIdx], compTopo, editMode);
                                for (u32 lv : aff) {
                                    if (lv < compTopo.logicalToAliases.size()) {
                                        for (u32 vi : compTopo.logicalToAliases[lv]) {
                                            if (vi < assets.canonical[dCompMeshIdx].positions.size()) {
                                                tgts.push_back({vi, assets.canonical[dCompMeshIdx].positions[vi]});
                                            }
                                        }
                                    }
                                }
                                if (!tgts.empty() && mt->solveWeightsFromTargets(tgts)) {
                                    mt->evaluatePolygon(assets.canonical[dCompMeshIdx]);
                                    assets.canonical[dCompMeshIdx].computeCreaseNormals();
                                    assets.canonical[dCompMeshIdx].recomputeBounds();
                                }
                            }
                            const u32 rebMi = dCompMeshIdx;
                            updateDeformedMeshesFast({&rebMi, 1});
                            compTopoDirty = true;
                        }
                    } else {
                        CanonicalMesh beforeMesh{};
                        mesh_edit::ComponentSelection beforeSel{};
                        u32 weldedVert = kInvalidU32;
                        bool needGpuRebuild = false;
                        std::optional<std::pair<EntityId, MorphTag>> beforeMorphOpt;
                        if (morphSolveDragActive && morphSolveDragOwner.isValid()) {
                            beforeMorphOpt = std::make_pair(morphSolveDragOwner, morphSolveDragBefore);
                        }
                        if (gizmo.endComponentDrag(assets.canonical[dCompMeshIdx], compSel, editMode, beforeMesh,
                                                   &weldedVert, &beforeSel, &needGpuRebuild)) {
                            commitMeshMutationWithUndo(dCompMeshIdx, std::move(beforeMesh),
                                                       morphSolveDragActive ? "Morph Solve"
                                                       : (weldedVert != kInvalidU32 ? "Move & Auto-Weld Vertex" : "Edit Components"),
                                                       beforeSel, beforeMorphOpt);
                            if (weldedVert != kInvalidU32) statusBanner = "Auto-welded vertex #" + std::to_string(weldedVert);
                        } else if (needGpuRebuild) {
                            assets.rebuildMesh(dCompMeshIdx);
                            for (u32 s = 0; s < scene.count(); ++s) {
                                if (scene.meshIndices()[s] == dCompMeshIdx) {
                                    scene.setMeshIndex(scene.entityIds()[s], dCompMeshIdx, assets.spheres[dCompMeshIdx]);
                                }
                            }
                            compTopoDirty  = true;
                            gpuMeshesDirty = true;
                        }
                        morphSolveDragActive = false;
                        morphSolveDragOwner  = EntityId::invalid();
                        gizmoOwnerWindowId = 0u;
                    }
                } else {
                    gizmo.clearHover();
                    gizmoOwnerWindowId = 0u;
                }
                dCaptured = true;
            } else if (meshLineCutDragging && meshLineCutWindowId == dw.windowId) {
                if (!din.leftDown) {
                    meshLineCutDragging = false;
                    if (dHasCompTarget && meshLineCutActive) {
                        const u32 cPane = std::min<u32>(meshLineCutPaneIdx, 3u);
                        const f32 cOx = dw.quadView ? ((cPane & 1u) ? static_cast<f32>(paneW) : 0.0f) : 0.0f;
                        const f32 cOy = dw.quadView ? ((cPane >= 2u) ? static_cast<f32>(paneH) : 0.0f) : 0.0f;
                        const f32 clx = din.mouseX - cOx;
                        const f32 cly = din.mouseY - cOy;
                        const bool cOcc = isSurfaceSnapShadingMode(dw.panes[cPane].shadingMode);
                        render::PickResultCpu endPk{};
                        bool wf = false;
                        if (cPane == dw.activePaneIdx) (void)resolveDetachedNavAnchor(true, wf, &endPk);
                        const bool endSurf = (endPk.hitValid != 0u && endPk.entityRaw == dCompOwner.raw);
                        const MeshLineCutPoint endPt = sampleLineCutPoint(
                            dCompOwner, dCompMeshIdx, dw.panes[cPane].cam, paneW, paneH, dUiScale, clx, cly, endSurf, endPk, cOcc, dw.windowId, cPane);
                        const f32 dragDistPx = std::hypot(endPt.screenPx.x - meshLineCutDragStart.screenPx.x,
                                                          endPt.screenPx.y - meshLineCutDragStart.screenPx.y);
                        if (dragDistPx > 3.5f) {
                            executeMeshLineCutSegment(dCompOwner, dCompMeshIdx, dw.panes[cPane].cam, paneW, paneH, meshLineCutDragStart, endPt);
                            meshLineCutPts.clear();
                        } else {
                            if (!meshLineCutPts.empty() &&
                                (meshLineCutPts.back().windowId != dw.windowId || meshLineCutPts.back().paneIdx != cPane)) {
                                meshLineCutPts.clear();
                            }
                            meshLineCutPts.push_back(meshLineCutDragStart);
                            if (meshLineCutPts.size() >= 2u) {
                                executeMeshLineCutSegment(dCompOwner, dCompMeshIdx, dw.panes[cPane].cam, paneW, paneH,
                                                          meshLineCutPts[meshLineCutPts.size() - 2u], meshLineCutPts.back());
                            }
                        }
                    }
                }
                dCaptured = true;
            } else if (meshBridgeDragging && meshBridgeWindowId == dw.windowId) {
                const render::PickResultCpu emptyPk{};
                if (dHasCompTarget) {
                    updatePolygonToolHover(dCompOwner, dCompMeshIdx, dCam, paneW, paneH, dUiScale, dlx, dly, false, emptyPk, dSnapOcc);
                }
                if (!din.leftDown) {
                    meshBridgeDragging = false;
                    if (dHasCompTarget && meshBridgeActive) {
                        const MeshComponentHover endE = pickMeshComponentScreen(
                            scene, assets, dCompOwner, compTopo, mesh_edit::EditMode::Edge, dCam, paneW, paneH, dUiScale,
                            dlx, dly, false, emptyPk, dSnapOcc);
                        const f32 dragD = std::hypot(din.mouseX - dw.leftPressPx.x, din.mouseY - dw.leftPressPx.y);
                        if (dragD > 4.0f && meshBridgeHasEdgeA && endE.valid &&
                            isBoundaryEdgeInTopo(compTopo, endE.edge) && !(endE.edge == meshBridgeEdgeA)) {
                            const mesh_edit::ComponentSelection beforeSel = compSel;
                            CanonicalMesh before = assets.canonical[dCompMeshIdx];
                            const u32 added = mesh_edit::bridgeEdges(assets.canonical[dCompMeshIdx], meshBridgeEdgeA, endE.edge);
                            if (added > 0) {
                                meshBridgeHasEdgeA = false;
                                meshBridgeHoverEdges.clear();
                                commitMeshMutationWithUndo(dCompMeshIdx, std::move(before), "Bridge Edges", beforeSel);
                                statusBanner = "Bridged 2 edges (+" + std::to_string(added) + " tris)";
                            }
                        }
                    }
                }
                dCaptured = true;
            } else if (gizmo.isDragging() && gizmoOwnerWindowId == dw.windowId) {
                if (din.leftDown) {
                    gizmo.updateDrag(scene, dCam, paneW, paneH, dlx, dly, false, assets.canonical, -1.0f, dSnapOcc);
                } else {
                    gizmo.endDrag(scene, cmdBus);
                    gizmoOwnerWindowId = 0u;
                }
                dCaptured = true;
            } else if (dw.marqueeDragging) {
                dw.marqueeRectPx.z = din.mouseX;
                dw.marqueeRectPx.w = din.mouseY;
                if (!din.leftDown) {
                    dw.marqueeDragging = false;
                    const f32 rx0 = std::min(dw.marqueeRectPx.x, dw.marqueeRectPx.z) - paneOx;
                    const f32 ry0 = std::min(dw.marqueeRectPx.y, dw.marqueeRectPx.w) - paneOy;
                    const f32 rx1 = std::max(dw.marqueeRectPx.x, dw.marqueeRectPx.z) - paneOx;
                    const f32 ry1 = std::max(dw.marqueeRectPx.y, dw.marqueeRectPx.w) - paneOy;
                    if (rx1 > rx0 + 3.0f && ry1 > ry0 + 3.0f) {
                        auto inRect = [&](Vec2f p) { return p.x >= rx0 && p.x <= rx1 && p.y >= ry0 && p.y <= ry1; };
                        if (dActiveSplineId.isValid() && editMode != mesh_edit::EditMode::Object) {
                            if (const auto* sd = scene.splineData(dActiveSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(dActiveSplineId)];
                                if (!dw.marqueeAddLatched && !dw.marqueeToggleLatched) splineSel.clear();
                                if (editMode == mesh_edit::EditMode::Vertex) {
                                    for (u32 vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                                        Vec2f px{};
                                        if (dCam.projectWorldToScreen(sw.transformPoint(sd->cage.vertices[vi].pos), paneW, paneH, px) && inRect(px)) {
                                            splineSel.selectVertex(vi, true, dw.marqueeToggleLatched);
                                        }
                                    }
                                } else if (editMode == mesh_edit::EditMode::Edge) {
                                    for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                                        const auto& s = sd->cage.segments[si];
                                        if (s.a >= sd->cage.vertices.size() || s.b >= sd->cage.vertices.size()) continue;
                                        const Vec3d mid = spline_edit::evalCubic(sd->cage.vertices[s.a].pos, s.ha, s.hb, sd->cage.vertices[s.b].pos, 0.5);
                                        Vec2f px{};
                                        if (dCam.projectWorldToScreen(sw.transformPoint(mid), paneW, paneH, px) && inRect(px)) {
                                            splineSel.selectSegment(si, true, dw.marqueeToggleLatched);
                                        }
                                    }
                                }
                            }
                        } else if (dHasCompTarget) {
                            const CanonicalMesh& cm = assets.canonical[dCompMeshIdx];
                            const Mat4d& ow = scene.worldTransforms()[scene.toDense(dCompOwner)];
                            const Mat4d invOw = Mat4d::inverseAffine(ow);
                            if (!dw.marqueeAddLatched && !dw.marqueeToggleLatched) compSel.clear();
                            if (editMode == mesh_edit::EditMode::Vertex) {
                                for (u32 v = 0; v < compTopo.logicalPositions.size(); ++v) {
                                    const Vec3f& lp = compTopo.logicalPositions[v];
                                    Vec2f px{};
                                    if (dCam.projectWorldToScreen(ow.transformPoint({lp.x, lp.y, lp.z}), paneW, paneH, px) && inRect(px)) {
                                        if (dSnapOcc && isLocalPointOccludedByOwnMesh(cm, ow, invOw, dCam, {lp.x, lp.y, lp.z}, v, kInvalidU32, &compTopo)) continue;
                                        compSel.selectVertex(v, true, dw.marqueeToggleLatched);
                                    }
                                }
                            } else if (editMode == mesh_edit::EditMode::Edge) {
                                for (const auto& e : compTopo.uniqueEdges) {
                                    const Vec3f& pa = compTopo.logicalPositions[e.a];
                                    const Vec3f& pb = compTopo.logicalPositions[e.b];
                                    Vec2f p0{}, p1{};
                                    if (dCam.projectWorldToScreen(ow.transformPoint({pa.x, pa.y, pa.z}), paneW, paneH, p0) &&
                                        dCam.projectWorldToScreen(ow.transformPoint({pb.x, pb.y, pb.z}), paneW, paneH, p1) &&
                                        inRect(p0) && inRect(p1)) {
                                        const Vec3d mid{(pa.x + pb.x) * 0.5, (pa.y + pb.y) * 0.5, (pa.z + pb.z) * 0.5};
                                        if (dSnapOcc && isLocalPointOccludedByOwnMesh(cm, ow, invOw, dCam, mid, e.a, e.b, &compTopo)) continue;
                                        compSel.selectEdge(e, true, dw.marqueeToggleLatched);
                                    }
                                }
                            } else if (editMode == mesh_edit::EditMode::Polygon) {
                                const u32 tc = static_cast<u32>(cm.indices.size() / 3);
                                for (u32 ti = 0; ti < tc; ++ti) {
                                    const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                                    const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                                    const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                                    Vec2f p0{}, p1{}, p2{};
                                    if (dCam.projectWorldToScreen(ow.transformPoint({a.x, a.y, a.z}), paneW, paneH, p0) &&
                                        dCam.projectWorldToScreen(ow.transformPoint({b.x, b.y, b.z}), paneW, paneH, p1) &&
                                        dCam.projectWorldToScreen(ow.transformPoint({c.x, c.y, c.z}), paneW, paneH, p2) &&
                                        inRect(p0) && inRect(p1) && inRect(p2)) {
                                        const Vec3d cen{(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0, (a.z + b.z + c.z) / 3.0};
                                        if (dSnapOcc && isLocalPointOccludedByOwnMesh(cm, ow, invOw, dCam, cen, kInvalidU32, kInvalidU32, nullptr)) continue;
                                        compSel.selectFace(ti, true, dw.marqueeToggleLatched);
                                    }
                                }
                            }
                        } else {
                            std::vector<EntityId> selIds;
                            const auto& ids = scene.entityIds();
                            const auto& ws  = scene.worldTransforms();
                            const auto& sps = scene.localSpheres();
                            for (u32 i = 0; i < scene.count(); ++i) {
                                if (!scene.isSlotVisibleEffective(i)) continue;
                                Vec2f px{};
                                if (dCam.projectWorldToScreen(ws[i].transformPoint({sps[i].x, sps[i].y, sps[i].z}), paneW, paneH, px) && inRect(px)) {
                                    selIds.push_back(ids[i]);
                                }
                            }
                            collectMarqueeVisibleSplines(scene, dCam, paneW, paneH, rx0, ry0, rx1, ry1, selIds);
                            std::string mode = dw.marqueeAddLatched ? "add" : (dw.marqueeToggleLatched ? "toggle" : "replace");
                            cmdBus.dispatch("scene.selectMany", {{"entities", std::move(selIds)}, {"mode", mode}});
                            editorUi.scrollToSelected(scene);
                        }
                    }
                }
                dCaptured = true;
            } else if (din.leftJustPressed && !din.rightDown) {
                dw.leftPressPx = {din.mouseX, din.mouseY};
                const bool dPolyToolActive = meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive;
                if (meshLineCutActive && dHasCompTarget) {
                    render::PickResultCpu startPk{};
                    bool wf = false;
                    (void)resolveDetachedNavAnchor(true, wf, &startPk);
                    const bool startSurf = (startPk.hitValid != 0u && startPk.entityRaw == dCompOwner.raw);
                    meshLineCutDragStart = sampleLineCutPoint(
                        dCompOwner, dCompMeshIdx, dCam, paneW, paneH, dUiScale, dlx, dly, startSurf, startPk, dSnapOcc, dw.windowId, dw.activePaneIdx);
                    meshLineCutDragging = true;
                    meshLineCutWindowId = dw.windowId;
                    meshLineCutPaneIdx  = dw.activePaneIdx;
                    dCaptured = true;
                } else if (meshBridgeActive && dHasCompTarget) {
                    render::PickResultCpu bPk{};
                    bool wf = false;
                    (void)resolveDetachedNavAnchor(true, wf, &bPk);
                    const bool bSurf = (bPk.hitValid != 0u && bPk.entityRaw == dCompOwner.raw);
                    const MeshComponentHover bHit = pickMeshComponentScreen(
                        scene, assets, dCompOwner, compTopo, mesh_edit::EditMode::Edge, dCam, paneW, paneH, dUiScale,
                        dlx, dly, bSurf, bPk, dSnapOcc);
                    if (bHit.valid && isBoundaryEdgeInTopo(compTopo, bHit.edge)) {
                        if (!meshBridgeHasEdgeA) {
                            meshBridgeEdgeA    = bHit.edge;
                            meshBridgeHasEdgeA = true;
                            compSel.selectEdge(bHit.edge, false, false);
                            meshBridgeDragging = true;
                            meshBridgeWindowId = dw.windowId;
                            dCaptured = true;
                        } else if (!(bHit.edge == meshBridgeEdgeA)) {
                            const mesh_edit::ComponentSelection beforeSel = compSel;
                            CanonicalMesh before = assets.canonical[dCompMeshIdx];
                            const u32 added = mesh_edit::bridgeEdges(assets.canonical[dCompMeshIdx], meshBridgeEdgeA, bHit.edge);
                            if (added > 0) {
                                meshBridgeHasEdgeA = false;
                                meshBridgeHoverEdges.clear();
                                commitMeshMutationWithUndo(dCompMeshIdx, std::move(before), "Bridge Edges", beforeSel);
                                statusBanner = "Bridged 2 edges (+" + std::to_string(added) + " tris)";
                            }
                            dCaptured = true;
                        } else {
                            dCaptured = true;
                        }
                    } else if (bHit.valid) {
                        dCaptured = true;
                    }
                } else if (meshCloseHoleActive || meshLoopSelectActive) {
                    // Handled on leftClicked below; dragging still orbits camera
                    bool fromSurf = false;
                    const Vec3d anchorW = resolveDetachedNavAnchor(true, fromSurf);
                    if (!dCam.isOrtho()) {
                        dw.orbitAnchor  = dCam.beginOrbitDrag(anchorW, fromSurf);
                        dw.orbitAccumDx = 0.0;
                        dw.orbitAccumDy = 0.0;
                    }
                } else if (din.altDown) {
                    dw.marqueeDragging      = true;
                    dw.marqueeAddLatched    = din.shiftDown;
                    dw.marqueeToggleLatched = din.ctrlDown;
                    dw.marqueeRectPx        = {din.mouseX, din.mouseY, din.mouseX, din.mouseY};
                    dCaptured = true;
                } else if (editMode != mesh_edit::EditMode::Object && dActiveSplineId.isValid() && !splineSel.empty() &&
                           gizmo.beginSplineDragEx(scene, dActiveSplineId, splineSel, dCam, paneW, paneH, dUiScale, dlx, dly,
                                                   din.ctrlDown, din.shiftDown)) {
                    gizmoOwnerWindowId = dw.windowId;
                    dCaptured = true;
                } else if (dHasCompTarget && !dPolyToolActive &&
                           gizmo.beginComponentDragEx(scene, dCompOwner, assets.canonical[dCompMeshIdx], compTopo, compSel, editMode,
                                                      dCam, paneW, paneH, dUiScale, dlx, dly,
                                                      softSelectionEnabled, softSelectionRadius, din.ctrlDown, din.shiftDown)) {
                    gizmoOwnerWindowId = dw.windowId;
                    assets.rebuildMesh(dCompMeshIdx);
                    gpuMeshesDirty = true;
                    dCaptured = true;
                } else if (!dHasCompTarget &&
                           gizmo.beginDrag(scene, dCam, paneW, paneH, dUiScale, dlx, dly, din.ctrlDown, assets.canonical)) {
                    gizmoOwnerWindowId = dw.windowId;
                    dCaptured = true;
                } else {
                    bool fromSurf = false;
                    const Vec3d anchorW = resolveDetachedNavAnchor(true, fromSurf);
                    if (!dCam.isOrtho()) {
                        dw.orbitAnchor  = dCam.beginOrbitDrag(anchorW, fromSurf);
                        dw.orbitAccumDx = 0.0;
                        dw.orbitAccumDy = 0.0;
                    } else if (fromSurf) {
                        dCam.rememberSurfacePoint(anchorW);
                    }
                }
            } else if (!din.leftDown && !din.middleDown && !din.rightDown && !gizmo.isDragging()) {
                if (din.mouseInside) {
                    const bool dPolyToolHidesGizmo = meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive;
                    const u32 hDwP = dw.quadView ? hoveredDwPane : dw.activePaneIdx;
                    const f32 hOx = dw.quadView ? ((hDwP & 1u) ? static_cast<f32>(paneW) : 0.0f) : 0.0f;
                    const f32 hOy = dw.quadView ? ((hDwP >= 2u) ? static_cast<f32>(paneH) : 0.0f) : 0.0f;
                    const f32 hLx = din.mouseX - hOx;
                    const f32 hLy = din.mouseY - hOy;
                    const ViewportCamera& hCam = dw.panes[hDwP].cam;
                    if (dPolyToolHidesGizmo) {
                        gizmo.clearHover();
                    } else if (editMode != mesh_edit::EditMode::Object && dActiveSplineId.isValid() && !splineSel.empty()) {
                        const SplineNodeData* sd = scene.splineData(dActiveSplineId);
                        Vec3d spPivot{};
                        bool allowRS = false;
                        if (sd && spline_edit::computeSplineSelectionFrame(sd->cage, splineSel,
                                                                           scene.worldTransforms()[scene.toDense(dActiveSplineId)],
                                                                           spPivot, allowRS)) {
                            Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                              ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(dActiveSplineId)])
                                              : Mat4d::identity();
                            if (gizmo.hasTempCompPivot()) {
                                spPivot = gizmo.tempCompPivotWorld();
                                if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                                    basis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                                }
                            }
                            gizmo.hitTestFrame(spPivot, basis, allowRS && !gizmo.pivotEdit(), allowRS || gizmo.pivotEdit(),
                                               hCam, paneW, paneH, dUiScale, hLx, hLy);
                        } else {
                            gizmo.clearHover();
                        }
                    } else if (dHasCompTarget) {
                        Vec3d compPivot{};
                        if (mesh_edit::computeComponentFrame(assets.canonical[dCompMeshIdx], compTopo, compSel, editMode,
                                                             scene.worldTransforms()[scene.toDense(dCompOwner)], compPivot)) {
                            const bool loneVert = (editMode == mesh_edit::EditMode::Vertex && compSel.vertices.size() == 1);
                            Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                              ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(dCompOwner)])
                                              : Mat4d::identity();
                            if (gizmo.hasTempCompPivot()) {
                                compPivot = gizmo.tempCompPivotWorld();
                                if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                                    basis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                                }
                            }
                            gizmo.hitTestFrame(compPivot, basis, !loneVert && !gizmo.pivotEdit(), !loneVert || gizmo.pivotEdit(),
                                               hCam, paneW, paneH, dUiScale, hLx, hLy);
                        } else {
                            gizmo.clearHover();
                        }
                    } else {
                        gizmo.hitTest(scene, hCam, paneW, paneH, dUiScale, hLx, hLy);
                    }
                    dw.compHover.clear();
                    dw.splineHover.clear();
                    if (gizmo.hoveredPart() == editor::GizmoPart::None && editMode != mesh_edit::EditMode::Object) {
                        if (dw.panes[hDwP].shadingMode != render::ShadingMode::Off) {
                            if (dActiveSplineId.isValid()) {
                                if (const SplineNodeData* sd = scene.splineData(dActiveSplineId)) {
                                    const Mat4d& sw = scene.worldTransforms()[scene.toDense(dActiveSplineId)];
                                    auto projFn = [&](Vec3d wp, Vec2f& outPx) { return hCam.projectWorldToScreen(wp, paneW, paneH, outPx); };
                                    const auto hit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, hLx, hLy, 11.0f * dUiScale);
                                    if (hit.kind != spline_edit::SplinePickKind::None) {
                                        dw.splineHover.valid         = true;
                                        dw.splineHover.owner         = dActiveSplineId;
                                        dw.splineHover.kind          = hit.kind;
                                        dw.splineHover.index         = hit.index;
                                        dw.splineHover.handleIsStart = hit.handleIsStart;
                                    }
                                }
                            } else if (dHasCompTarget) {
                                const render::PickResultCpu emptyPk{};
                                const bool hOcc = isSurfaceSnapShadingMode(dw.panes[hDwP].shadingMode);
                                if (meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive) {
                                    updatePolygonToolHover(dCompOwner, dCompMeshIdx, hCam, paneW, paneH, dUiScale,
                                                           hLx, hLy, false, emptyPk, hOcc);
                                } else {
                                    dw.compHover = pickMeshComponentScreen(
                                        scene, assets, dCompOwner, compTopo, editMode, hCam, paneW, paneH, dUiScale,
                                        hLx, hLy, false, emptyPk, hOcc);
                                }
                            }
                        }
                    }
                } else if (gizmoOwnerWindowId == dw.windowId) {
                    gizmo.clearHover();
                    dw.compHover.clear();
                    dw.splineHover.clear();
                } else {
                    dw.compHover.clear();
                    dw.splineHover.clear();
                }
            }

            if (!dCaptured) {
                const bool dLookAround = din.leftDown && din.rightDown;
                if (dw.lookAroundActive && !dLookAround) {
                    dw.lookAroundActive = false;
                    if (din.leftDown && !dCam.isOrtho()) {
                        bool fromSurf = false;
                        const Vec3d anchorW = resolveDetachedNavAnchor(false, fromSurf);
                        dw.orbitAnchor  = dCam.beginOrbitDrag(anchorW, fromSurf);
                        dw.orbitAccumDx = 0.0;
                        dw.orbitAccumDy = 0.0;
                    } else if (din.rightDown) {
                        bool fromSurf = false;
                        dw.rightZoomAnchorPx  = {dlx, dly};
                        dw.rightZoomAnchor    = resolveDetachedNavAnchor(false, fromSurf);
                        dw.hasRightZoomAnchor = true;
                    }
                }
                if (din.middleClicked) {
                    if (dw.prePanPoseValid) { dCam.restorePose(dw.prePanPose); dw.prePanPoseValid = false; }
                    dw.quadView = !dw.quadView;
                } else if (dLookAround) {
                    dw.lookAroundActive = true;
                    if (!dCam.isOrtho() && (std::abs(din.mouseDeltaX) > 1e-4f || std::abs(din.mouseDeltaY) > 1e-4f)) {
                        dCam.lookAround(static_cast<f64>(din.mouseDeltaX) * 0.006,
                                        static_cast<f64>(din.mouseDeltaY) * 0.006);
                    }
                } else if (din.touchPanning) {
                    if (std::abs(din.touchPanDeltaX) > 1e-4f || std::abs(din.touchPanDeltaY) > 1e-4f) {
                        dCam.pan(din.touchPanDeltaX, din.touchPanDeltaY, static_cast<f32>(paneH), dw.panSurfaceDepth);
                    }
                } else if (din.leftDown && din.dragged) {
                    if (dCam.isOrtho()) {
                        bool startedDetCompViewDrag = false;
                        if (editMode != mesh_edit::EditMode::Object) {
                            const f32 dplx = dw.leftPressPx.x - paneOx;
                            const f32 dply = dw.leftPressPx.y - paneOy;
                            if (dActiveSplineId.isValid() && !splineSel.empty()) {
                                if (const auto* sd = scene.splineData(dActiveSplineId)) {
                                    const Mat4d& sw = scene.worldTransforms()[scene.toDense(dActiveSplineId)];
                                    Vec3d tmpP{};
                                    bool allowRS = false;
                                    spline_edit::computeSplineSelectionFrame(sd->cage, splineSel, sw, tmpP, allowRS);
                                    const editor::GizmoPart vp = gizmo.resolveViewDragPart(
                                        allowRS && !gizmo.pivotEdit(), allowRS || gizmo.pivotEdit());
                                    if (gizmo.beginSplineDragEx(scene, dActiveSplineId, splineSel, dCam, paneW, paneH,
                                                                dUiScale, dplx, dply, din.ctrlDown, din.shiftDown, vp)) {
                                        gizmoOwnerWindowId = dw.windowId;
                                        startedDetCompViewDrag = true;
                                    }
                                }
                            } else if (dHasCompTarget && !compSel.empty(editMode)) {
                                const auto aff = compSel.affectedLogicalVertices(assets.canonical[dCompMeshIdx], compTopo, editMode);
                                const bool loneV = (editMode == mesh_edit::EditMode::Vertex && aff.size() == 1);
                                const editor::GizmoPart vp = gizmo.resolveViewDragPart(
                                    !loneV && !gizmo.pivotEdit(), !loneV || gizmo.pivotEdit());
                                if (gizmo.beginComponentDragEx(scene, dCompOwner, assets.canonical[dCompMeshIdx], compTopo, compSel, editMode,
                                                               dCam, paneW, paneH, dUiScale, dplx, dply,
                                                               softSelectionEnabled, softSelectionRadius, din.ctrlDown, din.shiftDown, vp)) {
                                    gizmoOwnerWindowId = dw.windowId;
                                    assets.rebuildMesh(dCompMeshIdx);
                                    gpuMeshesDirty = true;
                                    startedDetCompViewDrag = true;
                                }
                            }
                        }
                        (void)startedDetCompViewDrag;
                    } else {
                        dw.orbitAccumDx += static_cast<f64>(din.mouseDeltaX);
                        dw.orbitAccumDy += static_cast<f64>(din.mouseDeltaY);
                        if (dw.orbitAnchor.valid) dCam.updateOrbitDrag(dw.orbitAnchor, dw.orbitAccumDx * 0.006, dw.orbitAccumDy * 0.006);
                        else                      dCam.orbit(din.mouseDeltaX * 0.006, din.mouseDeltaY * 0.006);
                    }
                } else if (din.middleDown) {
                    dCam.pan(din.mouseDeltaX, din.mouseDeltaY, static_cast<f32>(paneH), dw.panSurfaceDepth);
                } else if (din.rightDown && din.dragged) {
                    const f64 zd = static_cast<f64>(din.mouseDeltaX - din.mouseDeltaY) * 0.025;
                    if (std::abs(zd) > 1e-6) {
                        dCam.zoomAtCursor(zd, dw.rightZoomAnchorPx.x, dw.rightZoomAnchorPx.y, paneW, paneH,
                                          dw.hasRightZoomAnchor ? &dw.rightZoomAnchor : nullptr, false);
                    }
                }
                if (std::abs(din.wheelDelta) > 1e-4f) {
                    bool wf = false;
                    const Vec3d wa = resolveDetachedNavAnchor(false, wf);
                    dCam.zoomAtCursor(din.wheelDelta, dlx, dly, paneW, paneH, &wa, wf);
                }
                if (dCam.isOrtho() && (din.mouseInside || din.leftDown || din.middleDown || din.rightDown || std::abs(din.wheelDelta) > 1e-4f)) {
                    gizmo.recordOrthoQuantStep(dCam, paneH, dw.win->dpiScale());
                }
                if (din.rightClicked && !din.dragged) {
                    if (meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive) {
                        cancelPolygonTools();
                        statusBanner = "Polygon tool finished";
                    } else if (softSelectionEnabled && editMode == mesh_edit::EditMode::Vertex) {
                        softSelectionEnabled = false;
                        statusBanner = "Soft Selection OFF";
                    }
                }
                if (din.leftDoubleClicked && editMode != mesh_edit::EditMode::Object) {
                    if (dActiveSplineId.isValid()) {
                        if (const SplineNodeData* sd = scene.splineData(dActiveSplineId)) {
                            const Mat4d& sw = scene.worldTransforms()[scene.toDense(dActiveSplineId)];
                            auto projFn = [&](Vec3d wp, Vec2f& outPx) { return dCam.projectWorldToScreen(wp, paneW, paneH, outPx); };
                            const u8 mask = (editMode == mesh_edit::EditMode::Edge) ? 0x5u : 0x7u;
                            const auto hit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, dlx, dly, 12.0f * dUiScale, mask);
                            if (hit.kind != spline_edit::SplinePickKind::None) {
                                const u32 seedV = (hit.kind == spline_edit::SplinePickKind::Vertex)
                                                      ? hit.index
                                                      : (hit.kind == spline_edit::SplinePickKind::Handle
                                                             ? (hit.handleIsStart ? sd->cage.segments[hit.index].a : sd->cage.segments[hit.index].b)
                                                             : sd->cage.segments[hit.index].a);
                                std::vector<u32> q{seedV};
                                std::unordered_set<u32> visV{seedV};
                                std::unordered_set<u32> visS;
                                while (!q.empty()) {
                                    const u32 curV = q.back(); q.pop_back();
                                    for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                                        const auto& seg = sd->cage.segments[si];
                                        if (seg.a == curV || seg.b == curV) {
                                            visS.insert(si);
                                            const u32 nb = (seg.a == curV) ? seg.b : seg.a;
                                            if (visV.insert(nb).second) q.push_back(nb);
                                        }
                                    }
                                }
                                if (!din.shiftDown && !din.ctrlDown) splineSel.clear();
                                if (editMode == mesh_edit::EditMode::Vertex) {
                                    for (u32 v : visV) splineSel.selectVertex(v, !din.ctrlDown, din.ctrlDown);
                                } else {
                                    for (u32 si : visS) splineSel.selectSegment(si, !din.ctrlDown, din.ctrlDown);
                                }
                            }
                        }
                    } else if (dHasCompTarget) {
                        performMeshSelectIsland(&dCam, dlx, dly, paneW, paneH, dUiScale, din.shiftDown);
                    }
                }
                if (din.leftClicked) {
                    bool handledDetachedComp = false;
                    if (editMode != mesh_edit::EditMode::Object && dActiveSplineId.isValid()) {
                        if (const SplineNodeData* sd = scene.splineData(dActiveSplineId)) {
                            const Mat4d& sw = scene.worldTransforms()[scene.toDense(dActiveSplineId)];
                            auto projFn = [&](Vec3d wp, Vec2f& outPx) {
                                return dCam.projectWorldToScreen(wp, paneW, paneH, outPx);
                            };
                            const u8 dSpMask = (editMode == mesh_edit::EditMode::Vertex)
                                                   ? (din.ctrlDown ? 0x7u : 0x3u)
                                                   : (editMode == mesh_edit::EditMode::Edge ? 0x5u : 0x0u);
                            const auto hit = (dSpMask != 0u)
                                ? spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, dlx, dly, 11.0f * dUiScale, dSpMask)
                                : spline_edit::SplinePickHit{};
                            if (hit.kind == spline_edit::SplinePickKind::Handle) {
                                splineSel.selectHandle({hit.index, hit.handleIsStart});
                                handledDetachedComp = true;
                            } else if (hit.kind == spline_edit::SplinePickKind::Vertex) {
                                splineSel.selectVertex(hit.index, din.shiftDown, din.ctrlDown);
                                handledDetachedComp = true;
                            } else if (hit.kind == spline_edit::SplinePickKind::Segment) {
                                if (din.ctrlDown && editMode == mesh_edit::EditMode::Vertex && !isMorphTopologyLocked(dActiveSplineId)) {
                                    SplineNodeData next = *sd;
                                    const u32 nv = spline_edit::subdivideSegmentAt(next.cage, hit.index, hit.segmentT);
                                    if (nv != kInvalidU32) {
                                        scene.setSplineData(dActiveSplineId, next, true);
                                        splineSel.selectVertex(nv, false, false);
                                    }
                                } else {
                                    splineSel.selectSegment(hit.index, din.shiftDown, din.ctrlDown);
                                }
                                handledDetachedComp = true;
                            } else if (!din.shiftDown && !din.ctrlDown) {
                                splineSel.clear();
                                selectedPatchCells.clear();
                                handledDetachedComp = true;
                            }
                        }
                    }
                    if (!handledDetachedComp && dHasCompTarget) {
                        render::PickResultCpu dPk{};
                        bool wf = false;
                        (void)resolveDetachedNavAnchor(true, wf, &dPk);
                        const bool dHasSurfHit = (dPk.hitValid != 0u && dPk.entityRaw == dCompOwner.raw);
                        if (meshLineCutActive || meshBridgeActive) {
                            // Handled above
                        } else if (meshCloseHoleActive) {
                            const MeshComponentHover eHit = pickMeshComponentScreen(
                                scene, assets, dCompOwner, compTopo, mesh_edit::EditMode::Edge, dCam, paneW, paneH, dUiScale,
                                dlx, dly, dHasSurfHit, dPk, dSnapOcc);
                            if (eHit.valid && isBoundaryEdgeInTopo(compTopo, eHit.edge) && !isMorphTopologyLocked(dCompOwner)) {
                                const mesh_edit::ComponentSelection beforeSel = compSel;
                                CanonicalMesh before = assets.canonical[dCompMeshIdx];
                                const u32 added = mesh_edit::closeBoundaryHole(assets.canonical[dCompMeshIdx], eHit.edge);
                                if (added > 0) {
                                    meshCloseHoleHoverEdges.clear();
                                    commitMeshMutationWithUndo(dCompMeshIdx, std::move(before), "Close Hole", beforeSel);
                                    statusBanner = "Closed hole (+" + std::to_string(added) + " tris)";
                                }
                            }
                        } else if (meshLoopSelectActive) {
                            const MeshComponentHover eHit = pickMeshComponentScreen(
                                scene, assets, dCompOwner, compTopo, mesh_edit::EditMode::Edge, dCam, paneW, paneH, dUiScale,
                                dlx, dly, dHasSurfHit, dPk, dSnapOcc);
                            if (eHit.valid) {
                                auto loop = mesh_edit::selectEdgeLoop(assets.canonical[dCompMeshIdx], compTopo, eHit.edge);
                                if (!loop.empty()) {
                                    if (editMode == mesh_edit::EditMode::Vertex) {
                                        if (!din.shiftDown) compSel.vertices.clear();
                                        for (const auto& e : loop) { compSel.selectVertex(e.a, true, false); compSel.selectVertex(e.b, true, false); }
                                    } else {
                                        if (!din.shiftDown) compSel.edges.clear();
                                        for (const auto& e : loop) compSel.selectEdge(e, true, false);
                                    }
                                }
                            }
                        } else if (editMode == mesh_edit::EditMode::Vertex && din.ctrlDown &&
                                   performCtrlInsertVertex(dCompOwner, dCompMeshIdx, dCam, paneW, paneH, dUiScale,
                                                           dlx, dly, dHasSurfHit, dPk, dSnapOcc, din.shiftDown)) {
                            // Handled
                        } else {
                            const MeshComponentHover dCompHit = pickMeshComponentScreen(
                                scene, assets, dCompOwner, compTopo, editMode, dCam, paneW, paneH, dUiScale,
                                dlx, dly, dHasSurfHit, dPk, dSnapOcc);
                            if (dCompHit.valid) {
                                if (editMode == mesh_edit::EditMode::Vertex)       compSel.selectVertex(dCompHit.logicalVert, din.shiftDown, din.ctrlDown);
                                else if (editMode == mesh_edit::EditMode::Edge)    compSel.selectEdge(dCompHit.edge, din.shiftDown, din.ctrlDown);
                                else if (editMode == mesh_edit::EditMode::Polygon) compSel.selectFace(dCompHit.triIndex, din.shiftDown, din.ctrlDown);
                            } else {
                                EntityId otherMesh = EntityId::invalid();
                                if (!din.shiftDown && !din.ctrlDown && dPk.hitValid != 0u && dPk.entityRaw != dCompOwner.raw) {
                                    const EntityId cand = scene.resolvePickedOccurrence(dPk.instanceIdx, EntityId{dPk.entityRaw});
                                    if (cand.isValid() && scene.isAlive(cand) && cand != dCompOwner &&
                                        scene.kinds()[scene.toDense(cand)] == EntityKind::Mesh) {
                                        otherMesh = cand;
                                    }
                                }
                                if (otherMesh.isValid()) {
                                    cmdBus.dispatch("scene.selectMany", {{"entities", std::vector<EntityId>{otherMesh}}, {"mode", std::string("replace")}});
                                    compSel.clear();
                                    selectedPatchCells.clear();
                                    compTopoDirty = true;
                                    gizmo.clearHover();
                                    gizmo.clearTempComponentPivot();
                                    editorUi.scrollToSelected(scene);
                                } else if (!din.shiftDown && !din.ctrlDown) {
                                    compSel.clear();
                                    selectedPatchCells.clear();
                                    gizmo.clearHover();
                                    gizmo.clearTempComponentPivot();
                                }
                            }
                        }
                        handledDetachedComp = true;
                    }
                    if (!handledDetachedComp) {
                        EntityId front = EntityId::invalid();
                        ActiveSymmetryOccurrence dClickedSymOcc{};
                        render::PickResultCpu dPk{};
                        bool wf = false;
                        (void)resolveDetachedNavAnchor(true, wf, &dPk);
                        f32 dMeshDepth = 1e30f;
                        if (dPk.hitValid != 0u) {
                            front = scene.resolvePickedOccurrence(dPk.instanceIdx, EntityId{dPk.entityRaw}, &dClickedSymOcc);
                            const Vec3d dMeshW = dCam.positionWorld() + Vec3d{dPk.hitPosCamRel.x, dPk.hitPosCamRel.y, dPk.hitPosCamRel.z};
                            Vec2f tmpPx{};
                            f32 md = 0.0f;
                            if (dCam.projectWorldToScreen(dMeshW, paneW, paneH, tmpPx, &md)) dMeshDepth = md;
                        } else if (!dw.panes[dw.activePaneIdx].targets.visBufValid) {
                            Vec3d ro{}, rd{};
                            dCam.screenToWorldRay(dlx, dly, paneW, paneH, ro, rd);
                            const auto hits = editor::rayPickAllEntities(scene, assets.canonical, ro, rd, 8);
                            if (!hits.empty()) {
                                front = hits[0].id;
                                dClickedSymOcc = hits[0].symOcc;
                            }
                        }
                        f32 dHelperDepth = 1e30f;
                        const EntityId dHelperHit = editor::TransformGizmo::pickSceneHelper(
                            scene, dCam, paneW, paneH, dUiScale, dlx, dly, EntityId::invalid(), &dHelperDepth);
                        Vec3d dSpW{};
                        f32 dSpDepth = 1e30f;
                        EntityId dSpEntity = EntityId::invalid();
                        const bool hasDSpHit = pickVisibleSplineWorldPoint(
                            scene, dCam, paneW, paneH, dlx, dly, dUiScale, dSpW, &dSpDepth, &dSpEntity);
                        EntityId resolved = EntityId::invalid();
                        ActiveSymmetryOccurrence dResolvedSymOcc{};
                        const u32 dSpSlot = dSpEntity.isValid() ? scene.toDense(dSpEntity) : kInvalidU32;
                        const bool dSpSelected = dSpSlot < scene.count() && (scene.flags()[dSpSlot] & kEntitySelected) != 0u;
                        if (dHelperHit.isValid()) {
                            resolved = dHelperHit;
                            dResolvedSymOcc = {};
                        } else if (hasDSpHit && dSpEntity.isValid() &&
                            (dPk.hitValid == 0u || dSpDepth < dMeshDepth + 1e-3f) &&
                            !(dPk.hitValid != 0u && dSpSelected)) {
                            resolved = dSpEntity;
                            dResolvedSymOcc = {};
                        } else {
                            resolved = dw.stackPicker.resolveClick(
                                scene, assets.canonical, dCam, paneW, paneH, dlx, dly, front, dClickedSymOcc, &dResolvedSymOcc);
                            if (!resolved.isValid() && dw.panes[dw.activePaneIdx].shadingMode != render::ShadingMode::Off) {
                                const bool dEdgeOnly = isSurfaceSnapShadingMode(dw.panes[dw.activePaneIdx].shadingMode);
                                resolved = pickEdgeOnOrWireMeshEntity(scene, assets, dCam, paneW, paneH, dUiScale, dlx, dly, dEdgeOnly, &dResolvedSymOcc);
                            }
                        }
                        if (resolved.isValid()) {
                            std::string mode = din.shiftDown ? "add" : (din.ctrlDown ? "toggle" : "replace");
                            cmdBus.dispatch("scene.selectMany", {{"entities", std::vector<EntityId>{resolved}}, {"mode", mode}});
                            if (mode == "replace" && dResolvedSymOcc.active && resolved == dResolvedSymOcc.sourceId) {
                                scene.setActiveSymmetryOccurrence(dResolvedSymOcc);
                            }
                            triggerBoundsFlash();
                            editorUi.scrollToSelected(scene);
                        } else if (!din.shiftDown && !din.ctrlDown) {
                            cmdBus.dispatch("scene.clearSelection");
                            gizmo.clearHover();
                            gizmo.clearTempComponentPivot();
                            stackPicker.reset();
                            for (auto& dwin : detachedWindows) dwin.stackPicker.reset();
                        }
                    }
                }
            }
            if (!din.leftDown) dw.orbitAnchor.valid = false;

            // Per-window hotkeys synced with HTML keyboard map across all detached viewports
            if (!editorUi.isEditingText() && !benchmarkMode) {
                handleViewportShortcut(din, dCam, paneH, dw.quadView, false, din.mouseInside, dlx, dly, paneW, dw.win->dpiScale());
            }
            const bool dOrthoLeftMarquee = din.leftDown && din.dragged && !din.rightDown && dCam.isOrtho();
            const bool dNavHeld = (din.leftDown && din.dragged && !dOrthoLeftMarquee) || din.middleDown || din.rightDown;
            dw.win->updateEdgePointerLock(dNavHeld);
            if (!din.leftDown && !din.middleDown && !din.rightDown) dw.win->releasePointerLock();

            // Build detached viewport's 3D Scene Helpers, Spline/Component Overlays & 3D Gizmo for ALL visible panes (W3.6 + W3.7)!
            dw.shadingMode = dw.panes[dw.activePaneIdx].shadingMode;
            dw.componentOverlay.clear();
            dw.gizmoDrawList.clear();
            dw.boundsFlashOverlay.clear();
            dw.multiPaneOverlays.clear();

            const u8 dFlashAlpha = currentBoundsFlashAlpha(Clock::nowSeconds());
            const u32 hw = std::max(dwW / 2u, 1u);
            const u32 hh = std::max(dwH / 2u, 1u);
            const Vec4f qRects[4] = {
                {0.0f, 0.0f, static_cast<f32>(hw), static_cast<f32>(hh)},
                {static_cast<f32>(hw), 0.0f, static_cast<f32>(dwW), static_cast<f32>(hh)},
                {0.0f, static_cast<f32>(hh), static_cast<f32>(hw), static_cast<f32>(dwH)},
                {static_cast<f32>(hw), static_cast<f32>(hh), static_cast<f32>(dwW), static_cast<f32>(dwH)},
            };
            const Vec4f fullR{0.0f, 0.0f, static_cast<f32>(dwW), static_cast<f32>(dwH)};

            bool dHasSpFrame = false;
            Vec3d dSpPivot{};
            Mat4d dSpBasis = Mat4d::identity();
            bool dSpAllowScale = false, dSpAllowRot = false;
            if (dActiveSplineId.isValid() && !splineSel.empty()) {
                if (const SplineNodeData* sd = scene.splineData(dActiveSplineId)) {
                    bool allowRS = false;
                    if (spline_edit::computeSplineSelectionFrame(sd->cage, splineSel,
                                                                 scene.worldTransforms()[scene.toDense(dActiveSplineId)],
                                                                 dSpPivot, allowRS)) {
                        dSpBasis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                       ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(dActiveSplineId)])
                                       : Mat4d::identity();
                        if (gizmo.hasTempCompPivot()) {
                            dSpPivot = gizmo.tempCompPivotWorld();
                            if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                                dSpBasis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                            }
                        }
                        dSpAllowScale = allowRS && !gizmo.pivotEdit();
                        dSpAllowRot   = allowRS || gizmo.pivotEdit();
                        dHasSpFrame   = true;
                    }
                }
            }
            bool dHasCompFrame = false;
            Vec3d dCompPivot{};
            Mat4d dCompBasis = Mat4d::identity();
            bool dCompAllowScale = false, dCompAllowRot = false;
            if (!dActiveSplineId.isValid() && dHasCompTarget) {
                if (mesh_edit::computeComponentFrame(assets.canonical[dCompMeshIdx], compTopo, compSel, editMode,
                                                     scene.worldTransforms()[scene.toDense(dCompOwner)], dCompPivot)) {
                    const bool loneVert = (editMode == mesh_edit::EditMode::Vertex && compSel.vertices.size() == 1);
                    dCompBasis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                     ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(dCompOwner)])
                                     : Mat4d::identity();
                    if (gizmo.hasTempCompPivot()) {
                        dCompPivot = gizmo.tempCompPivotWorld();
                        if (gizmo.coordSpace() == editor::CoordSpace::Object || gizmo.pivotEdit()) {
                            dCompBasis = Mat4d::polarDecomposeBasis(gizmo.tempCompBasis());
                        }
                    }
                    dCompAllowScale = !loneVert && !gizmo.pivotEdit();
                    dCompAllowRot   = !loneVert || gizmo.pivotEdit();
                    dHasCompFrame   = true;
                }
            }

            const u32 dPaneCount = dw.quadView ? 4u : 1u;
            dw.multiPaneOverlays.paneCount = dPaneCount;
            for (u32 slotIdx = 0u; slotIdx < dPaneCount; ++slotIdx) {
                const u32 pi = dw.quadView ? slotIdx : dw.activePaneIdx;
                const Vec4f pR = dw.quadView ? qRects[pi] : fullR;
                const u32 pW = std::max<u32>(1u, static_cast<u32>(pR.z - pR.x));
                const u32 pH = std::max<u32>(1u, static_cast<u32>(pR.w - pR.y));
                const ViewportCamera& pCam = dw.panes[pi].cam;
                const bool isHovP = din.mouseInside && (!dw.quadView || pi == hoveredDwPane);
                const bool isActP = (pi == dw.activePaneIdx);

                dw.multiPaneOverlays.paneClips[slotIdx] = pR;
                auto& pOv = dw.multiPaneOverlays.paneOverlays[slotIdx];
                auto& pGz = dw.multiPaneOverlays.paneGizmos[slotIdx];

                if (dFlashAlpha > 0u) {
                    appendSelectionBoundsFlashForPane(scene, assets, pCam, pR, dUiScale, dFlashAlpha, dw.boundsFlashOverlay);
                }
                editor::TransformGizmo::buildSceneHelpersDrawList(scene, pCam, pW, pH, dUiScale, EntityId::invalid(), pOv);
                const bool pGeomHidden = (dw.panes[pi].shadingMode == render::ShadingMode::Off);
                if (!pGeomHidden) {
                    const SplineControlHover* spHovPtr = (isHovP && dw.splineHover.valid) ? &dw.splineHover : nullptr;
                    appendSplineAndMotionOverlays(scene, assets, dActiveSplineId, splineSel, editMode, pCam, pW, pH, dUiScale, pOv, spHovPtr);
                }
                const bool showHover = (isHovP && !gizmo.isDragging()) ||
                                       (gizmo.isDragging() && gizmoOwnerWindowId == dw.windowId && isActP);
                const bool dHideGizmoPoly = meshLineCutActive || meshBridgeActive || meshCloseHoleActive || meshLoopSelectActive;
                if (meshLineCutActive && dHasCompTarget && isActP) {
                    const u32 cutCol = packRgba8(0, 212, 223, 245);
                    const f32 dCurLx = din.mouseX - pR.x;
                    const f32 dCurLy = din.mouseY - pR.y;
                    if (meshLineCutDragging && meshLineCutWindowId == dw.windowId && meshLineCutPaneIdx == pi) {
                        pOv.lines.push_back({meshLineCutDragStart.screenPx, {dCurLx, dCurLy}, 1.8f * dUiScale, cutCol});
                        pOv.quads.push_back({meshLineCutDragStart.screenPx, 3.6f * dUiScale, 2.0f, 1.0f, cutCol, packRgba8(16, 16, 16, 255)});
                        pOv.quads.push_back({{dCurLx, dCurLy}, 3.6f * dUiScale, 2.0f, 1.0f, cutCol, packRgba8(16, 16, 16, 255)});
                    } else if (!meshLineCutPts.empty() && meshLineCutPts.back().windowId == dw.windowId && meshLineCutPts.back().paneIdx == pi) {
                        const Mat4d& mw = scene.worldTransforms()[scene.toDense(dCompOwner)];
                        Vec2f prevPx{}; bool hasPrev = false;
                        for (const auto& pt : meshLineCutPts) {
                            if (pt.windowId != dw.windowId || pt.paneIdx != pi) continue;
                            Vec2f sp = pt.screenPx;
                            if (pt.hasSurface) {
                                Vec2f proj{};
                                if (pCam.projectWorldToScreen(mw.transformPoint({pt.localPos.x, pt.localPos.y, pt.localPos.z}), pW, pH, proj)) sp = proj;
                            }
                            if (hasPrev) pOv.lines.push_back({prevPx, sp, 1.8f * dUiScale, cutCol});
                            pOv.quads.push_back({sp, 3.6f * dUiScale, 2.0f, 1.0f, cutCol, packRgba8(16, 16, 16, 255)});
                            prevPx = sp; hasPrev = true;
                        }
                        if (hasPrev) pOv.lines.push_back({prevPx, {dCurLx, dCurLy}, 1.6f * dUiScale, packRgba8(0, 212, 223, 195)});
                    }
                }
                // Detached passive Ctrl vertex insertion preview dot (OP-10.05)
                if (!pGeomHidden && dHasCompTarget && editMode == mesh_edit::EditMode::Vertex &&
                    din.ctrlDown && isHovP && !gizmo.isDragging() && !dHideGizmoPoly) {
                    const f32 hLx = din.mouseX - pR.x;
                    const f32 hLy = din.mouseY - pR.y;
                    const render::PickResultCpu emptyPk{};
                    const bool hOcc = isSurfaceSnapShadingMode(dw.panes[pi].shadingMode);
                    const MeshComponentHover existingV = pickMeshComponentScreen(
                        scene, assets, dCompOwner, compTopo, mesh_edit::EditMode::Vertex, pCam, pW, pH, dUiScale, hLx, hLy, false, emptyPk, hOcc);
                    if (!existingV.valid && assets.canonical[dCompMeshIdx].indices.size() <= 300000u) {
                        const Mat4d& mw = scene.worldTransforms()[scene.toDense(dCompOwner)];
                        const Mat4d invMw = Mat4d::inverseAffine(mw);
                        const auto& cm = assets.canonical[dCompMeshIdx];
                        Vec3d roW{}, rdW{};
                        pCam.screenToWorldRay(hLx, hLy, pW, pH, roW, rdW);
                        const Vec3d roL = invMw.transformPoint(roW), rdL = invMw.transformVector(rdW);
                        f64 bestT = 1e30; u32 cTri = kInvalidU32;
                        const size_t tc = cm.indices.size() / 3u;
                        for (size_t ti = 0; ti < tc; ++ti) {
                            const Vec3f& a = cm.positions[cm.indices[ti * 3 + 0]];
                            const Vec3f& b = cm.positions[cm.indices[ti * 3 + 1]];
                            const Vec3f& c = cm.positions[cm.indices[ti * 3 + 2]];
                            f64 hitT = 0.0;
                            if (rayTriangleHitLocalDist(roL, rdL, {a.x, a.y, a.z}, {b.x, b.y, b.z}, {c.x, c.y, c.z}, hitT) && hitT < bestT) {
                                bestT = hitT; cTri = static_cast<u32>(ti);
                            }
                        }
                        if (cTri != kInvalidU32) {
                            const Vec3d lhD = roL + rdL * bestT;
                            Vec3f prevL{static_cast<f32>(lhD.x), static_cast<f32>(lhD.y), static_cast<f32>(lhD.z)};
                            const Vec3f ep[3][2] = {
                                {cm.positions[cm.indices[cTri * 3 + 0]], cm.positions[cm.indices[cTri * 3 + 1]]},
                                {cm.positions[cm.indices[cTri * 3 + 1]], cm.positions[cm.indices[cTri * 3 + 2]]},
                                {cm.positions[cm.indices[cTri * 3 + 2]], cm.positions[cm.indices[cTri * 3 + 0]]}
                            };
                            f32 bestEdgePx = 10.0f * std::max(dUiScale, 1.0f);
                            for (int e = 0; e < 3; ++e) {
                                Vec2f s0{}, s1{};
                                if (!pCam.projectWorldToScreen(mw.transformPoint({ep[e][0].x, ep[e][0].y, ep[e][0].z}), pW, pH, s0)) continue;
                                if (!pCam.projectWorldToScreen(mw.transformPoint({ep[e][1].x, ep[e][1].y, ep[e][1].z}), pW, pH, s1)) continue;
                                const f32 abx = s1.x - s0.x, aby = s1.y - s0.y, l2 = abx * abx + aby * aby;
                                const f32 tScr = l2 > 1e-6f ? std::clamp(((hLx - s0.x) * abx + (hLy - s0.y) * aby) / l2, 0.0f, 1.0f) : 0.0f;
                                const f32 dPx = std::hypot(hLx - (s0.x + abx * tScr), hLy - (s0.y + aby * tScr));
                                if (dPx < bestEdgePx) {
                                    bestEdgePx = dPx;
                                    const Vec3f ab = ep[e][1] - ep[e][0];
                                    const f32 abL2 = dot(ab, ab);
                                    const f32 t3d = abL2 > 1e-12f ? std::clamp(dot(prevL - ep[e][0], ab) / abL2, 0.0f, 1.0f) : tScr;
                                    prevL = ep[e][0] + ab * t3d;
                                }
                            }
                            Vec2f ptPx{};
                            if (pCam.projectWorldToScreen(mw.transformPoint({prevL.x, prevL.y, prevL.z}), pW, pH, ptPx)) {
                                pOv.quads.push_back({ptPx, 4.0f * dUiScale, 2.0f, 1.0f, packRgba8(56, 217, 255, 255), packRgba8(10, 26, 36, 255)});
                            }
                        }
                    }
                }
                if (pGeomHidden) {
                    if (editMode == mesh_edit::EditMode::Object) {
                        gizmo.buildDrawList(scene, pCam, pW, pH, dUiScale, pGz, showHover);
                    }
                } else if (dActiveSplineId.isValid() && !splineSel.empty()) {
                    if (dHasSpFrame && !splineLineCutActive && !splineDrawActive) {
                        gizmo.buildDrawListFrame(dSpPivot, dSpBasis, dSpAllowScale, dSpAllowRot,
                                                 pCam, pW, pH, dUiScale, pGz, showHover);
                    }
                } else if (dHasCompTarget) {
                    const MeshComponentHover* mcHovPtr = (isHovP && dw.compHover.valid && dw.compHover.owner == dCompOwner)
                                                             ? &dw.compHover
                                                             : nullptr;
                    std::span<const mesh_edit::EdgeKey> dToolHi{};
                    if (meshBridgeActive)          dToolHi = meshBridgeHoverEdges;
                    else if (meshCloseHoleActive)  dToolHi = meshCloseHoleHoverEdges;
                    else if (meshLoopSelectActive) dToolHi = meshLoopSelectHoverEdges;
                    buildComponentOverlay(scene, assets, dCompOwner, compTopo, compSel, editMode, pCam, pW, pH,
                                          dUiScale, softSelectionEnabled, softSelectionRadius, pOv, mcHovPtr, dToolHi);
                    if (dHasCompFrame && !dHideGizmoPoly) {
                        gizmo.buildDrawListFrame(dCompPivot, dCompBasis, dCompAllowScale, dCompAllowRot,
                                                 pCam, pW, pH, dUiScale, pGz, showHover);
                    }
                } else {
                    gizmo.buildDrawList(scene, pCam, pW, pH, dUiScale, pGz, showHover);
                }
                if (pR.x != 0.0f || pR.y != 0.0f) {
                    offsetDrawList(pOv, pR.x, pR.y);
                    offsetDrawList(pGz, pR.x, pR.y);
                }
            }
        }

        if (!mainMin) {
            if (editorUi.isScrubbing()) {
                mainWin.updateEdgePointerLock(in.leftDown);
            } else if (!in.leftDown && !in.middleDown && !in.rightDown) {
                mainWin.releasePointerLock();
            }
        } else {
            mainWin.releasePointerLock();
        }

        // 4. Advance Timeline playback, step XPBD Spline Physics, poll Root .hash & External File Instances (1500ms + focus gain!), evaluate dirty hierarchy, GPU SplinePatch & CAD generators!
        const f64 nowSecForPoll = Clock::nowSeconds();
        if (!benchmarkMode && !exePlayerMode && (in.focusGained || (nowSecForPoll - lastFilePollSec) >= 1.5)) {
            lastFilePollSec = nowSecForPoll;
            if (rootFileWatchValid && !currentFilePath.empty() && !in.leftDown && !in.middleDown && !in.rightDown) {
                std::error_code wec;
                if (std::filesystem::exists(currentFilePath, wec)) {
                    const auto wt = std::filesystem::last_write_time(currentFilePath, wec);
                    const u64  sz = static_cast<u64>(std::filesystem::file_size(currentFilePath, wec));
                    if (!wec && (wt != rootFileLastWrite || sz != rootFileLastSize)) {
                        rootFileLastWrite     = wt;
                        rootFileLastSize      = sz;
                        rootFileExternalDirty = true;
                        statusBanner          = "External change detected: " + pathToUtf8(currentFilePath.filename()) + " (use scene.file.reload)";
                        editorUi.showToast("File modified on disk");
                    }
                }
            }
            if (scene.hasActiveGenerators()) {
                fileInstanceMgr.setRootScenePath(currentFilePath);
                std::vector<u32> extChanged;
                std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
                const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, false, extChanged, &statusBanner, &changedParts)) {
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    }
                    for (u32 mi : extChanged) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                    notifyFileInstanceUpdate(changedParts);
                }
            }
        }
        if (!benchmarkMode && scene.animation().timeline().playing) {
            scene.animation().advancePlayback(scene, static_cast<f64>(dtSec));
            if (scene.animation().lastAdvanceSteppedFrame() && scene.hasActivePhysics()) {
                std::vector<u32> physRebuilt;
                if (scene.stepSplinePhysics(1.0 / 60.0, assets.canonical, physRebuilt, gpuPatchFn)) {
                    bool addedNewMesh = false;
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                        addedNewMesh = true;
                    }
                    if (addedNewMesh) gpuMeshesDirty = true;
                    updateDeformedMeshesFast(physRebuilt);
                }
            }
        }
        if (!benchmarkMode && !scene.animation().pointTracks().empty()) {
            const f64 curF = scene.animation().timeline().currentFrame;
            const u64 animRev = scene.animation().revision();
            if (curF != lastPointDeformFrame || animRev != lastPointDeformRev) {
                lastPointDeformFrame = curF;
                lastPointDeformRev   = animRev;
                std::vector<u32> pdReb;
                if (scene.animation().evaluatePointDeforms(scene, assets.canonical, curF, &pdReb)) {
                    updateDeformedMeshesFast(pdReb);
                }
            }
        }
        scene.evaluateHierarchy(jobs);
        syncActiveCameraContinuously();
        syncEnvironmentFromActiveCamera();
        if (scene.documentGeneration() != lastCameraSyncDocGen) {
            lastCameraSyncDocGen = scene.documentGeneration();
            syncEnabledCameraOnDocumentLoad();
            syncEnvironmentFromActiveCamera();
        }
        // Sync Camera entity -> Viewport ONLY when that Camera entity's OWN world transform changed externally (Undo/Inspector/Animation),
        // never clobbering user Look-Through nav on unrelated edits/Undo!
        if (lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity) &&
            !lookThroughNavActive && scene.transformRevision() != lookThroughSyncedTransRev) {
            const Mat4d& camW = scene.worldTransforms()[scene.toDense(activeCameraEntity)];
            bool camWorldChanged = !lookThroughSyncedValid;
            if (!camWorldChanged) {
                for (int k = 0; k < 16; ++k) {
                    if (std::abs(camW.m[k] - lookThroughSyncedWorld.m[k]) > 1e-9) { camWorldChanged = true; break; }
                }
            }
            if (camWorldChanged) {
                syncViewportFromCameraEntity(activeCameraEntity, panes[0].cam);
            } else {
                lookThroughSyncedTransRev = scene.transformRevision();
            }
        }
        // Debounce Auto-LOD and non-realtime-during-navigation DXR only on ACTUAL motion/scrub (never plain press!).
        const bool mainCamNavigating = !mainMin && ((mainViewportPressOwned && in.dragged && ((in.leftDown && !gizmo.isDragging()) || in.middleDown || in.rightDown)) ||
                                                    in.touchPanning || std::abs(in.wheelDelta) > 1e-4f ||
                                                    editorUi.isScrubbing());
        bool anyDetachedNavigating = false;
        for (const auto& dw : detachedWindows) {
            if (!dw.win || !dw.win->isOpen() || dw.win->isMinimized()) continue;
            const auto& di = dw.win->input();
            if ((di.leftDown && di.dragged && !gizmo.isDragging()) || di.middleDown || di.rightDown || di.touchPanning || std::abs(di.wheelDelta) > 1e-4f) {
                anyDetachedNavigating = true;
                break;
            }
        }
        const bool anyCamNavigating = mainCamNavigating || anyDetachedNavigating || lookThroughNavActive;
        const f64 nowNavCheckSec = Clock::nowSeconds();
        if (anyCamNavigating) lastViewportNavSec = nowNavCheckSec;
        const bool navSettledForLod = !anyCamNavigating && (nowNavCheckSec - lastViewportNavSec) >= 0.25;

        // P1-20: Dynamic SplinePatch Auto-LOD driven by the finest requirement across ALL visible main, quad & detached views!
        if (!benchmarkMode && scene.hasCadGenerators() && !splinePartialDragActive &&
            !gizmo.isSplineDragging() && !gizmo.isComponentDragging() && navSettledForLod) {
            std::vector<SceneStore::AutoLodView> lodViews;
            lodViews.reserve(8u);
            auto pushPaneView = [&](const ViewportCamera& c, f64 vpH) {
                lodViews.push_back({c.positionWorld(), c.fovYRad(), std::max(vpH, 1.0), c.isOrtho(), c.orthoHalfHeight() * 2.0});
            };
            if (!mainMin) {
                if (!quadView) {
                    pushPaneView(panes[activePaneIdx].cam, panes[activePaneIdx].rectPx.w - panes[activePaneIdx].rectPx.y);
                } else {
                    for (u32 pi = 0; pi < 4u; ++pi) pushPaneView(panes[pi].cam, panes[pi].rectPx.w - panes[pi].rectPx.y);
                }
            }
            for (const auto& dw : detachedWindows) {
                if (!dw.win || !dw.win->isOpen() || dw.win->isMinimized() || dw.win->width() == 0 || dw.win->height() == 0) continue;
                const f64 dh = static_cast<f64>(dw.quadView ? std::max(dw.win->height() / 2u, 1u) : dw.win->height());
                if (!dw.quadView) {
                    pushPaneView(dw.panes[dw.activePaneIdx].cam, dh);
                } else {
                    for (u32 pi = 0; pi < 4u; ++pi) pushPaneView(dw.panes[pi].cam, dh);
                }
            }
            if (!lodViews.empty()) scene.updateSplinePatchAutoLodViews(lodViews);
        }
        scene.setInteractiveTransformActive(gizmo.isDragging() || splineDirectDragActive);
        if (scene.hasCadGenerators() && !splinePartialDragActive) {
            std::vector<u32> rebuiltMeshes;
            if (scene.evaluateCadGenerators(assets.canonical, rebuiltMeshes, gpuPatchFn, quadPatchGpuFn, &jobs)) {
                bool addedNewMesh = false;
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    addedNewMesh = true;
                }
                if (addedNewMesh) gpuMeshesDirty = true;
                std::sort(rebuiltMeshes.begin(), rebuiltMeshes.end());
                rebuiltMeshes.erase(std::unique(rebuiltMeshes.begin(), rebuiltMeshes.end()), rebuiltMeshes.end());
                updateDeformedMeshesFast(rebuiltMeshes);
            }
        }
        // P1-14: Per-vertex GPU Soft Selection heatmap updated IN-PLACE (zero mega-buffer rebuild, zero DXR reset!)
        if (!benchmarkMode) {
            auto applySoftWeightsFast = [&](u32 mi) {
                if (mi >= assets.canonical.size()) return;
                const auto& cm = assets.canonical[mi];
                if (!gpuMeshesDirty && mi < assets.meshlets.size() && assets.meshlets[mi].vertices.size() == cm.positions.size()) {
                    auto& ml = assets.meshlets[mi];
                    const bool hasW = (cm.vertexSoftWeights.size() == cm.positions.size());
                    ml.hasSoftWeights = hasW;
                    for (size_t vi = 0; vi < ml.vertices.size(); ++vi) {
                        ml.vertices[vi].pad = hasW
                            ? static_cast<u32>(std::clamp(cm.vertexSoftWeights[vi], 0.0f, 1.0f) * 65535.0f + 0.5f)
                            : 0u;
                    }
                    if (renderer.updateMeshVerticesInPlace(mi, ml, true, false)) return;
                }
                assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
            };
            EntityId ssOwner{}; u32 ssMeshIdx = kInvalidU32;
            // Canonical HTML OP-10.11: Soft Selection uses vertex dot color gradient (#99a3b3 -> #ffd926 -> #ff7a14) only,
            // never painting a blue/red surface heatmap over triangles!
            const bool wantSoftHeat = false;
            (void)ssOwner;
            (void)ssMeshIdx;
            if (wantSoftHeat) {
                u64 sig = static_cast<u64>(ssMeshIdx) * 14695981039346656037ull;
                sig ^= static_cast<u64>(editMode) * 1099511628211ull;
                sig ^= static_cast<u64>(std::lround(softSelectionRadius * 10000.0f));
                for (u32 v : compSel.vertices) sig = (sig ^ v) * 1099511628211ull;
                for (const auto& e : compSel.edges) sig = (sig ^ (e.a * 65537u + e.b + 17u)) * 1099511628211ull;
                for (u32 f : compSel.faces)    sig = (sig ^ (f + 31u)) * 1099511628211ull;
                if (softHeatmapMeshIdx != ssMeshIdx || softHeatmapSig != sig) {
                    if (softHeatmapMeshIdx != kInvalidU32 && softHeatmapMeshIdx != ssMeshIdx &&
                        softHeatmapMeshIdx < assets.canonical.size() && !assets.canonical[softHeatmapMeshIdx].vertexSoftWeights.empty()) {
                        assets.canonical[softHeatmapMeshIdx].vertexSoftWeights.clear();
                        applySoftWeightsFast(softHeatmapMeshIdx);
                    }
                    auto& cm = assets.canonical[ssMeshIdx];
                    const auto seeds = compSel.affectedLogicalVertices(cm, compTopo, editMode);
                    const auto logWeights = mesh_edit::computeSoftSelectionWeights(compTopo, seeds, softSelectionRadius);
                    cm.vertexSoftWeights.assign(cm.positions.size(), 0.0f);
                    for (size_t vi = 0; vi < cm.positions.size() && vi < compTopo.vertToLogical.size(); ++vi) {
                        const u32 lv = compTopo.vertToLogical[vi];
                        if (lv < logWeights.size()) cm.vertexSoftWeights[vi] = logWeights[lv];
                    }
                    applySoftWeightsFast(ssMeshIdx);
                    softHeatmapMeshIdx = ssMeshIdx;
                    softHeatmapSig     = sig;
                }
            } else if (softHeatmapMeshIdx != kInvalidU32) {
                if (softHeatmapMeshIdx < assets.canonical.size() && !assets.canonical[softHeatmapMeshIdx].vertexSoftWeights.empty()) {
                    assets.canonical[softHeatmapMeshIdx].vertexSoftWeights.clear();
                    applySoftWeightsFast(softHeatmapMeshIdx);
                }
                softHeatmapMeshIdx = kInvalidU32;
                softHeatmapSig     = 0;
            }
        }
        // P1-04: Propagate material palette remaps (e.g. Cleanup/Dedup + Undo/Redo) into resident meshMaterialTable[]
        if (scene.meshPaletteRevision() != lastMeshPaletteRev) {
            lastMeshPaletteRev = scene.meshPaletteRevision();
            for (u32 mi = 0; mi < assets.canonical.size() && mi < assets.meshlets.size(); ++mi) {
                if (assets.meshlets[mi].materialTable != assets.canonical[mi].materialPalette) {
                    assets.meshlets[mi].materialTable = assets.canonical[mi].materialPalette;
                    if (!gpuMeshesDirty && !renderer.updateMeshMaterialTableInPlace(mi, assets.meshlets[mi].materialTable)) {
                        gpuMeshesDirty = true;
                    }
                }
            }
        }
        if (!gpuMeshesDirty &&
            (scene.structureRevision() != lastAssetGcStructRev ||
             scene.historyEvictionRevision() != lastAssetGcHistRev)) {
            syncAssetGarbage();
        }
        if (gpuMeshesDirty) syncGpuMeshes();
        const EntityId rtCamEnt = (lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity))
                                      ? activeCameraEntity
                                      : ((scene.selectedEntity().isValid() && scene.isAlive(scene.selectedEntity()) &&
                                          scene.kinds()[scene.toDense(scene.selectedEntity())] == EntityKind::Camera)
                                             ? scene.selectedEntity()
                                             : activeCameraEntity);
        const CameraParams* rtCamParams = (rtCamEnt.isValid() && scene.isAlive(rtCamEnt)) ? scene.cameraParams(rtCamEnt) : nullptr;
        auto resolvePaneUseDxr = [&](render::ShadingMode paneMode, bool isLookThroughPane) -> bool {
            bool want = render::isRenderShadingMode(paneMode) && pathTracer.isSupported();
            if (rtCamParams && pathTracer.isSupported()) {
                if (!rtCamParams->usePathTracer || !rtCamParams->realtime) {
                    want = false;
                } else {
                    if (!want && isLookThroughPane && lookThroughCamera && paneMode == render::ShadingMode::Solid) {
                        want = true;
                    }
                    if (want && !rtCamParams->realtimeDuringNav &&
                        (mainCamNavigating || gizmo.isDragging() || scene.animation().timeline().playing)) {
                        want = false;
                    }
                }
            }
            return want;
        };
        if (dxrBlasDirty && pathTracer.isSupported()) {
            bool anyPaneWantsDxr = false;
            if (!mainMin) {
                if (!quadView) {
                    anyPaneWantsDxr = resolvePaneUseDxr(panes[activePaneIdx].shadingMode, true);
                } else {
                    for (u32 pi = 0; pi < 4u; ++pi) {
                        if (resolvePaneUseDxr(panes[pi].shadingMode, pi == activePaneIdx)) { anyPaneWantsDxr = true; break; }
                    }
                }
            }
            if (!anyPaneWantsDxr) {
                for (const auto& dw : detachedWindows) {
                    if (!dw.win || !dw.win->isOpen() || dw.win->isMinimized() || dw.win->width() == 0 || dw.win->height() == 0) continue;
                    if (!dw.quadView) {
                        if (resolvePaneUseDxr(dw.panes[dw.activePaneIdx].shadingMode, false)) { anyPaneWantsDxr = true; break; }
                    } else {
                        for (u32 pi = 0; pi < 4u; ++pi) {
                            if (resolvePaneUseDxr(dw.panes[pi].shadingMode, false)) { anyPaneWantsDxr = true; break; }
                        }
                        if (anyPaneWantsDxr) break;
                    }
                }
            }
            if (anyPaneWantsDxr) syncDxrBlas();
        }
        materials.syncFromScene(scene, exePlayerMode ? exePlayerFilesRoot
                                                     : (currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path()));
        scene.setSurfaceClonerMeshes(assets.canonical);
        const Vec3d rebaseFocus = panes[activePaneIdx].cam.isOrtho()
                                      ? panes[activePaneIdx].cam.targetWorld()
                                      : panes[activePaneIdx].cam.positionWorld();
        bool fullUpload = scene.syncGpuInstances(rebaseFocus, jobs, cpuInstances, dirtySlots);
        scene.collectGpuLights(gpuLights);

        const u32 activeInstanceCount = static_cast<u32>(cpuInstances.size());

        // Stationary Background Transform Cache: mark moving & touching instances with kEntityDynamic during object drag!
        render::TransformCacheMode bgCacheMode = render::TransformCacheMode::None;
        const render::ShadingMode activeMainMode = panes[activePaneIdx].shadingMode;
        const bool isObjDrag = !mainMin && !benchmarkMode && !quadView && !render::isRenderShadingMode(activeMainMode) &&
                               gizmo.isDragging() && !gizmo.isComponentDragging() && !gizmo.isSplineDragging() &&
                               !scene.hasActiveGenerators() && activeInstanceCount > 1u;
        if (isObjDrag) {
            std::vector<u32> movingSlots;
            const auto& selList = scene.selectedEntities();
            movingSlots.reserve(selList.size() * 2u);
            for (EntityId sid : selList) {
                if (!scene.isAlive(sid)) continue;
                // Collect selected root and its descendants
                std::vector<EntityId> stack{sid};
                while (!stack.empty()) {
                    EntityId cur = stack.back();
                    stack.pop_back();
                    const u32 s = scene.toDense(cur);
                    if (s < activeInstanceCount) movingSlots.push_back(s);
                    for (EntityId ch : scene.childrenOf(cur)) stack.push_back(ch);
                }
            }
            if (!movingSlots.empty() && movingSlots.size() * 2u < activeInstanceCount) {
                // Also mark touching/intersecting neighbors for coplanar depth ordering (AGENTS.md contract!)
                for (u32 ms : movingSlots) {
                    cpuInstances[ms].flagsAndMaterial |= kEntityDynamic;
                    dirtySlots.push_back(ms);
                }
                const ViewportCamera& ac = panes[activePaneIdx].cam;
                const bool camSame = (bgDragCacheActive && bgDragCachePane == activePaneIdx &&
                                      bgDragCacheMode == activeMainMode &&
                                      std::memcmp(&bgDragCacheViewProj, &ac.viewProjCameraRel(), sizeof(Mat4f)) == 0);
                if (!camSame) {
                    bgCacheMode         = render::TransformCacheMode::CaptureStationary;
                    bgDragCacheActive   = true;
                    bgDragCachePane     = activePaneIdx;
                    bgDragCacheMode     = activeMainMode;
                    bgDragCacheViewProj = ac.viewProjCameraRel();
                    fullUpload          = true;
                } else {
                    bgCacheMode = render::TransformCacheMode::ReuseStationary;
                }
            } else {
                bgDragCacheActive = false;
            }
        } else if (bgDragCacheActive) {
            // Retire cache cleanly at gesture end and clear kEntityDynamic flags
            bgDragCacheActive = false;
            for (u32 i = 0; i < activeInstanceCount; ++i) {
                if ((cpuInstances[i].flagsAndMaterial & kEntityDynamic) != 0u) {
                    cpuInstances[i].flagsAndMaterial &= ~kEntityDynamic;
                    dirtySlots.push_back(i);
                }
            }
            mainTargets.invalidateBgCache();
            for (auto& p : panes) p.targets.invalidateBgCache();
        }

        // P1-16: Cross-frame ShadingMode-keyed cache for world spline lines (0 CPU work during camera navigation!)
        const EntityId frameSplineOwner = syncSplineSelOwner();
        u64 splineSelHash = 14695981039346656037ull;
        for (u32 sv : splineSel.vertices) splineSelHash = (splineSelHash ^ (sv + 1u)) * 1099511628211ull;
        for (u32 ss : splineSel.segments) splineSelHash = (splineSelHash ^ ((ss + 1u) * 2654435761u)) * 1099511628211ull;
        const Vec3d curGpuOrig = scene.gpuOrigin();
        const bool worldLinesCacheFresh =
            worldLinesCache.valid && !splinePartialDragActive &&
            worldLinesCache.cadRev == scene.cadGeneratorRevision() &&
            worldLinesCache.structRev == scene.structureRevision() &&
            worldLinesCache.transRev == scene.transformRevision() &&
            worldLinesCache.visRev == scene.visibilityRevision() &&
            worldLinesCache.selRev == scene.selectionRevision() &&
            worldLinesCache.splineOwner == frameSplineOwner &&
            worldLinesCache.splineSelHash == splineSelHash &&
            worldLinesCache.gpuOrigin.x == curGpuOrig.x &&
            worldLinesCache.gpuOrigin.y == curGpuOrig.y &&
            worldLinesCache.gpuOrigin.z == curGpuOrig.z;
        if (!worldLinesCacheFresh) {
            worldLinesCache.byMode.clear();
            worldLinesCache.cadRev        = scene.cadGeneratorRevision();
            worldLinesCache.structRev     = scene.structureRevision();
            worldLinesCache.transRev      = scene.transformRevision();
            worldLinesCache.visRev        = scene.visibilityRevision();
            worldLinesCache.selRev        = scene.selectionRevision();
            worldLinesCache.splineOwner   = frameSplineOwner;
            worldLinesCache.splineSelHash = splineSelHash;
            worldLinesCache.gpuOrigin     = curGpuOrig;
            worldLinesCache.valid         = !splinePartialDragActive;
        }
        auto getWorldLinesForMode = [&](render::ShadingMode m) -> std::span<const render::WorldLineVertex> {
            if (benchmarkMode || m == render::ShadingMode::Off || !scene.hasCadGenerators()) return {};
            for (const auto& kv : worldLinesCache.byMode) {
                if (kv.first == m) return kv.second;
            }
            std::vector<render::WorldLineVertex> buf;
            collectWorldSplineLines(scene, curGpuOrig, m, frameSplineOwner, splineSel, buf);
            worldLinesCache.byMode.emplace_back(m, std::move(buf));
            return worldLinesCache.byMode.back().second;
        };

        // Resize all detached viewport render targets BEFORE opening the frame command list
        // (ViewportTargets::resize calls dx12.waitIdle() and destroys old GPU resources).
        for (auto& dw : detachedWindows) {
            if (!dw.win || !dw.win->isOpen() || dw.win->isMinimized() || dw.win->width() == 0 || dw.win->height() == 0) continue;
            const u32 dwW = dw.win->width();
            const u32 dwH = dw.win->height();
            if (!dw.quadView) {
                auto& dp = dw.panes[dw.activePaneIdx];
                if (dp.targets.width != dwW || dp.targets.height != dwH) dp.targets.resize(dx12, dwW, dwH);
            } else {
                if (dw.compositeTargets.width != dwW || dw.compositeTargets.height != dwH) {
                    dw.compositeTargets.resize(dx12, dwW, dwH);
                }
                const u32 hw = std::max(dwW / 2u, 1u);
                const u32 hh = std::max(dwH / 2u, 1u);
                const u32 qw[4] = {hw, dwW - hw, hw, dwW - hw};
                const u32 qh[4] = {hh, hh, dwH - hh, dwH - hh};
                for (u32 pi = 0; pi < 4; ++pi) {
                    auto& dp = dw.panes[pi];
                    if (dp.targets.width != qw[pi] || dp.targets.height != qh[pi]) dp.targets.resize(dx12, qw[pi], qh[pi]);
                }
            }
        }
        if ((hideUi || mainMin) && (!detachedWindows.empty() || !detachedToolWindows.empty())) {
            uiRenderer.beginFrame(std::max(mainWin.width(), 1u), std::max(mainWin.height(), 1u), uiState.effUiScale);
        }

        const u32 frameIdx = static_cast<u32>(frameCounter % gpu::kFramesInFlight);
        auto* cmd = dx12.beginFrameCommands(frameIdx);
        renderer.readCompletedReadbacks(frameIdx);

        if (!mainMin && !benchmarkMode && !exePlayerMode) {
            if (in.mouseInside && !editorUi.wantsMouse(yogaUi) && !mainViewportPressOwned && !gizmo.isDragging()) {
                const auto& pk = renderer.lastPick();
                scene.setHovered(pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid());
            } else {
                scene.setHovered(EntityId::invalid());
            }
        }

        renderer.syncInstances(cmd, frameIdx, cpuInstances, fullUpload, dirtySlots, &materials);
        renderer.syncLights(cmd, frameIdx, gpuLights);

        streamline.markSimulationEnd();
        streamline.markRenderSubmitStart();

        const f32 timeSec = static_cast<f32>(Clock::nowSeconds());

        // P0-03 + P1-15: Unified viewport render helper that handles empty-scene / skipped-DXR clear and post-DXR spline lines!
        auto renderPaneWithOptionalDxr = [&](render::ViewportTargets& dstT,
                                             const ViewportCamera& rCam,
                                             render::ShadingMode paneMode,
                                             bool wantDxr,
                                             u32 cursorX,
                                             u32 cursorY,
                                             bool writePickAndStats,
                                             render::RenderViewportOptions& rOpts,
                                             bool ptShowGrid,
                                             u32 ptViewportId) {
            rOpts.worldLines = getWorldLinesForMode(paneMode);
            const bool doDxr = wantDxr && activeInstanceCount > 0u;
            renderer.renderViewport(cmd,
                                    frameIdx,
                                    dstT,
                                    nullptr,
                                    rCam,
                                    scene.gpuOrigin(),
                                    activeInstanceCount,
                                    paneMode,
                                    uiState.enableHiZ,
                                    cursorX,
                                    cursorY,
                                    timeSec,
                                    uiState.enableAutoLod,
                                    &materials,
                                    doDxr,
                                    writePickAndStats,
                                    rOpts);
            if (doDxr) {
                render::PathTracerSettings ptCfg{};
                ptCfg.denoiser        = uiState.ptDenoiser;
                ptCfg.dlssQuality     = uiState.dlssQuality;
                ptCfg.sppPerFrame     = initialSpp;
                ptCfg.maxAccumSamples = (rtCamParams && rtCamParams->samples > 0u) ? rtCamParams->samples : 64u;
                ptCfg.maxBounces      = 4u;
                ptCfg.enableGround  = false;
                ptCfg.showGrid      = ptShowGrid;
                ptCfg.showWireframe = (paneMode == render::ShadingMode::RenderWire);
                ptCfg.showIsoparms  = (paneMode == render::ShadingMode::RenderIsoparms);
                ptCfg.enableAtrous  = true;
                ptCfg.envRevision   = materials.envRevision();
                const bool produced = pathTracer.render(cmd, frameIdx, dstT, renderer, scene, rCam, ptCfg, ptViewportId);
                if (!produced) {
                    const float clearBg[4] = {16.0f / 255.0f, 16.0f / 255.0f, 16.0f / 255.0f, 1.0f};
                    cmd->ClearRenderTargetView(dx12.rtvHeap().cpu(dstT.colorTex.rtvIndex), clearBg, 0, nullptr);
                }
                if (ptShowGrid && !rCam.isOrtho()) {
                    renderer.renderPerspectiveGuidesOverlay(cmd, frameIdx, dstT, scene.gpuOrigin(), produced);
                }
                if (!rOpts.worldLines.empty()) {
                    renderer.renderWorldLinesOverlay(cmd, frameIdx, dstT, rOpts.worldLines);
                }
            }
        };

        if (!mainMin) {
        const Vec4f apRectRender = panes[activePaneIdx].rectPx;
        const u32   apRenderW    = static_cast<u32>(std::max(1.0f, apRectRender.z - apRectRender.x));
        const u32   apRenderH    = static_cast<u32>(std::max(1.0f, apRectRender.w - apRectRender.y));
        const bool  useDirectMainTarget = (!quadView && apRenderW == mainWin.width() && apRenderH == mainWin.height());

        if (!useDirectMainTarget) {
            // Clear mainTargets.colorTex to exact Frame HTML #101010 before compositing #vp panes + #panel + #frame-curves
            const float clearBg[4] = {16.0f / 255.0f, 16.0f / 255.0f, 16.0f / 255.0f, 1.0f};
            cmd->ClearRenderTargetView(dx12.rtvHeap().cpu(mainTargets.colorTex.rtvIndex), clearBg, 0, nullptr);
        }

        render::RenderViewportOptions vpOpts{};
        vpOpts.hideGrid           = false;
        vpOpts.transformCacheMode = bgCacheMode;
        vpOpts.dpiScale           = uiState.osDpiScale;

        if (!quadView) {
            ViewportCamera& cam = panes[activePaneIdx].cam;
            render::ViewportTargets& dstTargets = useDirectMainTarget ? mainTargets : panes[activePaneIdx].targets;
            const f32 aspect = static_cast<f32>(dstTargets.width) / static_cast<f32>(std::max(dstTargets.height, 1u));
            cam.updateMatrices(aspect, scene.gpuOrigin());

            f32 lx = 0.0f, ly = 0.0f; u32 pw = 1, ph = 1;
            localMouseInPane(activePaneIdx, in.mouseX, in.mouseY, lx, ly, pw, ph);
            const u32 cursorX = static_cast<u32>(std::clamp(lx, 0.0f, static_cast<f32>(std::max(dstTargets.width, 1u) - 1u)));
            const u32 cursorY = static_cast<u32>(std::clamp(ly, 0.0f, static_cast<f32>(std::max(dstTargets.height, 1u) - 1u)));

            vpOpts.pickPaneTag = activePaneIdx;
            const render::ShadingMode paneMode = panes[activePaneIdx].shadingMode;
            const bool paneUseDxr = resolvePaneUseDxr(paneMode, true);
            renderPaneWithOptionalDxr(dstTargets,
                                      cam,
                                      paneMode,
                                      paneUseDxr,
                                      benchmarkMode ? (dstTargets.width / 2) : cursorX,
                                      benchmarkMode ? (dstTargets.height / 2) : cursorY,
                                      true,
                                      vpOpts,
                                      !hideUi,
                                      0u);

            if (!useDirectMainTarget) {
                render::VisBufRenderer::copyColorRegion(
                    cmd,
                    mainTargets.colorTex.resource.Get(),
                    static_cast<u32>(apRectRender.x),
                    static_cast<u32>(apRectRender.y),
                    dstTargets);
            }
        } else {
            // 4-Pane Quad-View: render all 4 cameras (Persp/Top/Right/Front) with independent per-pane ShadingMode + DXR!
            vpOpts.transformCacheMode = render::TransformCacheMode::None;
            for (u32 pi = 0; pi < 4; ++pi) {
                auto& p = panes[pi];
                if (p.targets.width == 0 || p.targets.height == 0) continue;
                const f32 aspect = static_cast<f32>(p.targets.width) / static_cast<f32>(p.targets.height);
                p.cam.updateMatrices(aspect, scene.gpuOrigin());

                f32 lx = 0.0f, ly = 0.0f; u32 pw = 1, ph = 1;
                localMouseInPane(pi, in.mouseX, in.mouseY, lx, ly, pw, ph);
                const u32 cx = static_cast<u32>(std::clamp(lx, 0.0f, static_cast<f32>(p.targets.width - 1)));
                const u32 cy = static_cast<u32>(std::clamp(ly, 0.0f, static_cast<f32>(p.targets.height - 1)));

                const bool isLookPane = (pi == activePaneIdx);
                vpOpts.hideGrid    = false;
                vpOpts.pickPaneTag = pi;
                const bool paneUseDxr = resolvePaneUseDxr(p.shadingMode, isLookPane);
                renderPaneWithOptionalDxr(p.targets,
                                          p.cam,
                                          p.shadingMode,
                                          paneUseDxr,
                                          cx,
                                          cy,
                                          pi == hoveredPaneIdx,
                                          vpOpts,
                                          !hideUi,
                                          pi + 1u);

                render::VisBufRenderer::copyColorRegion(
                    cmd,
                    mainTargets.colorTex.resource.Get(),
                    static_cast<u32>(p.rectPx.x),
                    static_cast<u32>(p.rectPx.y),
                    p.targets);
            }
        }

        // Composite 3D Gizmo + Component Overlay + Quad Dividers + Native Yoga/DirectWrite UI directly onto mainTargets.colorTex
        if (!hideUi) {
            uiRenderer.render(cmd, frameIdx, mainTargets.colorTex.resource.Get(),
                              dx12.rtvHeap().cpu(mainTargets.colorTex.rtvIndex), false);
        }
        {
            D3D12_TEXTURE_BARRIER preBlit[2]{
                gpu::Dx12Context::makeTextureBarrier(
                    mainTargets.colorTex.resource.Get(),
                    D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COPY,
                    D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_COPY_SOURCE,
                    D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                gpu::Dx12Context::makeTextureBarrier(
                    mainWin.currentBackBuffer(),
                    D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COPY,
                    D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_COPY_DEST,
                    D3D12_BARRIER_LAYOUT_PRESENT, D3D12_BARRIER_LAYOUT_COPY_DEST),
            };
            gpu::Dx12Context::emitBarriers(cmd, {}, preBlit);
            cmd->CopyResource(mainWin.currentBackBuffer(), mainTargets.colorTex.resource.Get());
            D3D12_TEXTURE_BARRIER postBlit[2]{
                gpu::Dx12Context::makeTextureBarrier(
                    mainTargets.colorTex.resource.Get(),
                    D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
                    D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                    D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                gpu::Dx12Context::makeTextureBarrier(
                    mainWin.currentBackBuffer(),
                    D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_NONE,
                    D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_NO_ACCESS,
                    D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_PRESENT),
            };
            gpu::Dx12Context::emitBarriers(cmd, {}, postBlit);
        }
        } // if (!mainMin)

        // Detached secondary OS viewports sharing the exact same DX12 device & command list
        // (independent Single/Quad layout, independent per-pane ShadingMode, full DXR Path Tracer, 3D Gizmo, Helpers & Marquee!)
        render::RenderViewportOptions detVpOpts{};
        for (auto& dw : detachedWindows) {
            if (!dw.win || !dw.win->isOpen() || dw.win->isMinimized() || dw.win->width() == 0 || dw.win->height() == 0) continue;
            const u32 dwW = dw.win->width();
            const u32 dwH = dw.win->height();
            const f32 dUiScale = dw.win->dpiScale() * userUiScale;
            detVpOpts.dpiScale = dw.win->dpiScale();

            if (!dw.quadView) {
                auto& dp = dw.panes[dw.activePaneIdx];
                const render::ShadingMode dMode = dp.shadingMode;
                const bool dwUseDxr = resolvePaneUseDxr(dMode, false);
                const f32 detAspect = static_cast<f32>(dwW) / static_cast<f32>(dwH);
                dp.cam.updateMatrices(detAspect, scene.gpuOrigin());
                renderPaneWithOptionalDxr(dp.targets,
                                          dp.cam,
                                          dMode,
                                          dwUseDxr,
                                          dwW / 2,
                                          dwH / 2,
                                          false,
                                          detVpOpts,
                                          true,
                                          100u + dw.windowId * 4u + dw.activePaneIdx);
                // Composite 3D Gizmo, Scene Helpers, Splines & Marquee onto dp.targets.colorTex!
                const Vec4f fullR{0.0f, 0.0f, static_cast<f32>(dwW), static_cast<f32>(dwH)};
                uiRenderer.beginSubPass(dwW, dwH, dUiScale);
                ui::EditorUi::emitViewportOverlays(uiRenderer, fullR, fullR, false, dw.gizmoDrawList, dw.componentOverlay,
                                                   dw.marqueeDragging, dw.marqueeRectPx, {}, dUiScale, &dw.boundsFlashOverlay, &dw.multiPaneOverlays);
                uiRenderer.render(cmd, frameIdx, dp.targets.colorTex.resource.Get(),
                                  dx12.rtvHeap().cpu(dp.targets.colorTex.rtvIndex), false);

                D3D12_TEXTURE_BARRIER preB[2]{
                    gpu::Dx12Context::makeTextureBarrier(
                        dp.targets.colorTex.resource.Get(),
                        D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COPY,
                        D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_COPY_SOURCE,
                        D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                    gpu::Dx12Context::makeTextureBarrier(
                        dw.win->currentBackBuffer(),
                        D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COPY,
                        D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_COPY_DEST,
                        D3D12_BARRIER_LAYOUT_PRESENT, D3D12_BARRIER_LAYOUT_COPY_DEST),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, preB);
                cmd->CopyResource(dw.win->currentBackBuffer(), dp.targets.colorTex.resource.Get());
                D3D12_TEXTURE_BARRIER postB[2]{
                    gpu::Dx12Context::makeTextureBarrier(
                        dp.targets.colorTex.resource.Get(),
                        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
                        D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                        D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                    gpu::Dx12Context::makeTextureBarrier(
                        dw.win->currentBackBuffer(),
                        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_NONE,
                        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_NO_ACCESS,
                        D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_PRESENT),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, postB);
            } else {
                const u32 hw = std::max(dwW / 2u, 1u);
                const u32 hh = std::max(dwH / 2u, 1u);
                const u32 qx[4] = {0, hw, 0, hw};
                const u32 qy[4] = {0, 0, hh, hh};
                const u32 qw[4] = {hw, dwW - hw, hw, dwW - hw};
                const u32 qh[4] = {hh, hh, dwH - hh, dwH - hh};
                for (u32 pi = 0; pi < 4; ++pi) {
                    auto& dp = dw.panes[pi];
                    const render::ShadingMode dMode = dp.shadingMode;
                    const bool dwUseDxr = resolvePaneUseDxr(dMode, false);
                    dp.cam.updateMatrices(static_cast<f32>(qw[pi]) / static_cast<f32>(std::max(qh[pi], 1u)), scene.gpuOrigin());
                    renderPaneWithOptionalDxr(dp.targets,
                                              dp.cam,
                                              dMode,
                                              dwUseDxr,
                                              qw[pi] / 2,
                                              qh[pi] / 2,
                                              false,
                                              detVpOpts,
                                              true,
                                              100u + dw.windowId * 4u + pi);
                    render::VisBufRenderer::copyColorRegion(cmd, dw.compositeTargets.colorTex.resource.Get(), qx[pi], qy[pi], dp.targets);
                }
                const Vec4f fullR{0.0f, 0.0f, static_cast<f32>(dwW), static_cast<f32>(dwH)};
                const Vec4f activeClip{
                    static_cast<f32>(qx[dw.activePaneIdx]), static_cast<f32>(qy[dw.activePaneIdx]),
                    static_cast<f32>(qx[dw.activePaneIdx] + qw[dw.activePaneIdx]), static_cast<f32>(qy[dw.activePaneIdx] + qh[dw.activePaneIdx])
                };
                uiRenderer.beginSubPass(dwW, dwH, dUiScale);
                ui::EditorUi::emitViewportOverlays(uiRenderer, fullR, activeClip, true, dw.gizmoDrawList, dw.componentOverlay,
                                                   dw.marqueeDragging, dw.marqueeRectPx, {}, dUiScale, &dw.boundsFlashOverlay, &dw.multiPaneOverlays);
                uiRenderer.render(cmd, frameIdx, dw.compositeTargets.colorTex.resource.Get(),
                                  dx12.rtvHeap().cpu(dw.compositeTargets.colorTex.rtvIndex), false);

                D3D12_TEXTURE_BARRIER preB[2]{
                    gpu::Dx12Context::makeTextureBarrier(
                        dw.compositeTargets.colorTex.resource.Get(),
                        D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_COPY,
                        D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_COPY_SOURCE,
                        D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_COPY_SOURCE),
                    gpu::Dx12Context::makeTextureBarrier(
                        dw.win->currentBackBuffer(),
                        D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_COPY,
                        D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_COPY_DEST,
                        D3D12_BARRIER_LAYOUT_PRESENT, D3D12_BARRIER_LAYOUT_COPY_DEST),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, preB);
                cmd->CopyResource(dw.win->currentBackBuffer(), dw.compositeTargets.colorTex.resource.Get());
                D3D12_TEXTURE_BARRIER postB[2]{
                    gpu::Dx12Context::makeTextureBarrier(
                        dw.compositeTargets.colorTex.resource.Get(),
                        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_RENDER_TARGET,
                        D3D12_BARRIER_ACCESS_COPY_SOURCE, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                        D3D12_BARRIER_LAYOUT_COPY_SOURCE, D3D12_BARRIER_LAYOUT_RENDER_TARGET),
                    gpu::Dx12Context::makeTextureBarrier(
                        dw.win->currentBackBuffer(),
                        D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_NONE,
                        D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_NO_ACCESS,
                        D3D12_BARRIER_LAYOUT_COPY_DEST, D3D12_BARRIER_LAYOUT_PRESENT),
                };
                gpu::Dx12Context::emitBarriers(cmd, {}, postB);
            }
        }

        // Detached OS Tool Windows (Doc, UV Editor, Scene Control, Help) rendered via shared UiRenderer sub-passes!
        // Defer host events until AFTER command submission & present so GPU buffer/mesh sync never runs mid-command-list!
        std::vector<ui::EditorHostEvent> pendingToolEvents;
        for (auto& tw : detachedToolWindows) {
            if (!tw.win || !tw.win->isOpen() || tw.win->isMinimized() || tw.win->width() == 0 || tw.win->height() == 0) continue;
            const u32 twW = tw.win->width();
            const u32 twH = tw.win->height();
            const f32 twScale = tw.win->dpiScale() * userUiScale;
            auto toRt = gpu::Dx12Context::makeTextureBarrier(
                tw.win->currentBackBuffer(),
                D3D12_BARRIER_SYNC_NONE, D3D12_BARRIER_SYNC_RENDER_TARGET,
                D3D12_BARRIER_ACCESS_NO_ACCESS, D3D12_BARRIER_ACCESS_RENDER_TARGET,
                D3D12_BARRIER_LAYOUT_PRESENT, D3D12_BARRIER_LAYOUT_RENDER_TARGET);
            gpu::Dx12Context::emitBarriers(cmd, {}, {&toRt, 1});

            uiRenderer.beginSubPass(twW, twH, twScale);
            const ui::EditorHostEvent twEv = editorUi.renderStandaloneToolWindow(
                tw.kind, uiRenderer, *tw.yoga, tw.win->input(), twW, twH, twScale,
                scene, cmdBus, materials, renderer.lastCullStats(), dx12.profiler(),
                dx12.caps().adapterName, uiState, assets.canonical, &compSel);
            tw.win->setCursor(editorUi.desiredStandaloneCursor());
            uiRenderer.render(cmd, frameIdx, tw.win->currentBackBuffer(), tw.win->currentRtv(), true);
            if (twEv != ui::EditorHostEvent::None) pendingToolEvents.push_back(twEv);
        }

        dx12.submitFrameCommands(frameIdx);
        streamline.markRenderSubmitEnd();
        streamline.markPresentStart();
        if (!mainMin) mainWin.present(uiState.vsync);
        streamline.markPresentEnd();
        for (auto& dw : detachedWindows) {
            if (dw.win && dw.win->isOpen() && !dw.win->isMinimized()) dw.win->present(false);
        }
        for (auto& tw : detachedToolWindows) {
            if (tw.win && tw.win->isOpen() && !tw.win->isMinimized()) tw.win->present(false);
        }

        // Execute deferred detached tool window events safely outside the GPU command list!
        for (const ui::EditorHostEvent twEv : pendingToolEvents) {
            if (twEv == ui::EditorHostEvent::UvMeshEdited) {
                const u32 mi = editorUi.lastUvEditedMeshIndex();
                CanonicalMesh beforeUv{};
                if (mi < assets.canonical.size() && editorUi.takeUvBeforeSnapshot(beforeUv)) {
                    commitMeshMutationWithUndo(mi, std::move(beforeUv), "Edit UV");
                }
            } else if (twEv == ui::EditorHostEvent::UvSmartUnwrap)        performUvProjection(uv_tools::UvProjectionKind::SmartUnwrap);
            else if (twEv == ui::EditorHostEvent::UvProjectBox)           performUvProjection(uv_tools::UvProjectionKind::Box);
            else if (twEv == ui::EditorHostEvent::UvProjectPlanar)        performUvProjection(uv_tools::UvProjectionKind::PlanarBestFit);
            else if (twEv == ui::EditorHostEvent::UvProjectCylindrical)   performUvProjection(uv_tools::UvProjectionKind::Cylindrical);
            else if (twEv == ui::EditorHostEvent::UvProjectSpherical)     performUvProjection(uv_tools::UvProjectionKind::Spherical);
            else if (twEv == ui::EditorHostEvent::UvExportTemplatePng) {
                const EntityId sel = scene.selectedEntity();
                if (sel.isValid() && scene.isAlive(sel)) {
                    const u32 mi = scene.meshIndices()[scene.toDense(sel)];
                    if (mi < assets.canonical.size()) {
                        std::filesystem::path chosen;
                        if (gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, L"uv_template.png")) {
                            if (lowerExtension(chosen) != ".png") chosen.replace_extension(".png");
                            std::vector<u8> rgba;
                            const bool ok = uv_tools::renderUvTemplateRgba(assets.canonical[mi], 1024u, 1024u, rgba, false) &&
                                            render::VisBufRenderer::saveRgbaToPngFile(chosen, 1024u, 1024u, rgba);
                            statusBanner = ok ? ("Exported 1024x1024 UV template: " + pathToUtf8(chosen.filename())) : "UV template export failed";
                            editorUi.showToast(statusBanner);
                        }
                    }
                }
            }
            else if (twEv == ui::EditorHostEvent::CycleDlssMode)          cycleDlssMode();
            else if (twEv == ui::EditorHostEvent::ToggleQuadView)         { quadView = !quadView; updatePaneRects(); }
            else if (twEv == ui::EditorHostEvent::ToggleHiZ)              uiState.enableHiZ = !uiState.enableHiZ;
            else if (twEv == ui::EditorHostEvent::ToggleAutoLod)          uiState.enableAutoLod = !uiState.enableAutoLod;
            else if (twEv == ui::EditorHostEvent::ToggleVsync)            uiState.vsync = !uiState.vsync;
            else if (twEv == ui::EditorHostEvent::Populate10k)            { populateStressScene(scene, assets, renderer, 10000, jobs); if (pathTracer.isSupported()) dxrBlasDirty = true; for (auto& p : panes) p.cam.resetSurfaceMemory(); editorUi.resetForNewScene(); }
            else if (twEv == ui::EditorHostEvent::Populate100k)           { populateStressScene(scene, assets, renderer, 100000, jobs); if (pathTracer.isSupported()) dxrBlasDirty = true; for (auto& p : panes) p.cam.resetSurfaceMemory(); editorUi.resetForNewScene(); }
            else if (twEv == ui::EditorHostEvent::Populate500k)           { populateStressScene(scene, assets, renderer, 500000, jobs); if (pathTracer.isSupported()) dxrBlasDirty = true; for (auto& p : panes) p.cam.resetSurfaceMemory(); editorUi.resetForNewScene(); }
        }

        const f64 cpuMs = Clock::nowMs() - frameStartMs;
        if (benchmarkMode && frameCounter >= 15) {
            benchGpuSum += dx12.profiler().totalGpuMs();
            benchCpuSum += cpuMs;
            ++benchSamples;
        }

        ++frameCounter;
        const u32 standaloneShotFrames = hasExplicitFrames ? std::max(benchmarkFrames, 1u) : 4u;
        if (!benchmarkMode && !screenshotPath.empty() && frameCounter >= standaloneShotFrames) {
            dx12.waitIdle();
            auto rgba = renderer.readbackColorRgbaSync(mainTargets);
            if (lowerExtension(screenshotPath) == ".png") {
                render::VisBufRenderer::saveRgbaToPngFile(screenshotPath, mainTargets.width, mainTargets.height, rgba);
            } else {
                writeBmpRgba(screenshotPath, mainTargets.width, mainTargets.height, rgba);
            }
            std::printf("Saved screenshot: %s\n", pathToUtf8(screenshotPath).c_str());
            break;
        }
        if (benchmarkMode && frameCounter >= benchmarkFrames) {
            dx12.waitIdle();
            renderer.readCompletedReadbacks(frameIdx);
            const auto& stats = renderer.lastCullStats();
            const f64 avgGpu = benchSamples > 0 ? benchGpuSum / benchSamples : 0.0;
            const f64 avgCpu = benchSamples > 0 ? benchCpuSum / benchSamples : 0.0;
            std::printf("\n=== FRAME NATIVE DX12 BENCHMARK (%u OBJECTS / %u INSTANCES @ %ux%u) ===\n",
                        scene.count(), activeInstanceCount, mainWin.width(), mainWin.height());
            std::printf("Adapter:         %s\n", dx12.caps().adapterName.c_str());
            std::printf("Avg GPU frame:   %.3f ms (%.1f GPU FPS)\n", avgGpu, avgGpu > 1e-3 ? 1000.0 / avgGpu : 0.0);
            std::printf("Avg CPU submit:  %.3f ms\n", avgCpu);
            std::printf("Drawn instances: %u (P1=%u, P2=%u, OccludedRetest=%u) | VisMeshlets=%u\n",
                        stats.pass1Instances + stats.pass2Instances,
                        stats.pass1Instances,
                        stats.pass2Instances,
                        stats.occludedRetested,
                        stats.totalVisMeshlets);
            for (const auto& pt : dx12.profiler().timings()) {
                std::printf("  %-14s %.3f ms\n", pt.name, pt.ms);
            }
            if (pathTracer.status().dxrActive) {
                const auto& st = pathTracer.status();
                std::printf("DXR PathTracer:  %s | %ux%u -> %ux%u | %u spp | Streamline: %s\n",
                            st.activeDenoiserLabel.c_str(), st.renderWidth, st.renderHeight,
                            st.outputWidth, st.outputHeight, st.accumulatedSpp,
                            streamline.caps().statusSummary.c_str());
            }
            if (benchmarkOps && scene.count() > 0u) {
                const u32 origCount = scene.count();
                const f64 tSel0 = Clock::nowMs();
                scene.setSelection(scene.entityIds());
                const f64 selectAllMs = Clock::nowMs() - tSel0;

                std::vector<u32> opDirty;
                const bool selFullUp = scene.syncGpuInstances(panes[activePaneIdx].cam.positionWorld(), jobs, cpuInstances, opDirty);

                editor::GizmoDrawList tmpGizmo{}, tmpFlash{};
                const Vec4f apR = panes[activePaneIdx].rectPx;
                const u32   apW = static_cast<u32>(std::max(1.0f, apR.z - apR.x));
                const u32   apH = static_cast<u32>(std::max(1.0f, apR.w - apR.y));
                const f64 tGiz0 = Clock::nowMs();
                gizmo.buildDrawList(scene, panes[activePaneIdx].cam, apW, apH, uiState.effUiScale, tmpGizmo);
                const f64 gizmoFirstMs = Clock::nowMs() - tGiz0;

                tmpGizmo.clear();
                const f64 tGiz1 = Clock::nowMs();
                gizmo.buildDrawList(scene, panes[activePaneIdx].cam, apW, apH, uiState.effUiScale, tmpGizmo);
                const f64 gizmoCachedMs = Clock::nowMs() - tGiz1;

                const f64 tFl0 = Clock::nowMs();
                appendSelectionBoundsFlashForPane(scene, assets, panes[activePaneIdx].cam, apR, uiState.effUiScale, 255u, tmpFlash);
                const f64 flashFirstMs = Clock::nowMs() - tFl0;

                tmpFlash.clear();
                const f64 tFl1 = Clock::nowMs();
                appendSelectionBoundsFlashForPane(scene, assets, panes[activePaneIdx].cam, apR, uiState.effUiScale, 255u, tmpFlash);
                const f64 flashCachedMs = Clock::nowMs() - tFl1;

                const f64 tDel0 = Clock::nowMs();
                auto delRes = cmdBus.dispatch("scene.deleteSelected");
                const f64 deleteAllMs = Clock::nowMs() - tDel0;

                std::printf("OpsBenchmark:    SelectAll(%u)=%.3f ms (gpuFull=%u, dirty=%zu) | GizmoFirst=%.3f ms | GizmoCached=%.3f ms | FlashFirst=%.3f ms | FlashCached=%.3f ms | DeleteAll=%.3f ms (ok=%u, rem=%u)\n",
                            origCount, selectAllMs, selFullUp ? 1u : 0u, opDirty.size(),
                            gizmoFirstMs, gizmoCachedMs, flashFirstMs, flashCachedMs,
                            deleteAllMs, delRes.ok ? 1u : 0u, scene.count());
            }
            if (!screenshotPath.empty()) {
                auto rgba = renderer.readbackColorRgbaSync(mainTargets);
                if (lowerExtension(screenshotPath) == ".png") {
                    render::VisBufRenderer::saveRgbaToPngFile(screenshotPath, mainTargets.width, mainTargets.height, rgba);
                } else {
                    writeBmpRgba(screenshotPath, mainTargets.width, mainTargets.height, rgba);
                }
                std::printf("Saved screenshot: %s\n", pathToUtf8(screenshotPath).c_str());
            }
            break;
        }
    }

    mainWin.setGeometryCallback(nullptr);
    sceneControlHost.shutdown();
    shaderPrecompiler.stop();
    dx12.waitIdle();
    for (auto& p : panes) p.targets.destroy(dx12);
    for (auto& dw : detachedWindows) {
        for (u32 pi = 0; pi < 4; ++pi) {
            pathTracer.freeViewport(100u + dw.windowId * 4u + pi);
            dw.panes[pi].targets.destroy(dx12);
        }
        dw.compositeTargets.destroy(dx12);
        if (dw.win) dw.win->destroy();
    }
    detachedWindows.clear();
    for (auto& tw : detachedToolWindows) {
        if (tw.win) tw.win->destroy();
    }
    detachedToolWindows.clear();
    quadPatchSolver.shutdown();
    gpuSplineGen.shutdown();
    pathTracer.shutdown();
    mainTargets.destroy(dx12);
    uiRenderer.shutdown();
    materials.shutdown();
    renderer.shutdown();
    mainWin.destroy();
    dx12.shutdown();
    streamline.shutdown();
    return 0;
}

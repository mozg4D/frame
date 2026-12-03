#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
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
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/uv_tools.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "io/extra_io.hpp"
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/step_io.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/gpu_spline_patch.hpp"
#include "render/material_system.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include "ui/editor_ui.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/yoga_ui.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

FRAME_EXPORT_DX12_AGILITY_SDK()

namespace {

using namespace frame;

struct SceneAssets {
    std::vector<CanonicalMesh>    canonical;
    std::vector<MeshletizedMesh>  meshlets;
    std::vector<BoundingSphere4f> spheres;

    void clear() {
        canonical.clear();
        meshlets.clear();
        spheres.clear();
    }

    u32 addMesh(CanonicalMesh cm) {
        const u32 idx = static_cast<u32>(canonical.size());
        spheres.push_back(cm.sphere);
        meshlets.push_back(buildMeshlets(cm));
        canonical.push_back(std::move(cm));
        return idx;
    }

    void rebuildMesh(u32 idx) {
        if (idx >= canonical.size()) return;
        spheres[idx]  = canonical[idx].sphere;
        meshlets[idx] = buildMeshlets(canonical[idx]);
    }
};

struct ViewportPane {
    ViewportCamera          cam;
    render::ViewportTargets targets;
    Vec4f                   rectPx{};
};

std::string lowerExtension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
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
                if (wx * wx + wz * wz < 240.0) continue;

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
    for (auto& l : dl.lines) { l.p0.x += ox; l.p0.y += oy; l.p1.x += ox; l.p1.y += oy; }
    for (auto& t : dl.tris)  { t.a.x += ox; t.a.y += oy; t.b.x += ox; t.b.y += oy; t.c.x += ox; t.c.y += oy; }
    for (auto& q : dl.quads) { q.centerPx.x += ox; q.centerPx.y += oy; }
}

bool computeSelectionOrSceneBounds(const SceneStore& scene, Aabb3f& outBox) {
    outBox = {};
    bool any = false;
    auto expandSlot = [&](u32 slot) {
        if (scene.meshIndices()[slot] == kInvalidU32) return;
        const auto& ls = scene.localSpheres()[slot];
        const Mat4d& w = scene.worldTransforms()[slot];
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f32 r = static_cast<f32>(std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 0.25));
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
        cam.frameBounds({c.x, c.y, c.z}, std::max(box.radius() * 1.45f, 0.5f));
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
            p.cam.frameBounds({c.x, c.y, c.z}, std::max(box.radius() * 1.45f, 0.5f));
        } else if (p.cam.isOrtho()) {
            p.cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
        } else {
            p.cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
        }
    }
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
                           editor::GizmoDrawList& out) {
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

    if (mode == mesh_edit::EditMode::Polygon) {
        const u32 fillCol = packRgba8(58, 198, 255, 112);
        const u32 edgeCol = packRgba8(102, 228, 255, 245);
        for (u32 ti : sel.faces) {
            if (static_cast<size_t>(ti) * 3u + 2u >= cm.indices.size()) continue;
            Vec2f p0{}, p1{}, p2{};
            if (projLocal(cm.positions[cm.indices[ti * 3 + 0]], p0) &&
                projLocal(cm.positions[cm.indices[ti * 3 + 1]], p1) &&
                projLocal(cm.positions[cm.indices[ti * 3 + 2]], p2)) {
                out.tris.push_back({p0, p1, p2, fillCol});
                out.lines.push_back({p0, p1, 1.8f * uiScale, edgeCol});
                out.lines.push_back({p1, p2, 1.8f * uiScale, edgeCol});
                out.lines.push_back({p2, p0, 1.8f * uiScale, edgeCol});
            }
        }
    } else if (mode == mesh_edit::EditMode::Edge) {
        const u32 edgeCol = packRgba8(84, 230, 255, 255);
        for (const auto& e : sel.edges) {
            if (e.a >= topo.logicalPositions.size() || e.b >= topo.logicalPositions.size()) continue;
            Vec2f p0{}, p1{};
            if (projLocal(topo.logicalPositions[e.a], p0) && projLocal(topo.logicalPositions[e.b], p1)) {
                out.lines.push_back({p0, p1, 2.8f * uiScale, edgeCol});
            }
        }
    } else if (mode == mesh_edit::EditMode::Vertex) {
        const u32 baseDotFill = packRgba8(190, 206, 224, 185);
        const u32 baseDotEdge = packRgba8(18, 22, 30, 220);
        const u32 selDotFill  = packRgba8(88, 232, 255, 255);
        const u32 selDotEdge  = packRgba8(12, 30, 44, 255);

        if (topo.logicalPositions.size() <= 2500u) {
            for (u32 v = 0; v < topo.logicalPositions.size(); ++v) {
                Vec2f px{};
                if (projLocal(topo.logicalPositions[v], px)) {
                    out.quads.push_back({px, 2.6f * uiScale, 1.0f, 1.0f, baseDotFill, baseDotEdge});
                }
            }
        }
        for (u32 v : sel.vertices) {
            if (v >= topo.logicalPositions.size()) continue;
            Vec2f px{};
            if (projLocal(topo.logicalPositions[v], px)) {
                out.quads.push_back({px, 4.4f * uiScale, 1.2f, 1.3f, selDotFill, selDotEdge});
            }
        }
    }

    // Soft Selection falloff heatmap dots (warm yellow -> orange -> red by geodesic weight!)
    if (softSel && softRadius > 1e-5f && !sel.empty(mode) && topo.logicalPositions.size() <= 6000u) {
        const auto seeds = sel.affectedLogicalVertices(cm, topo, mode);
        if (!seeds.empty()) {
            const auto weights = mesh_edit::computeSoftSelectionWeights(topo, seeds, softRadius);
            for (u32 v = 0; v < weights.size(); ++v) {
                const f32 w = weights[v];
                if (w <= 0.02f || w >= 0.995f) continue;
                Vec2f px{};
                if (projLocal(topo.logicalPositions[v], px)) {
                    const u8 r = static_cast<u8>(std::clamp<int>(static_cast<int>(180 + w * 75), 0, 255));
                    const u8 g = static_cast<u8>(std::clamp<int>(static_cast<int>(64 + w * 186), 0, 255));
                    const u8 b = static_cast<u8>(std::clamp<int>(static_cast<int>(30 + (1.0f - w) * 40), 0, 255));
                    out.quads.push_back({px, (2.4f + w * 2.0f) * uiScale, 2.0f, 1.0f, packRgba8(r, g, b, 230), packRgba8(24, 16, 10, 210)});
                }
            }
        }
    }
}

void appendSplineAndMotionOverlays(const SceneStore& scene,
                                   EntityId splineSelOwner,
                                   const spline_edit::SplineSelection& splineSel,
                                   const ViewportCamera& cam,
                                   u32 paneW,
                                   u32 paneH,
                                   f32 uiScale,
                                   editor::GizmoDrawList& out) {
    // 1. Render all visible editable Spline / ParamSpline / SplinePatch curves, vertices & Bezier handles (0 cost on 500k plain scenes!)
    if (scene.hasCadGenerators()) {
        const u32 n = scene.count();
        std::vector<Vec3d> curvePts;
        for (u32 slot = 0; slot < n; ++slot) {
            const EntityKind ek = scene.kinds()[slot];
            if (ek != EntityKind::Spline && ek != EntityKind::ParamSpline && ek != EntityKind::SplinePatch) continue;
            if (!scene.isSlotVisibleEffective(slot)) continue;
            const EntityId eid = scene.entityIds()[slot];
            const SplineNodeData* sd = scene.splineData(eid);
            if (!sd || sd->cage.vertices.empty()) continue;

            const bool isActiveOwner = (eid == splineSelOwner);
            const bool isSelected    = (scene.flags()[slot] & kEntitySelected) != 0;
            // Unselected SplinePatches & child splines of enabled CAD surface builders already render their GPU Isoparms (zero CPU cost!)
            if (ek == EntityKind::SplinePatch && !isSelected && !isActiveOwner) continue;
            if (!isSelected && !isActiveOwner) {
                const u32 pSlot = scene.parentSlots()[slot];
                if (pSlot != kInvalidU32) {
                    const EntityKind pk = scene.kinds()[pSlot];
                    if ((pk == EntityKind::SplinePatch || pk == EntityKind::Extrude || pk == EntityKind::Lathe || pk == EntityKind::Sweep) &&
                        (scene.flags()[pSlot] & kEntityEnabled) != 0 && (scene.flags()[pSlot] & kEntitySelected) == 0) {
                        continue;
                    }
                }
            }
            const Mat4d& world = scene.worldTransforms()[slot];

            auto projW = [&](Vec3d lp, Vec2f& outPx) -> bool {
                return cam.projectWorldToScreen(world.transformPoint(lp), paneW, paneH, outPx);
            };

            const u32 curveCol    = isSelected ? packRgba8(74, 214, 255, 240) : packRgba8(64, 158, 212, 185);
            const u32 selSegCol   = packRgba8(255, 224, 92, 255);
            const u32 handleLine  = packRgba8(248, 174, 72, 215);
            const u32 handleKnob  = packRgba8(255, 198, 86, 255);
            const u32 activeKnob  = packRgba8(255, 244, 152, 255);

            // Cubic curve segments
            for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                const bool segSel = isActiveOwner &&
                    std::binary_search(splineSel.segments.begin(), splineSel.segments.end(), si);
                curvePts.clear();
                spline_edit::sampleSegment(sd->cage, si, 14u, curvePts);
                const f32 thick = (segSel ? 3.0f : (isSelected ? 2.1f : 1.5f)) * uiScale;
                const u32 col   = segSel ? selSegCol : curveCol;
                for (size_t k = 0; k + 1 < curvePts.size(); ++k) {
                    Vec2f p0{}, p1{};
                    if (projW(curvePts[k], p0) && projW(curvePts[k + 1], p1)) {
                        out.lines.push_back({p0, p1, thick, col});
                    }
                }
            }

            // Control vertices & Bezier handles when spline is selected
            if (isSelected || isActiveOwner) {
                for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                    const auto& s = sd->cage.segments[si];
                    if (s.a >= sd->cage.vertices.size() || s.b >= sd->cage.vertices.size()) continue;
                    auto drawHandle = [&](u32 vIdx, Vec3d relH, bool isStart) {
                        if (dot(relH, relH) < 1e-12) return;
                        const bool vSel = isActiveOwner &&
                            (std::binary_search(splineSel.vertices.begin(), splineSel.vertices.end(), vIdx) ||
                             (splineSel.activeHandle.segIdx == si && splineSel.activeHandle.isStart == isStart));
                        if (!vSel && sd->cage.vertices.size() > 16) return;
                        Vec2f vp{}, hp{};
                        if (projW(sd->cage.vertices[vIdx].pos, vp) && projW(sd->cage.vertices[vIdx].pos + relH, hp)) {
                            out.lines.push_back({vp, hp, 1.3f * uiScale, handleLine});
                            const bool isActH = isActiveOwner && splineSel.activeHandle.segIdx == si && splineSel.activeHandle.isStart == isStart;
                            out.quads.push_back({hp, (isActH ? 4.4f : 3.4f) * uiScale, 4.0f * uiScale, 1.0f,
                                                 isActH ? activeKnob : handleKnob, packRgba8(24, 18, 10, 230)});
                        }
                    };
                    drawHandle(s.a, s.ha, true);
                    drawHandle(s.b, s.hb, false);
                }

                for (u32 vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                    Vec2f vp{};
                    if (!projW(sd->cage.vertices[vi].pos, vp)) continue;
                    const bool vSel = isActiveOwner &&
                        std::binary_search(splineSel.vertices.begin(), splineSel.vertices.end(), vi);
                    out.quads.push_back({
                        vp, (vSel ? 4.5f : 3.2f) * uiScale, 1.0f, 1.2f,
                        vSel ? packRgba8(255, 226, 96, 255) : packRgba8(96, 224, 255, 235),
                        packRgba8(14, 22, 32, 240)
                    });
                }
            }
        }
    }

    // 2. Render 3D Position Motion Path + Keyframe diamonds for selected animated entity
    if (scene.animation().hasTracks()) {
        const EntityId sel = scene.selectedEntity();
        std::vector<Vec3d> pathPts, keyPts;
        if (sel.isValid() && scene.animation().sampleEntityMotionPath(scene, sel, 72u, pathPts, keyPts)) {
            const u32 pathCol = packRgba8(255, 186, 72, 215);
            for (size_t i = 0; i + 1 < pathPts.size(); ++i) {
                Vec2f p0{}, p1{};
                if (cam.projectWorldToScreen(pathPts[i], paneW, paneH, p0) &&
                    cam.projectWorldToScreen(pathPts[i + 1], paneW, paneH, p1)) {
                    out.lines.push_back({p0, p1, 1.8f * uiScale, pathCol});
                }
            }
            for (const Vec3d& kp : keyPts) {
                Vec2f px{};
                if (cam.projectWorldToScreen(kp, paneW, paneH, px)) {
                    out.quads.push_back({px, 4.0f * uiScale, 1.2f, 1.2f,
                                         packRgba8(255, 222, 92, 255), packRgba8(36, 24, 8, 240)});
                }
            }
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    u32  initialCount    = 500000;
    bool enableDebugGpu  = false;
    bool benchmarkMode   = false;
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
    bool initialCurves   = false;
    bool initialUv       = false;
    bool initialControl  = false;
    bool initialDoc      = false;
    bool initialHelp     = false;
    ui::PanelTab initialTab = ui::PanelTab::Objects;
    u32  initialSpp      = 1;
    u32  benchmarkFrames = 90;
    ViewKind initialViewKind = ViewKind::Perspective;
    gpu::DlssQuality initialDlssQuality = gpu::DlssQuality::Quality;
    render::PathTracerDenoiser initialDenoiser = render::PathTracerDenoiser::AutoDlssRR;
    std::filesystem::path screenshotPath;
    std::filesystem::path openFilePath;
    std::filesystem::path mergeFilePath;
    std::filesystem::path aiScriptPath;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--debug-gpu") enableDebugGpu = true;
        else if (arg == "--benchmark") benchmarkMode = true;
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
        else if (arg == "--tab=shd")   initialTab = ui::PanelTab::Shaders;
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
            benchmarkFrames = static_cast<u32>(std::strtoul(std::string(arg.substr(9)).c_str(), nullptr, 10));
        } else if (arg.starts_with("--screenshot=")) {
            screenshotPath = std::filesystem::path(arg.substr(13));
        } else if (arg.starts_with("--open=")) {
            openFilePath = std::filesystem::path(arg.substr(7));
        } else if (arg.starts_with("--merge=")) {
            mergeFilePath = std::filesystem::path(arg.substr(8));
        } else if (arg.starts_with("--ai-script=")) {
            aiScriptPath = std::filesystem::path(arg.substr(12));
        }
    }

    gpu::Win32Window::initProcessDpiAwareness();

    wchar_t exePathBuf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
    const std::filesystem::path exeDir    = std::filesystem::path(exePathBuf).parent_path();
    const std::filesystem::path shaderDir = exeDir / "shaders";

    JobSystem jobs;
    std::printf("[FrameNative] JobSystem ready with %u threads | Shaders: %s\n",
                jobs.threadCount(), shaderDir.string().c_str());

    // Initialize NVIDIA Streamline BEFORE DXGI/D3D12 creation (safe runtime fallback on non-RTX GPUs!)
    gpu::StreamlineBridge streamline;
    streamline.initEarly(exeDir);

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions dxOpts{};
    dxOpts.enableDebugLayer = enableDebugGpu;
    dxOpts.streamline       = &streamline;
    if (!dx12.init(dxOpts)) return 1;

    gpu::Win32Window mainWin;
    if (!mainWin.create(dx12, L"Frame Native — DX12 Core Editor & DXR Path Tracer", 1440, 860, true, true)) {
        std::fprintf(stderr, "Failed to create main Win32 window\n");
        return 1;
    }

    render::VisBufRenderer renderer;
    renderer.init(dx12, shaderDir);

    render::DxrPathTracer pathTracer;
    pathTracer.init(dx12, shaderDir);

    render::Dx12SplinePatchGenerator gpuSplineGen;
    const bool gpuSplineReady = gpuSplineGen.init(dx12, shaderDir);
    SceneStore::GpuSplinePatchFn gpuPatchFn;
    if (gpuSplineReady) {
        gpuPatchFn = [&gpuSplineGen](const SplineCageData& cage, const SplinePatchOptions& opts, CanonicalMesh& outMesh) -> bool {
            return gpuSplineGen.evaluateCageOnGpu(cage, opts, 1.0f, outMesh);
        };
    }

    render::MaterialSystem materials;
    materials.init(dx12);

    ui::UiRenderer uiRenderer;
    uiRenderer.init(dx12, shaderDir);
    ui::YogaUiContext yogaUi;
    ui::EditorUi      editorUi;

    SceneStore             scene;
    SceneClipboard         clipboard;
    SceneAssets            assets;
    editor::CommandBus     cmdBus;
    editor::TransformGizmo gizmo;
    editor::ClickStackPicker stackPicker;
    editor::GizmoDrawList  gizmoDrawList;
    editor::GizmoDrawList  componentOverlay;

    editor::registerCoreSceneCommands(cmdBus, scene, &clipboard);

    // 4-Pane Quad-View + Single-View state matching Frame HTML (TL=Persp, TR=Top, BL=Right, BR=Front)
    std::array<ViewportPane, 4> panes;
    panes[0].cam.setViewKind(initialViewKind);
    panes[1].cam.setViewKind(ViewKind::Top);
    panes[2].cam.setViewKind(ViewKind::Right);
    panes[3].cam.setViewKind(ViewKind::Front);

    bool quadView       = initialQuad;
    u32  activePaneIdx  = 0;
    u32  hoveredPaneIdx = 0;

    CameraPoseSnapshot prePanPose{};
    bool               prePanPoseValid = false;
    f64                panSurfaceDepth = -1.0;

    // Component Modeling Mode state (Object / Vertex / Edge / Polygon) + Interactive Spline Editing
    mesh_edit::EditMode            editMode        = mesh_edit::EditMode::Object;
    mesh_edit::ComponentSelection  compSel{};
    mesh_edit::LogicalMeshTopology compTopo{};
    u32                            compTopoMeshIdx = kInvalidU32;
    bool                           compTopoDirty   = true;
    bool                           gpuMeshesDirty  = false;

    spline_edit::SplineSelection   splineSel{};
    EntityId                       splineSelOwner  = EntityId::invalid();

    auto syncSplineSelOwner = [&]() -> EntityId {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) {
            if (splineSelOwner.isValid()) { splineSel.clear(); splineSelOwner = EntityId::invalid(); }
            return EntityId::invalid();
        }
        const EntityKind ek = scene.kinds()[scene.toDense(sel)];
        if ((ek != EntityKind::Spline && ek != EntityKind::SplinePatch) || !scene.splineData(sel)) {
            if (splineSelOwner.isValid()) {
                splineSel.clear();
                splineSelOwner = EntityId::invalid();
            }
            return EntityId::invalid();
        }
        if (splineSelOwner != sel) {
            splineSel.clear();
            splineSelOwner = sel;
        }
        return sel;
    };

    std::filesystem::path currentFilePath = openFilePath;
    std::string statusBanner;

    auto syncGpuMeshes = [&]() {
        if (assets.meshlets.empty()) buildDefaultPrimitiveAssets(assets);
        renderer.uploadMeshes(assets.meshlets);
        if (pathTracer.isSupported()) {
            const size_t mc = assets.meshlets.size();
            auto allowUpdate = std::make_unique<bool[]>(mc);
            std::fill_n(allowUpdate.get(), mc, false);
            for (u32 s = 0; s < scene.count(); ++s) {
                const EntityId eid = scene.entityIds()[s];
                const u32 mi = scene.meshIndices()[s];
                if (mi < mc && (scene.morphTag(eid) || scene.physicsTag(eid))) {
                    allowUpdate[mi] = true;
                }
            }
            pathTracer.syncMeshes(assets.meshlets, renderer, std::span<const bool>(allowUpdate.get(), mc));
        }
        gpuMeshesDirty = false;
    };

    auto updateWindowTitle = [&]() {
        if (currentFilePath.empty()) {
            mainWin.setTitle(L"Frame Native — Untitled");
        } else {
            mainWin.setTitle(L"Frame Native — " + currentFilePath.filename().wstring());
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
        if (compTopoDirty || compTopoMeshIdx != mIdx) {
            compTopo = mesh_edit::LogicalMeshTopology::build(assets.canonical[mIdx]);
            if (compTopoMeshIdx != mIdx) {
                compSel.clear();
                compSel.meshIndex = mIdx;
            }
            compTopoMeshIdx = mIdx;
            compTopoDirty   = false;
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

    auto commitMeshMutationWithUndo = [&](u32 meshIdx, CanonicalMesh beforeMesh, const std::string& label) {
        if (meshIdx >= assets.canonical.size()) return;
        assets.rebuildMesh(meshIdx);
        for (u32 s = 0; s < scene.count(); ++s) {
            if (scene.meshIndices()[s] == meshIdx) {
                scene.setMeshIndex(scene.entityIds()[s], meshIdx, assets.spheres[meshIdx]);
            }
        }
        compTopoDirty  = true;
        gpuMeshesDirty = true;

        CanonicalMesh afterMesh = assets.canonical[meshIdx];
        const u64 estBytes = (beforeMesh.positions.size() + afterMesh.positions.size()) * sizeof(Vec3f) +
                             (beforeMesh.indices.size() + afterMesh.indices.size()) * sizeof(u32) + 512u;

        HistoryEntry he{};
        he.label = label;
        HistoryCustomOp op{};
        op.approxBytes = estBytes;
        op.undoFn = [&applyMeshMutation, &compSel, meshIdx, b = std::move(beforeMesh)]() mutable {
            compSel.clear();
            applyMeshMutation(meshIdx, b);
        };
        op.redoFn = [&applyMeshMutation, &compSel, meshIdx, a = std::move(afterMesh)]() mutable {
            compSel.clear();
            applyMeshMutation(meshIdx, a);
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
    };

    auto clearToNewScene = [&]() {
        scene.clear();
        materials.clearTextures();
        buildDefaultPrimitiveAssets(assets);
        syncGpuMeshes();
        compSel.clear();
        compTopoDirty = true;
        editMode = mesh_edit::EditMode::Object;
        currentFilePath.clear();
        updateWindowTitle();
        editorUi.resetForNewScene();
        stackPicker.reset();
        for (auto& p : panes) p.cam.resetSurfaceMemory();
        panes[0].cam.setTargetAndAngles({0.0, 1.0, 0.0}, 0.65, 0.36, 10.0);
        panes[1].cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 8.0);
        panes[2].cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
        panes[3].cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
        statusBanner = "New empty scene";
    };

    auto loadSceneFile = [&](const std::filesystem::path& path, bool merge) -> bool {
        const std::string ext = lowerExtension(path);
        std::string err;

        if (ext == ".hash") {
            hash::HashDocument doc{};
            if (!hash::loadHashFile(path, doc, &err)) {
                statusBanner = "Open failed: " + err;
                std::fprintf(stderr, "[HASH] Failed to open %s: %s\n", path.string().c_str(), err.c_str());
                return false;
            }
            hash::HashImportResult imp{};
            if (merge) {
                if (!hash::mergeHashToScene(doc, scene, assets.canonical, jobs, imp, 0.001, true)) {
                    statusBanner = "Merge failed";
                    return false;
                }
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                syncGpuMeshes();
                statusBanner = "Merged " + path.filename().string() + " (+" + std::to_string(imp.importedEntities) + " objs)";
            } else {
                std::vector<CanonicalMesh> hashMeshes;
                hash::importHashToScene(doc, scene, hashMeshes, jobs, imp, 0.001, &panes[0].cam);
                materials.clearTextures();
                assets.clear();
                for (auto& cm : hashMeshes) assets.addMesh(std::move(cm));
                syncGpuMeshes();

                currentFilePath = path;
                updateWindowTitle();
                editorUi.resetForNewScene();
                stackPicker.reset();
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
                        const f32   r = std::max(box.radius() * 1.45f, 0.5f);
                        for (u32 i = 1; i < 4; ++i) panes[i].cam.frameBounds({c.x, c.y, c.z}, r);
                    }
                }
                statusBanner = "Opened " + path.filename().string() + " (" + std::to_string(imp.importedMaterials) + " mats, " +
                               std::to_string(imp.importedFaceMasks) + " masks)";
            }
            std::printf("[HASH] %s %s: %u entities, %u meshes (%u SplinePatches), %u mats, %u assets, %u masks\n",
                        merge ? "Merged" : "Loaded", path.string().c_str(), imp.importedEntities, imp.importedMeshes,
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
            std::fprintf(stderr, "[IO] Failed to load %s: %s\n", path.string().c_str(), err.c_str());
            return false;
        }

        if (merge) {
            while (assets.meshlets.size() < assets.canonical.size()) {
                const u32 idx = static_cast<u32>(assets.meshlets.size());
                assets.spheres.push_back(assets.canonical[idx].sphere);
                assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
            }
            syncGpuMeshes();
            statusBanner = "Merged " + path.filename().string() + " (+" + std::to_string(res.importedEntities) + " objs)";
        } else {
            materials.clearTextures();
            assets.clear();
            for (auto& cm : tempMeshes) assets.addMesh(std::move(cm));
            syncGpuMeshes();
            currentFilePath = path;
            updateWindowTitle();
            editorUi.resetForNewScene();
            stackPicker.reset();
            compSel.clear();
            compTopoDirty = true;
            editMode = mesh_edit::EditMode::Object;
            frameAllPanes(scene, panes);
            statusBanner = "Opened " + path.filename().string() + " (" + std::to_string(res.importedEntities) + " objs, " +
                           std::to_string(res.importedMaterials) + " mats)";
        }
        std::printf("[IO] %s %s: %u entities, %u meshes, %u mats, %u assets\n",
                    merge ? "Merged" : "Loaded", path.string().c_str(),
                    res.importedEntities, res.importedMeshes, res.importedMaterials, res.importedAssets);
        return true;
    };

    render::ViewportTargets mainTargets;
    mainTargets.resize(dx12, mainWin.width(), mainWin.height());

    auto exportSceneFile = [&](const std::filesystem::path& path) -> bool {
        const std::string ext = lowerExtension(path);
        std::string err;
        if (ext == ".hash" || ext.empty()) {
            std::vector<u8> bytes;
            if (!hash::exportSceneToHash(scene, assets.canonical, bytes, 1000.0, true, &panes[0].cam)) {
                statusBanner = "Save failed: HASH encode error";
                return false;
            }
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!out.good()) { statusBanner = "Save failed: IO error"; return false; }
            currentFilePath = path;
            updateWindowTitle();
            statusBanner = "Saved " + path.filename().string() + " (" + std::to_string(bytes.size() / 1024) + " KB)";
            return true;
        }
        if (ext == ".glb") {
            if (!io::saveGlbFile(path, scene, assets.canonical, &err)) { statusBanner = "GLB export failed: " + err; return false; }
            statusBanner = "Exported " + path.filename().string();
            return true;
        }
        if (ext == ".obj") {
            if (!io::saveObjFile(path, scene, assets.canonical, 1000.0, &err)) { statusBanner = "OBJ export failed: " + err; return false; }
            statusBanner = "Exported " + path.filename().string();
            return true;
        }
        if (ext == ".stl") {
            if (!io::saveStlFile(path, scene, assets.canonical, 1000.0, &err)) { statusBanner = "STL export failed: " + err; return false; }
            statusBanner = "Exported " + path.filename().string();
            return true;
        }
        if (ext == ".ply" || ext == ".vtk" || ext == ".3mf") {
            if (!io::saveExtraFormatFile(path, scene, assets.canonical, 1000.0, &err)) { statusBanner = "Export failed: " + err; return false; }
            statusBanner = "Exported " + path.filename().string();
            return true;
        }
        if (ext == ".png") {
            dx12.waitIdle();
            auto rgba = renderer.readbackColorRgbaSync(mainTargets);
            if (!render::VisBufRenderer::saveRgbaToPngFile(path, mainTargets.width, mainTargets.height, rgba)) {
                statusBanner = "PNG screenshot failed";
                return false;
            }
            statusBanner = "Saved PNG " + path.filename().string();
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
            cm.hasAuthoredUv = true;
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
        if (!scene.materials().empty()) {
            d.materialId = std::min(editorUi.activeMaterialIndex(), static_cast<u32>(scene.materials().size()) - 1u);
            d.colorRgba8 = scene.materials()[d.materialId].previewRgba8();
        } else {
            d.colorRgba8 = packRgba8(130, 188, 236, 255);
        }
        const EntityId eid = scene.createEntityWithUndo(d, "Create " + assets.canonical[mIdx].name);
        scene.evaluateHierarchy(jobs);
        cmdBus.dispatch("scene.select", {{"entity", eid}, {"mode", std::string("replace")}});
        editorUi.scrollToSelected(scene);
        statusBanner = "Created " + d.name;
    };

    auto performComponentExtrude = [&]() {
        EntityId owner{};
        u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.empty(editMode)) {
            statusBanner = "Select faces or edges first to Extrude";
            return;
        }
        CanonicalMesh before = assets.canonical[mIdx];
        u32 added = 0;
        if (editMode == mesh_edit::EditMode::Polygon) {
            added = mesh_edit::extrudeSelectedFaces(assets.canonical[mIdx], compSel, 0.25f);
        } else if (editMode == mesh_edit::EditMode::Edge) {
            added = mesh_edit::extrudeSelectedEdges(assets.canonical[mIdx], compSel, {0.0f, 0.25f, 0.0f});
        }
        if (added > 0) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Extrude");
            statusBanner = "Extruded (+" + std::to_string(added) + " tris)";
        }
    };

    auto performComponentDelete = [&]() {
        EntityId owner{};
        u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.empty(editMode)) return;
        CanonicalMesh before = assets.canonical[mIdx];
        const u32 removed = mesh_edit::deleteSelectedComponents(assets.canonical[mIdx], compSel, editMode);
        if (removed > 0) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Delete Components");
            statusBanner = "Deleted " + std::to_string(removed) + " tris";
        }
    };

    auto performConnectOrMakeEditable = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        const EntityKind k = scene.kinds()[scene.toDense(sel)];
        if (k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner ||
            k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
            k == EntityKind::Boolean || k == EntityKind::SplinePatch || k == EntityKind::Unite ||
            k == EntityKind::ParamSolid || k == EntityKind::ParamSpline || k == EntityKind::Plant ||
            k == EntityKind::StockAsset ||
            (k == EntityKind::Spline && scene.meshIndices()[scene.toDense(sel)] != kInvalidU32)) {
            auto r = cmdBus.dispatch("scene.makeEditable", {{"entity", sel}});
            statusBanner = r.message;
            editorUi.scrollToSelected(scene);
            return;
        }
        // Connect >=2 selected polygon meshes into one unified mesh (preserving UVs & K.faces!)
        const auto sels = scene.selectedEntities();
        std::vector<mesh_edit::ConnectSource> srcs;
        Mat4d refWorld = scene.worldTransforms()[scene.toDense(sel)];
        Mat4d refInv   = Mat4d::inverseAffine(refWorld);
        for (EntityId id : sels) {
            if (!scene.isAlive(id)) continue;
            const u32 s = scene.toDense(id);
            if (scene.kinds()[s] != EntityKind::Mesh) continue;
            const u32 mi = scene.meshIndices()[s];
            if (mi >= assets.canonical.size()) continue;
            srcs.push_back({&assets.canonical[mi], Mat4d::mulAffine(refInv, scene.worldTransforms()[s]), scene.materialIds()[s]});
        }
        if (srcs.size() >= 2) {
            CanonicalMesh combined{};
            if (mesh_edit::connectMeshes(srcs, combined)) {
                const u32 newIdx = assets.addMesh(std::move(combined));
                syncGpuMeshes();
                EntityCreateDesc d{};
                d.kind        = EntityKind::Mesh;
                d.name        = "Connected_" + std::to_string(scene.count() + 1);
                d.local       = refWorld;
                d.meshIndex   = newIdx;
                d.localSphere = assets.spheres[newIdx];
                d.colorRgba8  = scene.colors()[scene.toDense(sel)];
                const EntityId eid = scene.createEntityWithUndo(d, "Connect Meshes");
                scene.evaluateHierarchy(jobs);
                cmdBus.dispatch("scene.select", {{"entity", eid}, {"mode", std::string("replace")}});
                editorUi.scrollToSelected(scene);
                statusBanner = "Connected " + std::to_string(srcs.size()) + " meshes";
            }
        } else {
            statusBanner = "Select 2+ meshes to Connect, or a generator to Make Editable";
        }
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
        for (u32 vi : verts) if (spline_edit::toggleVertexSmooth(next.cage, vi)) any = true;
        if (any) {
            scene.setSplineData(sid, next, true);
            statusBanner = "Toggled spline smooth tangents";
        }
    };

    auto performSplineSubdivideSeg = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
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
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd) return;
        SplineNodeData next = *sd;
        const u32 rem = spline_edit::deleteSplineSelection(next.cage, splineSel);
        if (rem > 0) {
            scene.setSplineData(sid, next, true);
            statusBanner = "Deleted " + std::to_string(rem) + " spline element(s)";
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

    auto performMeshRetopo = [&](bool isotropic) {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) { statusBanner = "Select a mesh for Retopology"; return; }
        CanonicalMesh before = assets.canonical[mIdx];
        CanonicalMesh out{};
        bool ok = false;
        if (isotropic) {
            ok = cad::isotropicRemesh(before, 0.0f, 3u, true, out);
        } else {
            cad::RetopoParams rp{};
            rp.targetRatio = 0.5f;
            rp.curvatureWeight = 2.0f;
            ok = cad::retopologizeQem(before, rp, out);
        }
        if (ok) {
            const size_t beforeT = before.indices.size() / 3;
            const size_t afterT  = out.indices.size() / 3;
            assets.canonical[mIdx] = std::move(out);
            commitMeshMutationWithUndo(mIdx, std::move(before), isotropic ? "Isotropic Remesh" : "QEM Retopology");
            statusBanner = (isotropic ? "Remesh: " : "Retopo: ") + std::to_string(beforeT) + " -> " + std::to_string(afterT) + " tris";
        }
    };

    auto performMeshSubdivide = [&]() {
        u32 mIdx = kInvalidU32;
        if (!resolveSelectedMeshIndex(mIdx)) return;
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
    f32                softSelectionRadius  = 0.5f;
    bool               meshLineCutActive    = false;
    std::vector<Vec3f> meshLineCutPtsLocal;
    bool               splineDrawActive      = false;
    EntityId           splineDrawEntity      = EntityId::invalid();
    u32                splineDrawLastVert    = kInvalidU32;
    bool               splineLineCutActive   = false;
    bool               splineLineCutHasStart = false;
    Vec2f              splineLineCutStartPx{};
    bool               lookThroughCamera    = false;
    EntityId           activeCameraEntity   = EntityId::invalid();
    io::FileInstanceManager fileInstanceMgr;
    f64                lastFilePollSec      = 0.0;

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

    auto performMeshCloseHole = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.edges.empty()) { statusBanner = "Select a boundary edge first to Close Hole"; return; }
        CanonicalMesh before = assets.canonical[mIdx];
        const u32 added = mesh_edit::closeBoundaryHole(assets.canonical[mIdx], compSel.edges[0]);
        if (added > 0) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Close Hole");
            statusBanner = "Closed hole (+" + std::to_string(added) + " tris)";
        } else {
            statusBanner = "Selected edge is not an open boundary loop";
        }
    };

    auto performMeshBridge = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.edges.size() < 2) { statusBanner = "Select 2 boundary edges to Bridge"; return; }
        CanonicalMesh before = assets.canonical[mIdx];
        const u32 added = mesh_edit::bridgeEdges(assets.canonical[mIdx], compSel.edges[0], compSel.edges[1]);
        if (added > 0) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Bridge Edges");
            statusBanner = "Bridged 2 edges (+" + std::to_string(added) + " tris)";
        }
    };

    auto performMeshSelectLoop = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.edges.empty()) { statusBanner = "Select an edge first for Loop Select"; return; }
        auto loop = mesh_edit::selectEdgeLoop(assets.canonical[mIdx], compTopo, compSel.edges.back());
        if (!loop.empty()) {
            compSel.edges = std::move(loop);
            statusBanner = "Selected edge loop (" + std::to_string(compSel.edges.size()) + " edges)";
        }
    };

    auto performMeshSelectIsland = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.faces.empty()) { statusBanner = "Select a face first for Island Select"; return; }
        auto isl = mesh_edit::selectConnectedIsland(assets.canonical[mIdx], compTopo, compSel.faces.back());
        if (!isl.empty()) {
            compSel.faces = std::move(isl);
            statusBanner = "Selected island (" + std::to_string(compSel.faces.size()) + " faces)";
        }
    };

    auto performMeshAssignFaceMaterial = [&]() {
        EntityId owner{}; u32 mIdx = kInvalidU32;
        if (!ensureComponentTopology(owner, mIdx)) return;
        if (compSel.faces.empty() || scene.materials().empty()) { statusBanner = "Select polygon faces to paint"; return; }
        const u32 matId = std::min(editorUi.activeMaterialIndex(), static_cast<u32>(scene.materials().size()) - 1u);
        CanonicalMesh before = assets.canonical[mIdx];
        if (mesh_edit::assignMaterialToFaces(assets.canonical[mIdx], compSel.faces, matId)) {
            commitMeshMutationWithUndo(mIdx, std::move(before), "Paint Face Material");
            statusBanner = "Painted " + std::to_string(compSel.faces.size()) + " face(s) with " + scene.materials()[matId].name;
        }
    };

    auto performSplineOutline = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.segments.empty()) return;
        SplineNodeData next = *sd;
        std::vector<u32> segs = splineSel.segments;
        if (segs.empty()) { for (u32 i = 0; i < next.cage.segments.size(); ++i) segs.push_back(i); }
        auto created = spline_edit::outlineSplineSelection(next.cage, segs, 0.15, true);
        if (!created.empty()) {
            splineSel.clear();
            splineSel.segments = std::move(created);
            scene.setSplineData(sid, next, true);
            statusBanner = "Outlined spline (+" + std::to_string(splineSel.segments.size()) + " segs)";
        }
    };

    auto performSplineBevel = [&]() {
        const EntityId sid = syncSplineSelOwner();
        if (!sid.isValid()) return;
        const SplineNodeData* sd = scene.splineData(sid);
        if (!sd || sd->cage.vertices.empty()) return;
        SplineNodeData next = *sd;
        std::vector<u32> verts = splineSel.vertices;
        if (verts.empty()) { for (u32 i = 0; i < next.cage.vertices.size(); ++i) verts.push_back(i); }
        const u32 cnt = spline_edit::bevelSplineVertices(next.cage, verts, 0.15);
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

    auto performMorphAddTag = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        const u32 slot = scene.toDense(sel);
        auto& mt = scene.ensureMorphTag(sel);
        if (const auto* sd = scene.splineData(sel)) {
            mt.isSplineDomain = true;
            mt.captureSplineRest(sd->cage);
            statusBanner = "MorphTag bound to Spline cage";
        } else if (scene.meshIndices()[slot] < assets.canonical.size()) {
            mt.isSplineDomain = false;
            mt.capturePolygonRest(assets.canonical[scene.meshIndices()[slot]]);
            gpuMeshesDirty = true; // Ensures DXR BLAS is rebuilt with ALLOW_UPDATE for 0.096ms refit!
            statusBanner = "MorphTag bound to Polygon mesh";
        }
    };

    auto performMorphCapturePose = [&]() {
        const EntityId sel = scene.selectedEntity();
        if (!sel.isValid() || !scene.isAlive(sel)) return;
        auto* mt = scene.morphTag(sel);
        if (!mt) { performMorphAddTag(); mt = scene.morphTag(sel); }
        if (!mt) return;
        const std::string poseName = "Pose " + std::to_string(mt->poses.size() + 1u);
        if (mt->isSplineDomain) {
            if (const auto* sd = scene.splineData(sel)) {
                mt->addPoseFromSpline(sd->cage, poseName, MorphInterp::Linear);
                statusBanner = "Captured Spline Morph " + poseName;
            }
        } else {
            const u32 mi = scene.meshIndices()[scene.toDense(sel)];
            if (mi < assets.canonical.size()) {
                mt->addPoseFromPolygon(assets.canonical[mi], poseName, MorphInterp::Linear);
                statusBanner = "Captured Mesh Morph " + poseName;
            }
        }
    };

    auto spawnStockAsset = [&](const std::string& kind) {
        const std::string rel = (kind == "human") ? "models/human-female-1-standing.hash" : "models/car.hash";
        const std::filesystem::path candidates[] = {
            std::filesystem::path(rel),
            exeDir / ".." / ".." / ".." / rel,
            std::filesystem::path("c:/Framge_gimini") / rel,
        };
        for (const auto& cand : candidates) {
            if (std::filesystem::exists(cand)) {
                if (loadSceneFile(cand, true)) {
                    statusBanner = "Added Stock " + kind;
                    editorUi.scrollToSelected(scene);
                }
                return;
            }
        }
        statusBanner = "Stock asset not found: " + rel;
    };

    auto applyTextureFileToMaterial = [&](const std::filesystem::path& imgPath, u32 mapSlot, u32 requestedMatId, bool createIfDefault = true) -> u32 {
        if (mapSlot >= kMapSlotCount) mapSlot = kMapColor;
        std::ifstream f(imgPath, std::ios::binary | std::ios::ate);
        if (!f.is_open()) { statusBanner = "Failed to open texture image"; return kInvalidU32; }
        const std::streamsize sz = f.tellg();
        if (sz <= 0 || sz > 64 * 1024 * 1024) { statusBanner = "Invalid texture file size"; return kInvalidU32; }
        f.seekg(0, std::ios::beg);
        TextureAssetRecord rec{};
        rec.uid  = Guid128{static_cast<u64>(Clock::nowMs() * 1e6), static_cast<u64>(scene.textureAssets().size() + 1u)};
        rec.path = imgPath.string();
        rec.encodedBytes.resize(static_cast<size_t>(sz));
        f.read(reinterpret_cast<char*>(rec.encodedBytes.data()), sz);
        const u32 assetIdx = scene.addTextureAsset(std::move(rec));

        if (scene.materials().empty()) cmdBus.dispatch("material.create");
        u32 matId = std::min(requestedMatId, static_cast<u32>(scene.materials().size()) - 1u);
        if (createIfDefault && matId == 0 && scene.materials()[0].name == "Default") {
            MaterialRecord cloned = scene.materials()[0];
            cloned.uid  = Guid128{};
            cloned.name = imgPath.stem().string();
            matId = scene.addMaterialWithUndo(std::move(cloned));
            editorUi.setActiveMaterialIndex(matId);
        }
        scene.setMaterialMapAssetWithUndo(matId, mapSlot, assetIdx);
        materials.syncFromScene(scene, imgPath.parent_path());
        static const char* kSlotNames[8] = {"Color", "Opacity", "Emission", "MetalRough", "Rough", "Metal", "Normal", "AO"};
        statusBanner = std::string("Loaded ") + kSlotNames[mapSlot] + " map: " + imgPath.filename().string();
        return matId;
    };

    auto loadMaterialTexture = [&](u32 mapSlot) {
        std::filesystem::path imgPath;
        if (!gpu::Win32Window::showOpenTextureDialog(mainWin.hwnd(), imgPath)) return;
        applyTextureFileToMaterial(imgPath, mapSlot, editorUi.activeMaterialIndex(), true);
    };

    auto encodeBase64Url = [](std::span<const u8> data) -> std::string {
        static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string out;
        out.reserve(((data.size() + 2u) / 3u) * 4u);
        size_t i = 0;
        while (i + 2 < data.size()) {
            const u32 v = (static_cast<u32>(data[i]) << 16) | (static_cast<u32>(data[i + 1]) << 8) | data[i + 2];
            out.push_back(kTab[(v >> 18) & 63]);
            out.push_back(kTab[(v >> 12) & 63]);
            out.push_back(kTab[(v >> 6) & 63]);
            out.push_back(kTab[v & 63]);
            i += 3;
        }
        if (i < data.size()) {
            const u32 v = (static_cast<u32>(data[i]) << 16) | ((i + 1 < data.size()) ? (static_cast<u32>(data[i + 1]) << 8) : 0u);
            out.push_back(kTab[(v >> 18) & 63]);
            out.push_back(kTab[(v >> 12) & 63]);
            if (i + 1 < data.size()) out.push_back(kTab[(v >> 6) & 63]);
        }
        return out;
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
        Vec3d fwd = normalize(Vec3d{-w.m[8], -w.m[9], -w.m[10]});
        if (length(fwd) < 1e-6) fwd = {0.0, 0.0, -1.0};
        const f64 dist = 6.0;
        const Vec3d tgt = pos + fwd * dist;
        const Vec3d toEye = pos - tgt;
        const f64 yaw   = std::atan2(toEye.x, toEye.z);
        const f64 horiz = std::sqrt(toEye.x * toEye.x + toEye.z * toEye.z);
        const f64 pitch = std::atan2(toEye.y, std::max(horiz, 1e-6));
        dstCam.setViewKind(ViewKind::Perspective);
        if (const auto* cp = scene.cameraParams(camId)) dstCam.setFovDeg(static_cast<f32>(cp->fovDeg));
        dstCam.setTargetAndAngles(tgt, yaw, pitch, dist);
        return true;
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
    cmdBus.registerCommand({"spline.outline", "Offset selected spline segments with optional connecting ring", {}},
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
    cmdBus.registerCommand({"stock.create", "Load stock library asset (car/human) into scene", {{"kind", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            spawnStockAsset(*editor::CommandBus::getArg<std::string>(args, "kind"));
            return {true, statusBanner, scene.selectedEntity()};
        });

    // Optional --ai-script=<path.json> automated frameAI execution!
    if (!aiScriptPath.empty()) {
        std::ifstream sf(aiScriptPath, std::ios::binary);
        if (sf.is_open()) {
            const std::string req((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
            const std::string resp = editor::executeFrameAiJson(req, cmdBus, scene);
            std::printf("[frameAI] %s\n", resp.c_str());
        } else {
            std::fprintf(stderr, "[frameAI] Failed to open script: %s\n", aiScriptPath.string().c_str());
        }
        if (aiExitAfterRun) {
            dx12.waitIdle();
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

    // Initial scene boot
    if (!openFilePath.empty()) {
        if (!loadSceneFile(openFilePath, false)) return 1;
        if (!mergeFilePath.empty()) loadSceneFile(mergeFilePath, true);
    } else {
        populateStressScene(scene, assets, renderer, initialCount, jobs);
        if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);
        if (overviewCamera) panes[0].cam.setTargetAndAngles({0.0, 5.0, 0.0}, 0.65, 0.58, 420.0);
        else                panes[0].cam.setTargetAndAngles({0.0, 5.2, 0.0}, 0.65, 0.34, 28.0);
        panes[1].cam.setOrthoCenterAndHalfHeight({0.0, 5.2, 0.0}, 18.0);
        panes[2].cam.setOrthoCenterAndHalfHeight({0.0, 5.2, 0.0}, 18.0);
        panes[3].cam.setOrthoCenterAndHalfHeight({0.0, 5.2, 0.0}, 18.0);
        if (!mergeFilePath.empty()) loadSceneFile(mergeFilePath, true);
    }

    if (selectFirst && scene.count() > 0) {
        cmdBus.dispatch("scene.select", {{"entity", scene.entityIds()[0]}, {"mode", std::string("replace")}});
    }

    std::vector<GpuInstanceData> cpuInstances;
    std::vector<u32>             dirtySlots;
    std::vector<GpuSceneLight>   gpuLights;

    std::unique_ptr<gpu::Win32Window> detachedWin;
    render::ViewportTargets detachedTargets;
    ViewportCamera detachedCam;
    detachedCam.setTargetAndAngles({0.0, 5.0, 0.0}, -0.85, 0.55, 65.0);

    ui::EditorUiState uiState{};
    if (initialRenderI)       uiState.shadingMode = render::ShadingMode::RenderIsoparms;
    else if (initialRenderW)  uiState.shadingMode = render::ShadingMode::RenderWire;
    else if (initialRender)   uiState.shadingMode = render::ShadingMode::Render;
    else if (initialIso)      uiState.shadingMode = render::ShadingMode::SolidIsoparms;
    else if (initialWireSolid) uiState.shadingMode = render::ShadingMode::SolidWire;
    else if (initialWireOnly) uiState.shadingMode = render::ShadingMode::Wireframe;
    else if (initialSolid)    uiState.shadingMode = render::ShadingMode::Solid;
    else                      uiState.shadingMode = render::ShadingMode::SolidIsoparms;
    uiState.enableHiZ     = true;
    uiState.enableAutoLod = initialAutoLod;
    uiState.vsync         = !benchmarkMode;
    uiState.ptDenoiser    = initialDenoiser;
    uiState.dlssQuality   = initialDlssQuality;
    uiState.reflexMode    = streamline.reflexMode();
    uiState.slCaps        = streamline.caps();
    {
        const std::filesystem::path texCandidates[] = {
            std::filesystem::path("textures"),
            exeDir / "textures",
            exeDir / ".." / ".." / ".." / "textures",
            std::filesystem::path("c:/Framge_gimini/textures"),
        };
        for (const auto& tc : texCandidates) {
            if (std::filesystem::is_directory(tc)) {
                uiState.texturesRootDir = tc;
                break;
            }
        }
    }
    editorUi.setActiveTab(initialTab);
    if (initialCurves)  editorUi.toggleTimeline();
    if (initialUv)      editorUi.toggleUvViewer();
    if (initialControl) editorUi.toggleSceneControl();
    if (initialDoc)     editorUi.toggleDoc();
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

    u64 frameCounter = 0;
    f64 lastTimeMs   = Clock::nowMs();
    f64 benchGpuSum  = 0.0;
    f64 benchCpuSum  = 0.0;
    u32 benchSamples = 0;

    while (mainWin.isOpen()) {
        mainWin.input().beginFrame();
        if (detachedWin) detachedWin->input().beginFrame();

        if (!gpu::Win32Window::pumpMessages()) break;

        mainWin.handleResizeIfNeeded();
        if (mainWin.wasResized() && !mainWin.isMinimized()) {
            mainTargets.resize(dx12, mainWin.width(), mainWin.height());
            mainWin.clearResizedFlag();
        }
        if (detachedWin) {
            if (!detachedWin->isOpen()) {
                detachedTargets.destroy(dx12);
                detachedWin->destroy();
                detachedWin.reset();
            } else {
                detachedWin->handleResizeIfNeeded();
                if (detachedWin->wasResized() && !detachedWin->isMinimized()) {
                    detachedTargets.resize(dx12, detachedWin->width(), detachedWin->height());
                    detachedWin->clearResizedFlag();
                }
            }
        }

        if (mainWin.isMinimized()) {
            Sleep(16);
            continue;
        }

        uiState.osDpiScale = mainWin.dpiScale();
        uiState.effUiScale = mainWin.dpiScale() * userUiScale;
        updatePaneRects();

        const f64 frameStartMs = Clock::nowMs();
        streamline.beginFrame(static_cast<u32>(frameCounter), !benchmarkMode && uiState.reflexMode > 0);
        const f32 dtSec = static_cast<f32>(std::clamp((frameStartMs - lastTimeMs) * 0.001, 0.0001, 0.1));
        lastTimeMs = frameStartMs;

        const auto& in = mainWin.input();

        // Handle Drag-and-Drop files onto the Win32 window (Shift held -> Merge, otherwise Open first & Merge rest!)
        if (!in.droppedFiles.empty() && !benchmarkMode) {
            for (size_t di = 0; di < in.droppedFiles.size(); ++di) {
                const bool doMerge = in.shiftDown || (di > 0);
                loadSceneFile(in.droppedFiles[di], doMerge);
            }
        }

        if (benchmarkMode && !staticCamera) {
            panes[activePaneIdx].cam.orbit(0.012, 0.0);
        }

        // 1. Keyboard shortcuts (disabled while typing inside a numeric Attribute field!)
        if (!editorUi.isEditingText() && !benchmarkMode) {
            if (in.keyReleased == 'P' || in.keyReleased == 'L') {
                gizmo.onPivotKeyUp(Clock::nowSeconds());
            }

            if (in.ctrlDown && in.keyPressed == 'Z') {
                if (in.shiftDown) cmdBus.dispatch("history.redo");
                else              cmdBus.dispatch("history.undo");
                compTopoDirty = true;
            } else if (in.ctrlDown && in.keyPressed == 'Y') {
                cmdBus.dispatch("history.redo");
                compTopoDirty = true;
            } else if (in.ctrlDown && in.keyPressed == 'N') {
                cmdBus.dispatch("file.new");
            } else if (in.ctrlDown && in.keyPressed == 'O') {
                std::filesystem::path chosen;
                if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, false)) {
                    cmdBus.dispatch("file.open", {{"path", chosen.string()}});
                }
            } else if (in.ctrlDown && in.keyPressed == 'M') {
                std::filesystem::path chosen;
                if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, true)) {
                    cmdBus.dispatch("file.merge", {{"path", chosen.string()}});
                }
            } else if (in.ctrlDown && in.keyPressed == 'S') {
                std::filesystem::path chosen;
                const std::wstring defName = currentFilePath.empty() ? L"scene.hash" : currentFilePath.filename().wstring();
                if (gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) {
                    cmdBus.dispatch("file.saveHash", {{"path", chosen.string()}});
                }
            } else if (in.ctrlDown && in.keyPressed == 'E') {
                std::filesystem::path chosen;
                const std::wstring defName = currentFilePath.empty() ? L"scene.glb" : (currentFilePath.stem().wstring() + L".glb");
                if (gpu::Win32Window::showExportSceneDialog(mainWin.hwnd(), chosen, defName)) {
                    cmdBus.dispatch("file.export", {{"path", chosen.string()}});
                }
            } else if (in.ctrlDown && in.keyPressed == 'G') {
                if (in.shiftDown) { auto r = cmdBus.dispatch("scene.ungroup"); statusBanner = r.message; }
                else              { auto r = cmdBus.dispatch("scene.group");   statusBanner = r.message; }
            } else if (in.ctrlDown && in.keyPressed == 'D') {
                auto r = cmdBus.dispatch("scene.duplicate");
                statusBanner = r.message;
                editorUi.scrollToSelected(scene);
            } else if (in.ctrlDown && in.keyPressed == 'C') {
                auto r = cmdBus.dispatch("scene.copy");
                statusBanner = r.message;
            } else if (in.ctrlDown && in.keyPressed == 'V') {
                auto r = cmdBus.dispatch("scene.paste");
                statusBanner = r.message;
                editorUi.scrollToSelected(scene);
            } else if (!in.ctrlDown) {
                switch (in.keyPressed) {
                case '1': uiState.shadingMode = render::ShadingMode::Solid; break;
                case '2': uiState.shadingMode = render::ShadingMode::SolidWire; break;
                case '3': uiState.shadingMode = render::ShadingMode::Meshlets; break;
                case '4': uiState.shadingMode = render::ShadingMode::MotionVectors; break;
                case '5': uiState.shadingMode = render::ShadingMode::Curvature; break;
                case '6': uiState.shadingMode = render::ShadingMode::Render; break;
                case '7': uiState.shadingMode = render::ShadingMode::RenderWire; break;
                case '8': uiState.shadingMode = render::ShadingMode::Wireframe; break;
                case '9': uiState.shadingMode = render::ShadingMode::SolidIsoparms; break;
                case '0': uiState.shadingMode = render::ShadingMode::RenderIsoparms; break;
                case VK_F1: editorUi.toggleHelp(); break;
                case VK_F2: editorUi.beginRenameSelectedEntity(scene); break;
                case VK_F3: editorUi.toggleDoc(); break;
                case 'W':
                    gizmo.toggleCoordSpace();
                    statusBanner = (gizmo.coordSpace() == editor::CoordSpace::World) ? "World Coordinates" : "Object Coordinates";
                    break;
                case 'R': cycleDlssMode(); break;
                case 'H': uiState.enableHiZ = !uiState.enableHiZ; break;
                case 'P':
                case 'L': gizmo.onPivotKeyDown(Clock::nowSeconds()); break;
                case 'I': {
                    auto r = cmdBus.dispatch("scene.isolate");
                    statusBanner = r.message;
                    break;
                }
                case 'Q': gizmo.toggleQuantize(); statusBanner = gizmo.quantizeEnabled() ? "Quantize (Q) ON" : "Quantize OFF"; break;
                case 'S': gizmo.toggleSnap();     statusBanner = gizmo.snapEnabled() ? "Vertex/Grid Snap (S) ON" : "Snap OFF"; break;
                case 'M': uiState.marqueeMode = !uiState.marqueeMode; break;
                case 'E': performComponentExtrude(); break;
                case 'C': performConnectOrMakeEditable(); break;
                case 'Z': cmdBus.dispatch("view.frameSelection"); break;
                case 'T': editorUi.toggleTimeline(); break;
                case 'U': editorUi.toggleUvViewer(); break;
                case 'K': statusBanner = cmdBus.dispatch("anim.setKey").message; break;
                case VK_RETURN:
                    if (splineDrawActive) {
                        splineDrawActive   = false;
                        splineDrawEntity   = EntityId::invalid();
                        splineDrawLastVert = kInvalidU32;
                        statusBanner       = "Finished Spline Draw";
                    }
                    break;
                case VK_SPACE:
                    if (in.shiftDown) {
                        statusBanner = cmdBus.dispatch("anim.togglePlay").message;
                    } else {
                        quadView = !quadView;
                        updatePaneRects();
                        statusBanner = quadView ? "Quad-View" : (std::string("Single-View (") + viewKindLabel(panes[activePaneIdx].cam.viewKind()) + ")");
                    }
                    break;
                case VK_TAB:
                    editMode = static_cast<mesh_edit::EditMode>((static_cast<u8>(editMode) + 1u) % 4u);
                    compSel.clear();
                    compTopoDirty = true;
                    statusBanner = std::string("Mode: ") + mesh_edit::editModeLabel(editMode);
                    break;
                case VK_DELETE:
                    if (syncSplineSelOwner().isValid() && !splineSel.empty()) performSplineDeleteSel();
                    else if (editMode != mesh_edit::EditMode::Object && !compSel.empty(editMode)) performComponentDelete();
                    else { auto r = cmdBus.dispatch("scene.deleteSelected"); statusBanner = r.message; }
                    break;
                case VK_OEM_PLUS:  userUiScale = std::min(userUiScale + 0.125f, 2.0f); break;
                case VK_OEM_MINUS: userUiScale = std::max(userUiScale - 0.125f, 0.75f); break;
                case VK_ESCAPE:
                    if (editorUi.isContextMenuOpen()) {
                        editorUi.closeContextMenu();
                    } else if (editorUi.isHelpVisible()) {
                        editorUi.toggleHelp();
                    } else if (editorUi.isSceneControlVisible()) {
                        editorUi.toggleSceneControl();
                    } else if (editorUi.isDocVisible()) {
                        editorUi.toggleDoc();
                    } else if (splineDrawActive) {
                        splineDrawActive   = false;
                        splineDrawEntity   = EntityId::invalid();
                        splineDrawLastVert = kInvalidU32;
                        statusBanner       = "Spline Draw OFF";
                    } else if (splineLineCutActive) {
                        splineLineCutActive   = false;
                        splineLineCutHasStart = false;
                        statusBanner          = "Spline Line Cut OFF";
                    } else if (meshLineCutActive) {
                        meshLineCutActive = false;
                        meshLineCutPtsLocal.clear();
                        statusBanner      = "Mesh Line Cut OFF";
                    } else if (gizmo.isSplineDragging()) {
                        gizmo.cancelSplineDrag(scene);
                    } else if (gizmo.isComponentDragging()) {
                        EntityId ow{}; u32 mi = kInvalidU32;
                        if (ensureComponentTopology(ow, mi)) {
                            gizmo.cancelComponentDrag(assets.canonical[mi]);
                            assets.rebuildMesh(mi);
                            gpuMeshesDirty = true;
                            compTopoDirty  = true;
                        }
                    } else if (gizmo.isDragging()) {
                        gizmo.cancelDrag(scene);
                    } else if (marqueeDragging) {
                        marqueeDragging = false;
                    } else if (!splineSel.empty()) {
                        splineSel.clear();
                    } else if (editMode != mesh_edit::EditMode::Object && compSel.hasAny()) {
                        compSel.clear();
                    } else if (scene.isIsolated()) {
                        scene.clearIsolate();
                        statusBanner = "Isolate Mode OFF";
                    } else {
                        cmdBus.dispatch("scene.clearSelection");
                    }
                    break;
                default: break;
                }
            }
        }

        // Update UI state snapshot
        uiState.smoothedFps         = uiState.smoothedFps * 0.92f + (1.0f / std::max(dtSec, 1e-4f)) * 0.08f;
        uiState.osDpiScale          = mainWin.dpiScale();
        uiState.effUiScale          = mainWin.dpiScale() * userUiScale;
        uiState.hasDetached         = (detachedWin != nullptr);
        uiState.softSelection       = softSelectionEnabled;
        uiState.softSelRadius       = softSelectionRadius;
        uiState.meshLineCutActive   = meshLineCutActive;
        uiState.splineDrawActive    = splineDrawActive;
        uiState.splineLineCutActive = splineLineCutActive;
        uiState.isolated            = scene.isIsolated();
        uiState.envMode             = materials.environmentMode();
        uiState.lookThroughCamera   = lookThroughCamera;
        {
            u32 selMeshIdx = kInvalidU32;
            if (resolveSelectedMeshIndex(selMeshIdx)) uiState.selectedCreaseDeg = assets.canonical[selMeshIdx].creaseAngleDeg;
            else uiState.selectedCreaseDeg = 44.0f;
        }
        uiState.ptStatus          = pathTracer.status();
        uiState.slCaps         = streamline.caps();
        uiState.statusText     = statusBanner;
        uiState.editMode       = editMode;
        uiState.quadView       = quadView;
        uiState.activePaneIdx  = activePaneIdx;
        uiState.activeViewKind = panes[activePaneIdx].cam.viewKind();
        uiState.selectedCompCnt = (editMode == mesh_edit::EditMode::Vertex)  ? static_cast<u32>(compSel.vertices.size())
                                : (editMode == mesh_edit::EditMode::Edge)    ? static_cast<u32>(compSel.edges.size())
                                : (editMode == mesh_edit::EditMode::Polygon) ? static_cast<u32>(compSel.faces.size())
                                : 0u;

        // 2. Build 3D Scene Helpers, Spline/Component Overlays & 3D Gizmo for active pane, then update Editor Yoga UI
        {
            const Vec4f apRect = panes[activePaneIdx].rectPx;
            const u32 apW = static_cast<u32>(std::max(1.0f, apRect.z - apRect.x));
            const u32 apH = static_cast<u32>(std::max(1.0f, apRect.w - apRect.y));
            const ViewportCamera& apCam = panes[activePaneIdx].cam;

            EntityId compOwner{};
            u32 compMeshIdx = kInvalidU32;
            const bool hasCompTarget = ensureComponentTopology(compOwner, compMeshIdx);

            componentOverlay.clear();
            gizmoDrawList.clear();

            // 3D Wireframe Helpers for visible Lights (Directional/Point), Cameras (FOV frustum), and Targets!
            editor::TransformGizmo::buildSceneHelpersDrawList(
                scene, apCam, apW, apH, uiState.effUiScale,
                lookThroughCamera ? activeCameraEntity : EntityId::invalid(),
                componentOverlay);

            const EntityId activeSplineId = syncSplineSelOwner();
            appendSplineAndMotionOverlays(scene, activeSplineId, splineSel, apCam, apW, apH, uiState.effUiScale, componentOverlay);

            // Live rubber-band preview for interactive Spline Line Cut or Spline Draw!
            if (splineLineCutActive && splineLineCutHasStart) {
                f32 lxCur = 0.0f, lyCur = 0.0f; u32 pwC = 1, phC = 1;
                localMouseInPane(activePaneIdx, in.mouseX, in.mouseY, lxCur, lyCur, pwC, phC);
                componentOverlay.lines.push_back({splineLineCutStartPx, {lxCur, lyCur}, 2.0f * uiState.effUiScale, packRgba8(255, 198, 64, 240)});
                componentOverlay.quads.push_back({splineLineCutStartPx, 4.0f * uiState.effUiScale, 2.0f, 1.0f, packRgba8(255, 210, 82, 255), packRgba8(20, 20, 20, 255)});
            } else if (splineDrawActive && splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity) && splineDrawLastVert != kInvalidU32) {
                if (const auto* sd = scene.splineData(splineDrawEntity); sd && splineDrawLastVert < sd->cage.vertices.size()) {
                    const Vec3d wp = scene.worldTransforms()[scene.toDense(splineDrawEntity)].transformPoint(sd->cage.vertices[splineDrawLastVert].pos);
                    Vec2f prevPx{};
                    f32 lxCur = 0.0f, lyCur = 0.0f; u32 pwC = 1, phC = 1;
                    localMouseInPane(activePaneIdx, in.mouseX, in.mouseY, lxCur, lyCur, pwC, phC);
                    if (apCam.projectWorldToScreen(wp, apW, apH, prevPx)) {
                        componentOverlay.lines.push_back({prevPx, {lxCur, lyCur}, 1.8f * uiState.effUiScale, packRgba8(84, 232, 255, 210)});
                    }
                }
            }

            if (activeSplineId.isValid() && !splineSel.empty()) {
                const SplineNodeData* sd = scene.splineData(activeSplineId);
                Vec3d spPivot{};
                bool allowRS = false;
                if (sd && spline_edit::computeSplineSelectionFrame(sd->cage, splineSel,
                                                                   scene.worldTransforms()[scene.toDense(activeSplineId)],
                                                                   spPivot, allowRS)) {
                    const Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                            ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(activeSplineId)])
                                            : Mat4d::identity();
                    gizmo.buildDrawListFrame(spPivot, basis, allowRS, allowRS, apCam, apW, apH, uiState.effUiScale, gizmoDrawList);
                    offsetDrawList(gizmoDrawList, apRect.x, apRect.y);
                }
                offsetDrawList(componentOverlay, apRect.x, apRect.y);
            } else if (hasCompTarget) {
                buildComponentOverlay(scene, assets, compOwner, compTopo, compSel, editMode, apCam, apW, apH,
                                      uiState.effUiScale, softSelectionEnabled, softSelectionRadius, componentOverlay);
                offsetDrawList(componentOverlay, apRect.x, apRect.y);

                Vec3d compPivot{};
                if (mesh_edit::computeComponentFrame(assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                     scene.worldTransforms()[scene.toDense(compOwner)], compPivot)) {
                    const bool loneVert = (editMode == mesh_edit::EditMode::Vertex && compSel.vertices.size() == 1);
                    Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                      ? scene.worldTransforms()[scene.toDense(compOwner)]
                                      : Mat4d::identity();
                    gizmo.buildDrawListFrame(compPivot, basis, !loneVert, !loneVert, apCam, apW, apH, uiState.effUiScale, gizmoDrawList);
                    offsetDrawList(gizmoDrawList, apRect.x, apRect.y);
                }
            } else {
                offsetDrawList(componentOverlay, apRect.x, apRect.y);
                gizmo.buildDrawList(scene, apCam, apW, apH, uiState.effUiScale, gizmoDrawList);
                offsetDrawList(gizmoDrawList, apRect.x, apRect.y);
            }
        }

        const ui::EditorHostEvent hostEv = editorUi.updateAndEmit(
            uiRenderer,
            yogaUi,
            in,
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
            &compSel);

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
        case ui::EditorHostEvent::ShareScene: {
            std::vector<u8> hashBytes;
            std::string shareStr;
            if (hash::exportSceneToHash(scene, assets.canonical, hashBytes, 1000.0, true, &panes[0].cam) &&
                hashBytes.size() <= 256u * 1024u) {
                shareStr = "https://mozg4d.github.io/frame/#scene=" + encodeBase64Url(hashBytes);
            } else if (!currentFilePath.empty()) {
                shareStr = currentFilePath.string();
            } else {
                shareStr = "Frame Native scene (" + std::to_string(scene.count()) + " objects)";
            }
            if (gpu::Win32Window::copyTextToClipboard(mainWin.hwnd(), shareStr)) {
                editorUi.showToast("Scene link copied");
                statusBanner = "Copied scene link to clipboard";
            } else {
                editorUi.showToast("Clipboard copy failed");
            }
            break;
        }
        case ui::EditorHostEvent::Undo:              cmdBus.dispatch("history.undo"); compTopoDirty = true; break;
        case ui::EditorHostEvent::Redo:              cmdBus.dispatch("history.redo"); compTopoDirty = true; break;
        case ui::EditorHostEvent::CreateCube:        cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("cube")}}); break;
        case ui::EditorHostEvent::CreateSphere:      cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("sphere")}}); break;
        case ui::EditorHostEvent::CreateCylinder:    cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("cylinder")}}); break;
        case ui::EditorHostEvent::CreateTube:        statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("tube")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCapsule:     statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("capsule")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCone:        cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("cone")}}); break;
        case ui::EditorHostEvent::CreateTorus:       cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("torus")}}); break;
        case ui::EditorHostEvent::CreatePlane:       cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("plane")}}); break;
        case ui::EditorHostEvent::CreateSplinePatch: statusBanner = cmdBus.dispatch("cad.createSplinePatch").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreatePolyhedron:  statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("polyhedron")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreatePulley:      statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("pulley")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateFileInstance: {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenSceneDialog(mainWin.hwnd(), chosen, false)) {
                auto r = cmdBus.dispatch("scene.createFileInstance", {{"path", chosen.string()}, {"name", chosen.stem().string() + "_Ref"}});
                statusBanner = r.message;
                std::vector<u32> changed;
                const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, true, changed, &statusBanner)) {
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    }
                    for (u32 mi : changed) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                }
                editorUi.scrollToSelected(scene);
            }
            break;
        }
        case ui::EditorHostEvent::ToggleIsolate:
            statusBanner = cmdBus.dispatch("scene.isolate").message;
            break;
        case ui::EditorHostEvent::ToggleSplineDraw:
            splineDrawActive   = !splineDrawActive;
            splineDrawEntity   = EntityId::invalid();
            splineDrawLastVert = kInvalidU32;
            if (splineDrawActive) { splineLineCutActive = false; meshLineCutActive = false; }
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
                    if (editMode == mesh_edit::EditMode::Polygon && hitId == scene.selectedEntity() && !compSel.faces.empty()) {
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
            if (pk.hitValid != 0u && !editorUi.pendingTexturePath().empty()) {
                const EntityId hitId{pk.entityRaw};
                if (scene.isAlive(hitId)) {
                    const u32 curMat = scene.effectiveMaterialId(hitId);
                    const u32 matId = applyTextureFileToMaterial(
                        editorUi.pendingTexturePath(), kMapColor,
                        (curMat != kInvalidU32) ? curMat : editorUi.activeMaterialIndex(), true);
                    if (matId != kInvalidU32) {
                        scene.setEntityMaterialWithUndo({&hitId, 1}, matId);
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
                if (scene.isAlive(hitId)) {
                    if (scene.curvatureTag(hitId)) {
                        scene.removeCurvatureTag(hitId);
                        statusBanner = "Removed Curvature from " + scene.names()[scene.toDense(hitId)];
                    } else {
                        scene.ensureCurvatureTag(hitId);
                        statusBanner = "Applied Curvature to " + scene.names()[scene.toDense(hitId)];
                    }
                    scene.markCadDirty();
                    editorUi.showToast(statusBanner);
                }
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
                    np.externalFile = chosen.string();
                    scene.setInstanceParams(sel, np, true);
                    std::vector<u32> changed;
                    const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
                    if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, true, changed, &statusBanner)) {
                        while (assets.meshlets.size() < assets.canonical.size()) {
                            const u32 idx = static_cast<u32>(assets.meshlets.size());
                            assets.spheres.push_back(assets.canonical[idx].sphere);
                            assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                        }
                        for (u32 mi : changed) assets.rebuildMesh(mi);
                        gpuMeshesDirty = true;
                    }
                }
            }
            break;
        }
        case ui::EditorHostEvent::ReloadExternalInstances: {
            std::vector<u32> changed;
            const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
            if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, true, changed, &statusBanner)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : changed) assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
            } else {
                statusBanner = "External File Instances up to date";
            }
            break;
        }
        case ui::EditorHostEvent::ApplyMeshCreaseAngle: {
            u32 mIdx = kInvalidU32;
            if (resolveSelectedMeshIndex(mIdx)) {
                CanonicalMesh before = assets.canonical[mIdx];
                assets.canonical[mIdx].creaseAngleDeg = editorUi.pendingCreaseDeg();
                mesh_edit::recomputeCreaseNormalsPreservingUvs(assets.canonical[mIdx]);
                commitMeshMutationWithUndo(mIdx, std::move(before), "Crease Angle");
                statusBanner = "Crease Angle: " + std::to_string(static_cast<int>(assets.canonical[mIdx].creaseAngleDeg)) + " deg";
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
        case ui::EditorHostEvent::SetModeSolid:      uiState.shadingMode = render::ShadingMode::Solid; break;
        case ui::EditorHostEvent::SetModeWire:       uiState.shadingMode = render::ShadingMode::SolidWire; break;
        case ui::EditorHostEvent::SetModeSolidIsoparms: uiState.shadingMode = render::ShadingMode::SolidIsoparms; break;
        case ui::EditorHostEvent::SetModeWireframeOnly: uiState.shadingMode = render::ShadingMode::Wireframe; break;
        case ui::EditorHostEvent::SetModeIsoparmsOnly:  uiState.shadingMode = render::ShadingMode::IsoparmsOnly; break;
        case ui::EditorHostEvent::SetModeMeshlets:   uiState.shadingMode = render::ShadingMode::Meshlets; break;
        case ui::EditorHostEvent::SetModeMotion:     uiState.shadingMode = render::ShadingMode::MotionVectors; break;
        case ui::EditorHostEvent::SetModeCurvature:  uiState.shadingMode = render::ShadingMode::Curvature; break;
        case ui::EditorHostEvent::SetModeRender:     uiState.shadingMode = render::ShadingMode::Render; break;
        case ui::EditorHostEvent::SetModeRenderWire: uiState.shadingMode = render::ShadingMode::RenderWire; break;
        case ui::EditorHostEvent::SetModeRenderIsoparms: uiState.shadingMode = render::ShadingMode::RenderIsoparms; break;
        case ui::EditorHostEvent::SetModeOff:        uiState.shadingMode = render::ShadingMode::Off; break;
        case ui::EditorHostEvent::CycleSurfaceMode:  uiState.shadingMode = cycleSurfaceMode(uiState.shadingMode); pathTracer.resetAccumulation(); break;
        case ui::EditorHostEvent::CycleLinesMode:    uiState.shadingMode = cycleLinesMode(uiState.shadingMode); break;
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
        case ui::EditorHostEvent::SetEditModeObject:  editMode = mesh_edit::EditMode::Object;  compSel.clear(); break;
        case ui::EditorHostEvent::SetEditModeVertex:  editMode = mesh_edit::EditMode::Vertex;  compSel.clear(); compTopoDirty = true; break;
        case ui::EditorHostEvent::SetEditModeEdge:    editMode = mesh_edit::EditMode::Edge;    compSel.clear(); compTopoDirty = true; break;
        case ui::EditorHostEvent::SetEditModePolygon: editMode = mesh_edit::EditMode::Polygon; compSel.clear(); compTopoDirty = true; break;
        case ui::EditorHostEvent::ComponentExtrude:      performComponentExtrude(); break;
        case ui::EditorHostEvent::ComponentDelete:       performComponentDelete(); break;
        case ui::EditorHostEvent::MeshCloseHole:         performMeshCloseHole(); break;
        case ui::EditorHostEvent::MeshBridge:            performMeshBridge(); break;
        case ui::EditorHostEvent::MeshSelectLoop:        performMeshSelectLoop(); break;
        case ui::EditorHostEvent::MeshSelectIsland:      performMeshSelectIsland(); break;
        case ui::EditorHostEvent::MeshInvertSelection: {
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
            break;
        }
        case ui::EditorHostEvent::ToggleSoftSelection:   softSelectionEnabled = !softSelectionEnabled; statusBanner = softSelectionEnabled ? "Soft Selection ON" : "Soft Selection OFF"; break;
        case ui::EditorHostEvent::ToggleMeshLineCut:     meshLineCutActive = !meshLineCutActive; meshLineCutPtsLocal.clear(); statusBanner = meshLineCutActive ? "Line Cut: click 2 points on mesh" : "Line Cut OFF"; break;
        case ui::EditorHostEvent::MeshAssignFaceMaterial:performMeshAssignFaceMaterial(); break;
        case ui::EditorHostEvent::ConnectOrMakeEditable: performConnectOrMakeEditable(); break;
        case ui::EditorHostEvent::ToggleHiZ:         uiState.enableHiZ = !uiState.enableHiZ; break;
        case ui::EditorHostEvent::ToggleAutoLod:     uiState.enableAutoLod = !uiState.enableAutoLod; break;
        case ui::EditorHostEvent::Populate10k:
            populateStressScene(scene, assets, renderer, 10000, jobs);
            if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);
            editorUi.resetForNewScene();
            break;
        case ui::EditorHostEvent::Populate100k:
            populateStressScene(scene, assets, renderer, 100000, jobs);
            if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);
            editorUi.resetForNewScene();
            break;
        case ui::EditorHostEvent::Populate500k:
            populateStressScene(scene, assets, renderer, 500000, jobs);
            if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);
            editorUi.resetForNewScene();
            break;
        case ui::EditorHostEvent::UiScaleDown:       userUiScale = std::max(userUiScale - 0.125f, 0.75f); break;
        case ui::EditorHostEvent::UiScaleUp:         userUiScale = std::min(userUiScale + 0.125f, 2.0f); break;
        case ui::EditorHostEvent::ToggleVsync:       uiState.vsync = !uiState.vsync; break;
        case ui::EditorHostEvent::FrameSelected:     cmdBus.dispatch("view.frameSelection"); break;
        case ui::EditorHostEvent::DeleteSelected:    cmdBus.dispatch("scene.deleteSelected"); break;
        case ui::EditorHostEvent::GroupSelected:     statusBanner = cmdBus.dispatch("scene.group").message; break;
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
        case ui::EditorHostEvent::DuplicateSelected: statusBanner = cmdBus.dispatch("scene.duplicate").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateInstance:    statusBanner = cmdBus.dispatch("scene.createInstance").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSymmetry:    statusBanner = cmdBus.dispatch("scene.createSymmetry").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCloner:      statusBanner = cmdBus.dispatch("scene.createCloner").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateLight:       statusBanner = cmdBus.dispatch("scene.createLight").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateTarget:      statusBanner = cmdBus.dispatch("scene.createTarget").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateCamera:      statusBanner = cmdBus.dispatch("scene.createCamera").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateUnite:       statusBanner = cmdBus.dispatch("cad.createUnite").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateBolt:        statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("bolt")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateNut:         statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("nut")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateWasher:      statusBanner = cmdBus.dispatch("param.createSolid", {{"type", std::string("washer")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateGear:        statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("gear")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateTextSpline:  statusBanner = cmdBus.dispatch("param.createSpline", {{"type", std::string("text")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreatePlant:       statusBanner = cmdBus.dispatch("plant.create", {{"preset", std::string("oak")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateStockCar:    spawnStockAsset("car"); break;
        case ui::EditorHostEvent::CreateStockHuman:  spawnStockAsset("human"); break;
        case ui::EditorHostEvent::RescaleUp:         statusBanner = cmdBus.dispatch("scene.rescale", {{"factor", 10.0}}).message; break;
        case ui::EditorHostEvent::RescaleDown:       statusBanner = cmdBus.dispatch("scene.rescale", {{"factor", 0.1}}).message; break;
        case ui::EditorHostEvent::AutoPivot:         statusBanner = cmdBus.dispatch("scene.autoPivot").message; break;
        case ui::EditorHostEvent::CreateSplineCircle:statusBanner = cmdBus.dispatch("spline.create", {{"kind", std::string("circle")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSplineSquare:statusBanner = cmdBus.dispatch("spline.create", {{"kind", std::string("square")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSplineHelix: statusBanner = cmdBus.dispatch("spline.create", {{"kind", std::string("helix")}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateExtrude:     statusBanner = cmdBus.dispatch("cad.createExtrude").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateLathe:       statusBanner = cmdBus.dispatch("cad.createLathe").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateSweep:       statusBanner = cmdBus.dispatch("cad.createSweep").message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::CreateBoolean:     statusBanner = cmdBus.dispatch("cad.createBoolean", {{"op", 1u}}).message; editorUi.scrollToSelected(scene); break;
        case ui::EditorHostEvent::SplineToggleSmooth:performSplineToggleSmooth(); break;
        case ui::EditorHostEvent::SplineSubdivideSeg:performSplineSubdivideSeg(); break;
        case ui::EditorHostEvent::SplineExtrudeSeg:  performSplineExtrudeSeg(); break;
        case ui::EditorHostEvent::SplineDeleteSel:   performSplineDeleteSel(); break;
        case ui::EditorHostEvent::SplineOutline:     performSplineOutline(); break;
        case ui::EditorHostEvent::SplineBevel:       performSplineBevel(); break;
        case ui::EditorHostEvent::SplineToggleBorder:performSplineToggleBorder(); break;
        case ui::EditorHostEvent::SplineEqualHandles:performSplineHandlesMode(true); break;
        case ui::EditorHostEvent::SplineHardHandles: performSplineHandlesMode(false); break;
        case ui::EditorHostEvent::MorphAddTag:       performMorphAddTag(); break;
        case ui::EditorHostEvent::MorphCapturePose:  performMorphCapturePose(); break;
        case ui::EditorHostEvent::CurvatureAttachToggle: {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                if (scene.curvatureTag(sel)) {
                    scene.removeCurvatureTag(sel);
                    statusBanner = "Removed Curvature tag";
                } else {
                    scene.ensureCurvatureTag(sel);
                    statusBanner = "Attached Curvature tag";
                }
                scene.markCadDirty();
                editorUi.showToast(statusBanner);
            }
            break;
        }
        case ui::EditorHostEvent::LoadMaterialTexture: loadMaterialTexture(kMapColor); break;
        case ui::EditorHostEvent::CameraToggleLookThrough: {
            const EntityId sel = scene.selectedEntity();
            if (lookThroughCamera) {
                lookThroughCamera = false;
                statusBanner = "Exited Camera View";
            } else if (sel.isValid() && scene.isAlive(sel) && scene.kinds()[scene.toDense(sel)] == EntityKind::Camera) {
                activeCameraEntity = sel;
                lookThroughCamera  = true;
                syncViewportFromCameraEntity(activeCameraEntity, panes[activePaneIdx].cam);
                statusBanner = "Looking through " + scene.names()[scene.toDense(sel)];
            }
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
            const CameraParams cp = scene.cameraParams(camEnt) ? *scene.cameraParams(camEnt) : CameraParams{};
            const u32 rw = std::clamp(cp.resX, 64u, 4096u);
            const u32 rh = std::clamp(cp.resY, 64u, 4096u);
            ViewportCamera renderCam{};
            syncViewportFromCameraEntity(camEnt, renderCam);
            renderCam.updateMatrices(static_cast<f32>(rw) / static_cast<f32>(rh), scene.gpuOrigin());
            dx12.waitIdle();
            render::ViewportTargets offTargets;
            offTargets.resize(dx12, rw, rh);
            auto* rcmd = dx12.beginFrameCommands(0u);
            const bool doDxr = cp.usePathTracer && pathTracer.isSupported();
            renderer.renderViewport(rcmd, 0u, offTargets, nullptr, renderCam, scene.gpuOrigin(),
                                    static_cast<u32>(cpuInstances.size()),
                                    doDxr ? render::ShadingMode::Render : render::ShadingMode::Solid,
                                    true, rw / 2, rh / 2, static_cast<f32>(Clock::nowSeconds()),
                                    false, &materials, doDxr, false);
            if (doDxr) {
                render::PathTracerSettings ptCfg{};
                ptCfg.denoiser    = uiState.ptDenoiser;
                ptCfg.dlssQuality = uiState.dlssQuality;
                ptCfg.sppPerFrame = std::clamp(cp.samples, 1u, 16u);
                ptCfg.maxBounces  = 4u;
                ptCfg.showGrid    = false;
                pathTracer.resetAccumulation();
                pathTracer.render(rcmd, 0u, offTargets, renderer, scene, renderCam, ptCfg, 1u);
            }
            dx12.submitFrameCommands(0u);
            dx12.waitIdle();
            auto rgba = renderer.readbackColorRgbaSync(offTargets);
            const bool saved = render::VisBufRenderer::saveRgbaToPngFile(chosen, rw, rh, rgba);
            offTargets.destroy(dx12);
            statusBanner = saved ? ("Rendered " + std::to_string(rw) + "x" + std::to_string(rh) + " PNG") : "Camera PNG render failed";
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
        case ui::EditorHostEvent::AnimSetKey:        statusBanner = cmdBus.dispatch("anim.setKey").message; break;
        case ui::EditorHostEvent::AnimDeleteKey:     statusBanner = cmdBus.dispatch("anim.deleteKey").message; break;
        case ui::EditorHostEvent::AnimRemoveTracks: {
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                scene.animation().removeAllTracksFor(scene.guids()[scene.toDense(sel)]);
                statusBanner = "Removed animation tracks";
                editorUi.showToast(statusBanner);
            }
            break;
        }
        case ui::EditorHostEvent::AnimTogglePlay:    statusBanner = cmdBus.dispatch("anim.togglePlay").message; break;
        case ui::EditorHostEvent::AnimToggleLoop:    statusBanner = cmdBus.dispatch("anim.toggleLoop").message; break;
        case ui::EditorHostEvent::AnimPrevKey: {
            const EntityId sel = scene.selectedEntity();
            const Guid128 g = (sel.isValid() && scene.isAlive(sel)) ? scene.guids()[scene.toDense(sel)] : Guid128{};
            const f64 f = scene.animation().findPrevKeyFrame(scene.animation().timeline().currentFrame, g);
            statusBanner = cmdBus.dispatch("anim.setFrame", {{"frame", f}}).message;
            break;
        }
        case ui::EditorHostEvent::AnimNextKey: {
            const EntityId sel = scene.selectedEntity();
            const Guid128 g = (sel.isValid() && scene.isAlive(sel)) ? scene.guids()[scene.toDense(sel)] : Guid128{};
            const f64 f = scene.animation().findNextKeyFrame(scene.animation().timeline().currentFrame, g);
            statusBanner = cmdBus.dispatch("anim.setFrame", {{"frame", f}}).message;
            break;
        }
        case ui::EditorHostEvent::ToggleDetachedView:
            if (detachedWin) {
                detachedTargets.destroy(dx12);
                detachedWin->destroy();
                detachedWin.reset();
            } else {
                detachedWin = std::make_unique<gpu::Win32Window>();
                if (detachedWin->create(dx12, L"Frame Native — Detached Viewport", 800, 600, true, false)) {
                    detachedTargets.resize(dx12, detachedWin->width(), detachedWin->height());
                } else {
                    detachedWin.reset();
                }
            }
            break;
        case ui::EditorHostEvent::OpenDetachedPane: {
            const u32 pIdx = std::min(editorUi.pendingDetachedPaneIdx(), 3u);
            detachedCam = panes[pIdx].cam;
            const std::wstring title = std::wstring(L"Frame Native — ") +
                                       (detachedCam.viewKind() == ViewKind::Top   ? L"Top (XZ)"
                                      : detachedCam.viewKind() == ViewKind::Right ? L"Right (XY)"
                                      : detachedCam.viewKind() == ViewKind::Front ? L"Front (YZ)"
                                                                                  : L"Perspective");
            if (!detachedWin) {
                detachedWin = std::make_unique<gpu::Win32Window>();
                if (detachedWin->create(dx12, title, 800, 600, true, false)) {
                    detachedTargets.resize(dx12, detachedWin->width(), detachedWin->height());
                } else {
                    detachedWin.reset();
                }
            } else {
                detachedWin->setTitle(title);
            }
            break;
        }
        default: break;
        }

        // 3. Viewport interaction (Quad-View aware, surface-anchored navigation, Component & Object Gizmo!)
        hoveredPaneIdx = paneIndexAt(in.mouseX, in.mouseY);
        if (!editorUi.wantsMouse(yogaUi) && !benchmarkMode) {
            // Activate inactive pane on pointer press or wheel (never on hover!)
            if (quadView && (in.leftJustPressed || in.middleJustPressed || in.rightClicked || std::abs(in.wheelDelta) > 1e-4f)) {
                activePaneIdx = hoveredPaneIdx;
            }

            ViewportCamera& activeCam = panes[activePaneIdx].cam;
            f32 lx = 0.0f, ly = 0.0f;
            u32 pw = 1, ph = 1;
            localMouseInPane(activePaneIdx, in.mouseX, in.mouseY, lx, ly, pw, ph);

            // Reconstruct GPU surface hit world point under cursor (works identically in Persp & Ortho!)
            const auto& pk = renderer.lastPick();
            bool  hasPickWorld = (pk.hitValid != 0u);
            Vec3d pickWorld{};
            if (hasPickWorld) {
                pickWorld = panes[hoveredPaneIdx].cam.positionWorld() +
                            Vec3d{pk.hitPosCamRel.x, pk.hitPosCamRel.y, pk.hitPosCamRel.z};
            }

            // Middle-press captures pre-pan pose; qualifying short middle-click restores it & toggles Quad-View!
            if (in.middleJustPressed) {
                prePanPose      = activeCam.capturePose();
                prePanPoseValid = true;
                panSurfaceDepth = hasPickWorld ? frame::length(pickWorld - activeCam.positionWorld()) : -1.0;
            }
            if (in.middleClicked) {
                if (prePanPoseValid) {
                    activeCam.restorePose(prePanPose);
                    prePanPoseValid = false;
                }
                quadView = !quadView;
                updatePaneRects();
                statusBanner = quadView ? "Quad-View" : (std::string("Single-View (") + viewKindLabel(panes[activePaneIdx].cam.viewKind()) + ")");
            } else if (gizmo.isSplineDragging()) {
                if (in.leftDown) {
                    gizmo.updateSplineDrag(scene, splineSel, activeCam, pw, ph, lx, ly, false, assets.canonical);
                } else {
                    u32 weldedV = kInvalidU32;
                    if (gizmo.endSplineDrag(scene, splineSel, &weldedV) && weldedV != kInvalidU32) {
                        statusBanner = "Auto-welded spline vertex #" + std::to_string(weldedV);
                    }
                }
            } else if (gizmo.isComponentDragging()) {
                EntityId ow{}; u32 mi = kInvalidU32;
                if (ensureComponentTopology(ow, mi)) {
                    if (in.leftDown) {
                        if (gizmo.updateComponentDrag(scene, assets.canonical[mi], compTopo, activeCam, pw, ph, lx, ly, false, assets.canonical)) {
                            assets.rebuildMesh(mi);
                            gpuMeshesDirty = true;
                            compTopoDirty  = true;
                        }
                    } else {
                        CanonicalMesh beforeMesh{};
                        u32 weldedVert = kInvalidU32;
                        if (gizmo.endComponentDrag(assets.canonical[mi], compSel, editMode, beforeMesh, &weldedVert)) {
                            commitMeshMutationWithUndo(mi, std::move(beforeMesh),
                                                       weldedVert != kInvalidU32 ? "Move & Auto-Weld Vertex" : "Edit Components");
                            if (weldedVert != kInvalidU32) statusBanner = "Auto-welded vertex #" + std::to_string(weldedVert);
                        }
                    }
                } else {
                    gizmo.clearHover();
                }
            } else if (gizmo.isDragging()) {
                if (in.leftDown) {
                    gizmo.updateDrag(scene, activeCam, pw, ph, lx, ly, false, assets.canonical);
                } else {
                    gizmo.endDrag(scene, cmdBus);
                }
            } else if (marqueeDragging) {
                marqueeRectPx.z = in.mouseX;
                marqueeRectPx.w = in.mouseY;
                if (!in.leftDown) {
                    marqueeDragging = false;
                    const Vec4f r = panes[activePaneIdx].rectPx;
                    const bool fullMain = (!quadView &&
                                           static_cast<u32>(std::max(1.0f, r.z - r.x)) == mainWin.width() &&
                                           static_cast<u32>(std::max(1.0f, r.w - r.y)) == mainWin.height());
                    render::ViewportTargets& pickTargets = fullMain ? mainTargets : panes[activePaneIdx].targets;
                    const u32 x0 = static_cast<u32>(std::clamp(std::min(marqueeRectPx.x, marqueeRectPx.z) - r.x, 0.0f, static_cast<f32>(pickTargets.width - 1)));
                    const u32 y0 = static_cast<u32>(std::clamp(std::min(marqueeRectPx.y, marqueeRectPx.w) - r.y, 0.0f, static_cast<f32>(pickTargets.height - 1)));
                    const u32 x1 = static_cast<u32>(std::clamp(std::max(marqueeRectPx.x, marqueeRectPx.z) - r.x, 0.0f, static_cast<f32>(pickTargets.width - 1)));
                    const u32 y1 = static_cast<u32>(std::clamp(std::max(marqueeRectPx.y, marqueeRectPx.w) - r.y, 0.0f, static_cast<f32>(pickTargets.height - 1)));
                    if (x1 > x0 + 3u && y1 > y0 + 3u) {
                        auto hits = renderer.marqueeSelectSync(pickTargets, x0, y0, x1, y1, renderer.uploadedInstanceCount());
                        std::string mode = in.shiftDown ? "add" : (in.ctrlDown ? "toggle" : "replace");
                        cmdBus.dispatch("scene.selectMany", {{"entities", std::move(hits)}, {"mode", mode}});
                        statusBanner = "GPU Marquee selected " + std::to_string(scene.selectedCount()) + " objs";
                    }
                }
            } else {
                EntityId compOwner{}; u32 compMeshIdx = kInvalidU32;
                const bool hasCompTarget = ensureComponentTopology(compOwner, compMeshIdx);
                const EntityId activeSplineId = syncSplineSelOwner();

                // Live hover hit-test on Spline, Component, or Object Gizmo
                if (activeSplineId.isValid() && !splineSel.empty()) {
                    const SplineNodeData* sd = scene.splineData(activeSplineId);
                    Vec3d spPivot{};
                    bool allowRS = false;
                    if (sd && spline_edit::computeSplineSelectionFrame(sd->cage, splineSel,
                                                                       scene.worldTransforms()[scene.toDense(activeSplineId)],
                                                                       spPivot, allowRS)) {
                        const Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                                ? Mat4d::polarDecomposeBasis(scene.worldTransforms()[scene.toDense(activeSplineId)])
                                                : Mat4d::identity();
                        gizmo.hitTestFrame(spPivot, basis, allowRS, allowRS, activeCam, pw, ph, uiState.effUiScale, lx, ly);
                    } else {
                        gizmo.clearHover();
                    }
                } else if (hasCompTarget) {
                    Vec3d compPivot{};
                    if (mesh_edit::computeComponentFrame(assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                         scene.worldTransforms()[scene.toDense(compOwner)], compPivot)) {
                        const bool loneVert = (editMode == mesh_edit::EditMode::Vertex && compSel.vertices.size() == 1);
                        Mat4d basis = (gizmo.coordSpace() == editor::CoordSpace::Object)
                                          ? scene.worldTransforms()[scene.toDense(compOwner)]
                                          : Mat4d::identity();
                        gizmo.hitTestFrame(compPivot, basis, !loneVert, !loneVert, activeCam, pw, ph, uiState.effUiScale, lx, ly);
                    } else {
                        gizmo.clearHover();
                    }
                } else {
                    gizmo.hitTest(scene, activeCam, pw, ph, uiState.effUiScale, lx, ly);
                }

                bool captured = false;
                if (in.leftJustPressed) {
                    if (splineDrawActive || splineLineCutActive) {
                        captured = false; // Handled on clean click release below
                    } else if (activeSplineId.isValid() && !splineSel.empty() &&
                        gizmo.beginSplineDrag(scene, activeSplineId, splineSel, activeCam, pw, ph, uiState.effUiScale, lx, ly)) {
                        captured = true;
                    } else if (hasCompTarget &&
                        gizmo.beginComponentDragEx(scene, compOwner, assets.canonical[compMeshIdx], compTopo, compSel, editMode,
                                                   activeCam, pw, ph, uiState.effUiScale, lx, ly,
                                                   softSelectionEnabled, softSelectionRadius, in.ctrlDown, in.shiftDown)) {
                        assets.rebuildMesh(compMeshIdx);
                        gpuMeshesDirty = true;
                        captured = true;
                    } else if (!hasCompTarget &&
                               gizmo.beginDrag(scene, activeCam, pw, ph, uiState.effUiScale, lx, ly, in.ctrlDown)) {
                        captured = true;
                    } else if (uiState.marqueeMode || (in.shiftDown && editMode == mesh_edit::EditMode::Object && !activeSplineId.isValid())) {
                        marqueeDragging = true;
                        marqueeRectPx   = {in.mouseX, in.mouseY, in.mouseX, in.mouseY};
                        captured = true;
                    }
                }

                if (!captured) {
                    const bool navHeld = (in.leftDown && in.dragged) || in.middleDown || in.rightDown;
                    mainWin.updateEdgePointerLock(navHeld);
                    if (in.leftDown && in.dragged) {
                        if (activeCam.isOrtho()) {
                            activeCam.pan(in.mouseDeltaX, in.mouseDeltaY, static_cast<f32>(ph));
                        } else {
                            activeCam.orbit(in.mouseDeltaX * 0.006, in.mouseDeltaY * 0.006);
                        }
                    } else if (in.middleDown || in.rightDown) {
                        activeCam.pan(in.mouseDeltaX, in.mouseDeltaY, static_cast<f32>(ph), panSurfaceDepth);
                    }
                    if (std::abs(in.wheelDelta) > 1e-4f) {
                        activeCam.zoomAtCursor(in.wheelDelta, lx, ly, pw, ph, hasPickWorld ? &pickWorld : nullptr);
                    }
                    if (in.rightClicked && !in.dragged) {
                        const Vec4f vpR = panes[activePaneIdx].rectPx;
                        if (in.mouseX >= vpR.x && in.mouseX <= vpR.z && in.mouseY >= vpR.y && in.mouseY <= vpR.w) {
                            editorUi.openViewportContextMenu(in.mouseX, in.mouseY, scene, editMode);
                        }
                    }
                    if (in.leftClicked && gizmo.hoveredPart() == editor::GizmoPart::None) {
                        bool handledSplineClick = false;
                        // A. Interactive Spline Draw from empty canvas (click-by-click, click start point to close loop!)
                        if (splineDrawActive) {
                            Vec3d rayO{}, rayD{};
                            activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                            Vec3d planeN{0.0, 1.0, 0.0};
                            Vec3d planePt{0.0, 0.0, 0.0};
                            if (activeCam.isOrtho()) {
                                const ViewKind vk = activeCam.viewKind();
                                planeN = (vk == ViewKind::Top) ? Vec3d{0.0, 1.0, 0.0}
                                       : (vk == ViewKind::Front ? Vec3d{0.0, 0.0, 1.0} : Vec3d{1.0, 0.0, 0.0});
                            }
                            if (splineDrawEntity.isValid() && scene.isAlive(splineDrawEntity) && splineDrawLastVert != kInvalidU32) {
                                if (const auto* sd = scene.splineData(splineDrawEntity); sd && splineDrawLastVert < sd->cage.vertices.size()) {
                                    planePt = scene.worldTransforms()[scene.toDense(splineDrawEntity)].transformPoint(sd->cage.vertices[splineDrawLastVert].pos);
                                }
                            }
                            const f64 denom = dot(rayD, planeN);
                            if (std::abs(denom) > 1e-8) {
                                const Vec3d hitW = rayO + rayD * (dot(planePt - rayO, planeN) / denom);
                                if (!splineDrawEntity.isValid() || !scene.isAlive(splineDrawEntity)) {
                                    EntityCreateDesc d{};
                                    d.name  = "Spline_" + std::to_string(scene.count() + 1);
                                    d.kind  = EntityKind::Spline;
                                    d.local = Mat4d::translation(hitW);
                                    d.splineData.cage.version = 4;
                                    d.splineData.cage.vertices.push_back({"v0", {0.0, 0.0, 0.0}});
                                    d.localSphere = {0.0f, 0.0f, 0.0f, 0.5f};
                                    splineDrawEntity   = scene.createEntityWithUndo(d, "Draw Spline");
                                    splineDrawLastVert = 0u;
                                    scene.selectSingle(splineDrawEntity);
                                    splineSel.clear();
                                    splineSel.selectVertex(0u, false, false);
                                    editorUi.scrollToSelected(scene);
                                    statusBanner = "Spline Draw: placed start point (click next, Enter/Esc finish)";
                                } else if (const auto* sd = scene.splineData(splineDrawEntity)) {
                                    const Mat4d& sw = scene.worldTransforms()[scene.toDense(splineDrawEntity)];
                                    const Vec3d hitL = Mat4d::inverseAffine(sw).transformPoint(hitW);
                                    // Close loop if clicking within 12 px of the chain's first vertex!
                                    bool closeLoop = false;
                                    if (sd->cage.vertices.size() >= 3) {
                                        Vec2f startPx{};
                                        if (activeCam.projectWorldToScreen(sw.transformPoint(sd->cage.vertices[0].pos), pw, ph, startPx)) {
                                            if (std::hypot(startPx.x - lx, startPx.y - ly) <= 12.0f * uiState.effUiScale) {
                                                closeLoop = true;
                                            }
                                        }
                                    }
                                    SplineNodeData next = *sd;
                                    const u32 nv = spline_edit::appendSplinePoint(next.cage, hitL, splineDrawLastVert, closeLoop, in.shiftDown);
                                    scene.setSplineData(splineDrawEntity, next, true);
                                    splineDrawLastVert = nv;
                                    splineSel.selectVertex(nv, false, false);
                                    if (closeLoop) {
                                        splineDrawActive   = false;
                                        splineDrawEntity   = EntityId::invalid();
                                        splineDrawLastVert = kInvalidU32;
                                        statusBanner       = "Closed drawn spline loop";
                                    } else {
                                        statusBanner = "Spline Draw: point #" + std::to_string(nv);
                                    }
                                }
                                handledSplineClick = true;
                            }
                        }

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
                                const Vec3d refW = sw.transformPoint(spline_edit::computeCageAabb(sd->cage).center().x != 0.0f
                                                                         ? Vec3d{spline_edit::computeCageAabb(sd->cage).center().x,
                                                                                 spline_edit::computeCageAabb(sd->cage).center().y,
                                                                                 spline_edit::computeCageAabb(sd->cage).center().z}
                                                                         : Vec3d{0.0, 0.0, 0.0});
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
                                if (unprojOnPlane(splineLineCutStartPx, cutA) && unprojOnPlane({lx, ly}, cutB)) {
                                    SplineNodeData next = *sd;
                                    const Vec3d viewDirL = normalize(invW.transformVector(planeN));
                                    const u32 cuts = spline_edit::splineLineCut(next.cage, cutA, cutB, viewDirL);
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

                        if (!handledSplineClick && activeSplineId.isValid()) {
                            if (const SplineNodeData* sd = scene.splineData(activeSplineId)) {
                                const Mat4d& sw = scene.worldTransforms()[scene.toDense(activeSplineId)];
                                auto projFn = [&](Vec3d wp, Vec2f& outPx) {
                                    return activeCam.projectWorldToScreen(wp, pw, ph, outPx);
                                };
                                const auto hit = spline_edit::pickSplineControl(sd->cage, splineSel, sw, projFn, lx, ly, 11.0f * uiState.effUiScale);
                                if (hit.kind == spline_edit::SplinePickKind::Handle) {
                                    splineSel.selectHandle({hit.index, hit.handleIsStart});
                                    handledSplineClick = true;
                                } else if (hit.kind == spline_edit::SplinePickKind::Vertex) {
                                    splineSel.selectVertex(hit.index, in.shiftDown, in.ctrlDown);
                                    handledSplineClick = true;
                                } else if (hit.kind == spline_edit::SplinePickKind::Segment) {
                                    if (in.ctrlDown) {
                                        SplineNodeData next = *sd;
                                        const u32 nv = spline_edit::subdivideSegmentAt(next.cage, hit.index, hit.segmentT);
                                        if (nv != kInvalidU32) {
                                            scene.setSplineData(activeSplineId, next, true);
                                            splineSel.selectVertex(nv, false, false);
                                            statusBanner = "Inserted spline point #" + std::to_string(nv);
                                        }
                                    } else {
                                        splineSel.selectSegment(hit.index, in.shiftDown, in.ctrlDown);
                                    }
                                    handledSplineClick = true;
                                } else if (in.altDown) {
                                    // Alt+Click appends a new point on the camera-facing plane through the last vertex!
                                    SplineNodeData next = *sd;
                                    const u32 fromV = !splineSel.vertices.empty() ? splineSel.vertices.back()
                                                      : (!next.cage.vertices.empty() ? static_cast<u32>(next.cage.vertices.size() - 1) : kInvalidU32);
                                    Vec3d rayO{}, rayD{};
                                    activeCam.screenToWorldRay(lx, ly, pw, ph, rayO, rayD);
                                    const Vec3d refW = (fromV != kInvalidU32) ? sw.transformPoint(next.cage.vertices[fromV].pos) : sw.translationVec();
                                    const Vec3f cf = activeCam.forward();
                                    const Vec3d planeN{cf.x, cf.y, cf.z};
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
                            }
                        }

                        if (!handledSplineClick && hasCompTarget) {
                            // Component mode picking via O(1) GPU VisBuf triangle resolution!
                            if (hasPickWorld && pk.entityRaw == compOwner.raw) {
                                const u32 localMl  = pk.meshletAndTri >> 8u;
                                const u32 localTri = pk.meshletAndTri & 0xFFu;
                                const u32 canonTri = assets.meshlets[compMeshIdx].resolveCanonicalTriangle(localMl, localTri);
                                const Vec3d localHitD = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(compOwner)]).transformPoint(pickWorld);
                                const Vec3f localHit{static_cast<f32>(localHitD.x), static_cast<f32>(localHitD.y), static_cast<f32>(localHitD.z)};
                                const auto hit = mesh_edit::pickComponentOnTriangle(assets.canonical[compMeshIdx], compTopo, canonTri, localHit);
                                if (meshLineCutActive && hit.valid) {
                                    meshLineCutPtsLocal.push_back(localHit);
                                    if (meshLineCutPtsLocal.size() >= 2) {
                                        CanonicalMesh before = assets.canonical[compMeshIdx];
                                        const Mat4d invW = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(compOwner)]);
                                        const Vec3f cf = activeCam.forward();
                                        const Vec3d vd = invW.transformVector({cf.x, cf.y, cf.z});
                                        const Vec3f vLoc{static_cast<f32>(vd.x), static_cast<f32>(vd.y), static_cast<f32>(vd.z)};
                                        const u32 added = mesh_edit::meshLineCut(assets.canonical[compMeshIdx], meshLineCutPtsLocal, vLoc);
                                        meshLineCutPtsLocal.clear();
                                        meshLineCutActive = false;
                                        if (added > 0) {
                                            commitMeshMutationWithUndo(compMeshIdx, std::move(before), "Mesh Line Cut");
                                            statusBanner = "Line Cut (+" + std::to_string(added) + " tris)";
                                        }
                                    } else {
                                        statusBanner = "Line Cut: click second point on mesh";
                                    }
                                } else if (editMode == mesh_edit::EditMode::Vertex && in.ctrlDown && hit.valid) {
                                    CanonicalMesh before = assets.canonical[compMeshIdx];
                                    u32 newV = kInvalidU32;
                                    if (mesh_edit::insertVertexOnTriangleOrEdge(assets.canonical[compMeshIdx], canonTri, localHit, true, newV)) {
                                        commitMeshMutationWithUndo(compMeshIdx, std::move(before), "Insert Vertex");
                                        compSel.selectVertex(newV, false, false);
                                        statusBanner = "Inserted vertex #" + std::to_string(newV);
                                    }
                                } else if (hit.valid) {
                                    if (editMode == mesh_edit::EditMode::Vertex)       compSel.selectVertex(hit.logicalVert, in.shiftDown, in.ctrlDown);
                                    else if (editMode == mesh_edit::EditMode::Edge)    compSel.selectEdge(hit.edge, in.shiftDown, in.ctrlDown);
                                    else if (editMode == mesh_edit::EditMode::Polygon) compSel.selectFace(hit.triIndex, in.shiftDown, in.ctrlDown);
                                }
                            } else if (!in.shiftDown && !in.ctrlDown) {
                                compSel.clear();
                            }
                        } else if (!handledSplineClick) {
                            const EntityId frontHit = pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid();
                            const EntityId resolved = stackPicker.resolveClick(
                                scene, assets.canonical, activeCam, pw, ph, lx, ly, frontHit);
                            if (resolved.isValid()) {
                                std::string mode = in.shiftDown ? "add" : (in.ctrlDown ? "toggle" : "replace");
                                cmdBus.dispatch("scene.select", {{"entity", resolved}, {"mode", mode}});
                                editorUi.scrollToSelected(scene);
                            } else if (!in.shiftDown && !in.ctrlDown) {
                                cmdBus.dispatch("scene.clearSelection");
                            }
                        }
                    }
                }
            }
        } else if (gizmo.isDragging() && !in.leftDown) {
            if (gizmo.isSplineDragging()) {
                gizmo.endSplineDrag(scene, splineSel);
            } else if (gizmo.isComponentDragging()) {
                EntityId ow{}; u32 mi = kInvalidU32;
                if (ensureComponentTopology(ow, mi)) {
                    CanonicalMesh beforeMesh{};
                    if (gizmo.endComponentDrag(assets.canonical[mi], compSel, editMode, beforeMesh)) {
                        commitMeshMutationWithUndo(mi, std::move(beforeMesh), "Edit Components");
                    }
                }
            } else {
                gizmo.endDrag(scene, cmdBus);
            }
        }

        if (detachedWin && !detachedWin->isMinimized()) {
            const auto& din = detachedWin->input();
            if (din.leftDown && din.dragged) detachedCam.orbit(din.mouseDeltaX * 0.006, din.mouseDeltaY * 0.006);
            else if (din.middleDown || din.rightDown) detachedCam.pan(din.mouseDeltaX, din.mouseDeltaY, static_cast<f32>(detachedWin->height()));
            if (std::abs(din.wheelDelta) > 1e-4f) detachedCam.zoom(din.wheelDelta);
        }

        if (editorUi.isScrubbing()) {
            mainWin.updateEdgePointerLock(in.leftDown);
        } else if (!in.leftDown && !in.middleDown && !in.rightDown) {
            mainWin.releasePointerLock();
        }

        // 4. Advance Timeline playback, step XPBD Spline Physics, poll External File Instances, evaluate dirty hierarchy, GPU SplinePatch & CAD generators!
        const f64 nowSecForPoll = Clock::nowSeconds();
        if (!benchmarkMode && scene.hasActiveGenerators() && (nowSecForPoll - lastFilePollSec) >= 0.5) {
            lastFilePollSec = nowSecForPoll;
            std::vector<u32> extChanged;
            const std::filesystem::path baseDir = currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path();
            if (fileInstanceMgr.syncExternalInstances(scene, assets.canonical, jobs, baseDir, false, extChanged, &statusBanner)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : extChanged) assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
            }
        }
        if (!benchmarkMode && scene.animation().timeline().playing) {
            scene.animation().advancePlayback(scene, static_cast<f64>(dtSec));
            if (scene.hasActivePhysics()) {
                std::vector<u32> physRebuilt;
                if (scene.stepSplinePhysics(static_cast<f64>(dtSec), assets.canonical, physRebuilt, gpuPatchFn)) {
                    while (assets.meshlets.size() < assets.canonical.size()) {
                        const u32 idx = static_cast<u32>(assets.meshlets.size());
                        assets.spheres.push_back(assets.canonical[idx].sphere);
                        assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                    }
                    for (u32 mi : physRebuilt) assets.rebuildMesh(mi);
                    gpuMeshesDirty = true;
                }
            }
        }
        scene.evaluateHierarchy(jobs);
        if (lookThroughCamera && activeCameraEntity.isValid() && scene.isAlive(activeCameraEntity)) {
            syncViewportFromCameraEntity(activeCameraEntity, panes[activePaneIdx].cam);
        }
        if (scene.hasCadGenerators()) {
            std::vector<u32> rebuiltMeshes;
            if (scene.evaluateCadGenerators(assets.canonical, rebuiltMeshes, gpuPatchFn)) {
                while (assets.meshlets.size() < assets.canonical.size()) {
                    const u32 idx = static_cast<u32>(assets.meshlets.size());
                    assets.spheres.push_back(assets.canonical[idx].sphere);
                    assets.meshlets.push_back(buildMeshlets(assets.canonical[idx]));
                }
                for (u32 mi : rebuiltMeshes) assets.rebuildMesh(mi);
                gpuMeshesDirty = true;
            }
        }
        if (gpuMeshesDirty) syncGpuMeshes();
        materials.syncFromScene(scene, currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path());
        scene.setSurfaceClonerMeshes(assets.canonical);
        const Vec3d rebaseFocus = panes[activePaneIdx].cam.isOrtho()
                                      ? panes[activePaneIdx].cam.targetWorld()
                                      : panes[activePaneIdx].cam.positionWorld();
        const bool fullUpload = scene.syncGpuInstances(rebaseFocus, jobs, cpuInstances, dirtySlots);
        scene.collectGpuLights(gpuLights);

        const u32 activeInstanceCount = static_cast<u32>(cpuInstances.size());
        const u32 frameIdx = static_cast<u32>(frameCounter % gpu::kFramesInFlight);
        auto* cmd = dx12.beginFrameCommands(frameIdx);
        renderer.readCompletedReadbacks(frameIdx);

        if (!editorUi.wantsMouse(yogaUi) && !gizmo.isDragging() && !benchmarkMode) {
            const auto& pk = renderer.lastPick();
            scene.setHovered(pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid());
        }

        renderer.syncInstances(cmd, frameIdx, cpuInstances, fullUpload, dirtySlots);
        renderer.syncLights(cmd, frameIdx, gpuLights);

        streamline.markSimulationEnd();
        streamline.markRenderSubmitStart();

        const bool useDxrRender = render::isRenderShadingMode(uiState.shadingMode) && pathTracer.isSupported();
        const f32  timeSec      = static_cast<f32>(Clock::nowSeconds());

        const Vec4f apRectRender = panes[activePaneIdx].rectPx;
        const u32   apRenderW    = static_cast<u32>(std::max(1.0f, apRectRender.z - apRectRender.x));
        const u32   apRenderH    = static_cast<u32>(std::max(1.0f, apRectRender.w - apRectRender.y));
        const bool  useDirectMainTarget = (!quadView && apRenderW == mainWin.width() && apRenderH == mainWin.height());

        if (!useDirectMainTarget) {
            // Clear mainTargets.colorTex to exact Frame HTML #101010 before compositing #vp panes + #panel + #frame-curves
            const float clearBg[4] = {16.0f / 255.0f, 16.0f / 255.0f, 16.0f / 255.0f, 1.0f};
            cmd->ClearRenderTargetView(dx12.rtvHeap().cpu(mainTargets.colorTex.rtvIndex), clearBg, 0, nullptr);
        }

        if (!quadView) {
            ViewportCamera& cam = panes[activePaneIdx].cam;
            render::ViewportTargets& dstTargets = useDirectMainTarget ? mainTargets : panes[activePaneIdx].targets;
            const f32 aspect = static_cast<f32>(dstTargets.width) / static_cast<f32>(std::max(dstTargets.height, 1u));
            cam.updateMatrices(aspect, scene.gpuOrigin());

            f32 lx = 0.0f, ly = 0.0f; u32 pw = 1, ph = 1;
            localMouseInPane(activePaneIdx, in.mouseX, in.mouseY, lx, ly, pw, ph);
            const u32 cursorX = static_cast<u32>(std::clamp(lx, 0.0f, static_cast<f32>(std::max(dstTargets.width, 1u) - 1u)));
            const u32 cursorY = static_cast<u32>(std::clamp(ly, 0.0f, static_cast<f32>(std::max(dstTargets.height, 1u) - 1u)));

            renderer.renderViewport(cmd,
                                    frameIdx,
                                    dstTargets,
                                    nullptr,
                                    cam,
                                    scene.gpuOrigin(),
                                    activeInstanceCount,
                                    uiState.shadingMode,
                                    uiState.enableHiZ,
                                    benchmarkMode ? (dstTargets.width / 2) : cursorX,
                                    benchmarkMode ? (dstTargets.height / 2) : cursorY,
                                    timeSec,
                                    uiState.enableAutoLod,
                                    &materials,
                                    useDxrRender,
                                    true);

            if (useDxrRender) {
                render::PathTracerSettings ptCfg{};
                ptCfg.denoiser      = uiState.ptDenoiser;
                ptCfg.dlssQuality   = uiState.dlssQuality;
                ptCfg.sppPerFrame   = initialSpp;
                ptCfg.maxBounces    = 4u;
                ptCfg.enableGround  = true;
                ptCfg.showGrid      = !hideUi;
                ptCfg.showWireframe = (uiState.shadingMode == render::ShadingMode::RenderWire);
                ptCfg.showIsoparms  = (uiState.shadingMode == render::ShadingMode::RenderIsoparms);
                ptCfg.enableAtrous  = true;
                ptCfg.envRevision   = materials.envRevision();
                pathTracer.render(cmd, frameIdx, dstTargets, renderer, scene, cam, ptCfg, 0u);
            }

            if (!useDirectMainTarget) {
                render::VisBufRenderer::copyColorRegion(
                    cmd,
                    mainTargets.colorTex.resource.Get(),
                    static_cast<u32>(apRectRender.x),
                    static_cast<u32>(apRectRender.y),
                    dstTargets);
            }
        } else {
            // 4-Pane Quad-View: render all 4 cameras (Persp/Top/Front/Right) into their own ViewportTargets,
            // writing pick/stats from the hovered pane, then blit each quadrant into mainTargets.colorTex!
            for (u32 pi = 0; pi < 4; ++pi) {
                auto& p = panes[pi];
                if (p.targets.width == 0 || p.targets.height == 0) continue;
                const f32 aspect = static_cast<f32>(p.targets.width) / static_cast<f32>(p.targets.height);
                p.cam.updateMatrices(aspect, scene.gpuOrigin());

                f32 lx = 0.0f, ly = 0.0f; u32 pw = 1, ph = 1;
                localMouseInPane(pi, in.mouseX, in.mouseY, lx, ly, pw, ph);
                const u32 cx = static_cast<u32>(std::clamp(lx, 0.0f, static_cast<f32>(p.targets.width - 1)));
                const u32 cy = static_cast<u32>(std::clamp(ly, 0.0f, static_cast<f32>(p.targets.height - 1)));

                const bool paneUseDxr = useDxrRender && (pi == activePaneIdx);
                renderer.renderViewport(cmd,
                                        frameIdx,
                                        p.targets,
                                        nullptr,
                                        p.cam,
                                        scene.gpuOrigin(),
                                        activeInstanceCount,
                                        paneUseDxr ? uiState.shadingMode
                                                   : (useDxrRender ? render::ShadingMode::SolidWire : uiState.shadingMode),
                                        uiState.enableHiZ,
                                        cx,
                                        cy,
                                        timeSec,
                                        uiState.enableAutoLod,
                                        &materials,
                                        paneUseDxr,
                                        pi == hoveredPaneIdx);

                if (paneUseDxr) {
                    render::PathTracerSettings ptCfg{};
                    ptCfg.denoiser      = uiState.ptDenoiser;
                    ptCfg.dlssQuality   = uiState.dlssQuality;
                    ptCfg.sppPerFrame   = initialSpp;
                    ptCfg.maxBounces    = 4u;
                    ptCfg.enableGround  = true;
                    ptCfg.showGrid      = !hideUi;
                    ptCfg.showWireframe = (uiState.shadingMode == render::ShadingMode::RenderWire);
                    ptCfg.showIsoparms  = (uiState.shadingMode == render::ShadingMode::RenderIsoparms);
                    ptCfg.enableAtrous  = true;
                    ptCfg.envRevision   = materials.envRevision();
                    pathTracer.render(cmd, frameIdx, p.targets, renderer, scene, p.cam, ptCfg, 0u);
                }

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

        // Detached secondary OS window sharing the exact same DX12 device & command list!
        if (detachedWin && !detachedWin->isMinimized() && detachedTargets.width > 0) {
            const f32 detAspect = static_cast<f32>(detachedWin->width()) / static_cast<f32>(detachedWin->height());
            detachedCam.updateMatrices(detAspect, scene.gpuOrigin());
            renderer.renderViewport(cmd,
                                    frameIdx,
                                    detachedTargets,
                                    detachedWin->currentBackBuffer(),
                                    detachedCam,
                                    scene.gpuOrigin(),
                                    activeInstanceCount,
                                    uiState.shadingMode,
                                    uiState.enableHiZ,
                                    detachedWin->width() / 2,
                                    detachedWin->height() / 2,
                                    timeSec,
                                    uiState.enableAutoLod,
                                    &materials,
                                    false,
                                    false);
            auto detPresent = gpu::Dx12Context::makeTextureBarrier(
                detachedWin->currentBackBuffer(),
                D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_NONE,
                D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_NO_ACCESS,
                D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_PRESENT);
            gpu::Dx12Context::emitBarriers(cmd, {}, {&detPresent, 1});
        }

        dx12.submitFrameCommands(frameIdx);
        streamline.markRenderSubmitEnd();
        streamline.markPresentStart();
        mainWin.present(uiState.vsync);
        streamline.markPresentEnd();
        if (detachedWin && !detachedWin->isMinimized()) detachedWin->present(false);

        const f64 cpuMs = Clock::nowMs() - frameStartMs;
        if (benchmarkMode && frameCounter >= 15) {
            benchGpuSum += dx12.profiler().totalGpuMs();
            benchCpuSum += cpuMs;
            ++benchSamples;
        }

        ++frameCounter;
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
            if (!screenshotPath.empty()) {
                auto rgba = renderer.readbackColorRgbaSync(mainTargets);
                if (lowerExtension(screenshotPath) == ".png") {
                    render::VisBufRenderer::saveRgbaToPngFile(screenshotPath, mainTargets.width, mainTargets.height, rgba);
                } else {
                    writeBmpRgba(screenshotPath, mainTargets.width, mainTargets.height, rgba);
                }
                std::printf("Saved screenshot: %s\n", screenshotPath.string().c_str());
            }
            break;
        }
    }

    dx12.waitIdle();
    for (auto& p : panes) p.targets.destroy(dx12);
    if (detachedWin) {
        detachedTargets.destroy(dx12);
        detachedWin->destroy();
    }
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

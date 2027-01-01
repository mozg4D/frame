#include "viewport_tools.hpp"
#include "editor/inspection.hpp"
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

static editor::PointBounds selectionBounds(const SceneStore& scene, const SceneAssets& assets,
                                            EntityId rootId, const ViewportCamera& cam,
                                            u32 paneH, editor::PointBounds bounds) {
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
        bounds = {};
        expandEntitySlot(rootSlot, Mat4d::mulAffine(symOcc.sourceToOcc, scene.worldTransforms()[rootSlot]));
    } else if (bounds.empty()) {
        expandEntitySlot(rootSlot, scene.worldTransforms()[rootSlot]);
        if (!scene.childrenOf(rootId).empty()) {
            for (EntityId id : scene.subtreeOf(rootId)) {
                if (id == rootId || !scene.isAlive(id)) continue;
                const u32 slot = scene.toDense(id);
                expandEntitySlot(slot, scene.worldTransforms()[slot]);
            }
        }
    }
    if (bounds.empty()) {
        const Vec3d p = scene.worldTransforms()[rootSlot].translationVec();
        const f64 r = std::max(1e-5, cam.worldPerPixelAt(p, std::max(paneH, 1u)) * 12.0);
        bounds.add({p.x - r, p.y - r, p.z - r});
        bounds.add({p.x + r, p.y + r, p.z + r});
    }
    return bounds;
}

editor::gizmo_math::BoundsFlashView boundsFlashPane(const ViewportCamera& cam, Vec4f rect, f32 uiScale) {
    const auto axis = [](Vec3f p) { return Vec3d{p.x, p.y, p.z}; };
    const editor::view::CameraBasis basis{axis(cam.right()), axis(cam.up()), axis(cam.forward())};
    const auto w = std::max<f64>(rect.z - rect.x, 1.0), h = std::max<f64>(rect.w - rect.y, 1.0);
    const f64 half = cam.isOrtho() ? cam.orthoHalfHeight() : std::tan(cam.fovYRad() * 0.5);
    return {{basis, {}, 0, 0, half, w, h, cam.isOrtho(), cam.positionWorld(), 1, 0},
            cam.nearPlane(), cam.farPlane(), {rect.x, rect.y}, std::max(1.0f, uiScale)};
}

void appendProjectedBoundsFlashBox(Vec3d lo, Vec3d hi, const editor::gizmo_math::BoundsFlashView& view,
                                   u8 alpha, editor::GizmoDrawList& out) {
    editor::gizmo_math::BoundsFlashEdges edges;
    const auto n = editor::gizmo_math::clipProjectedBoundsFlash(view, lo, hi, edges);
    const u32 color = packRgba8(0xFFu, 0xDAu, 0x00u, alpha);
    for (u32 i = 0; i < n; ++i) {
        const auto& [a, b] = edges[i];
        out.lines.push_back({{static_cast<f32>(a.x), static_cast<f32>(a.y)},
                             {static_cast<f32>(b.x), static_cast<f32>(b.y)}, view.insetPx, color});
    }
}

void appendSelectionBoundsFlashForPane(const SceneStore& scene, const SceneAssets& assets,
                                       const ViewportCamera& cam, Vec4f paneRectPx,
                                       f32 uiScale, u8 alphaByte, editor::GizmoDrawList& out) {
    if (!alphaByte || !scene.selectedCount()) return;
    const auto& roots = scene.selectedTransformRootsCached();
    const auto view = boundsFlashPane(cam, paneRectPx, uiScale);
    // Scan published occurrences once, independent of the number of generators.
    std::unordered_map<decltype(EntityId{}.raw), editor::PointBounds> generators;
    if (scene.hasActiveGenerators()) {
        for (auto id : roots) if (scene.isAlive(id)) {
            const auto kind = scene.kinds()[scene.toDense(id)];
            if (kind == EntityKind::Instance || kind == EntityKind::Symmetry || kind == EntityKind::Cloner)
                generators.try_emplace(id.raw);
        }
        if (!generators.empty()) for (const auto& occ : scene.lastEvaluatedOccurrences()) {
            if (occ.meshIndex >= assets.canonical.size()) continue;
            auto it = generators.find(occ.ownerId.raw);
            if (it == generators.end()) continue;
            const auto& mesh = assets.canonical[occ.meshIndex];
            if (editor::PointBounds::valid(mesh.bounds)) it->second.addBox(occ.world, mesh.bounds);
        }
    }
    for (auto id : roots) if (scene.isAlive(id)) {
        const auto it = generators.find(id.raw);
        const auto box = selectionBounds(scene, assets, id, cam, static_cast<u32>(view.projection.height),
            it == generators.end() ? editor::PointBounds{} : it->second);
        if (!box.empty()) appendProjectedBoundsFlashBox(box.min, box.max, view, alphaByte, out);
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

static void framePane(ViewportCamera& cam, bool hasBounds, Vec3d lo, Vec3d hi) {
    if (hasBounds) cam.frameBounds(lo, hi);
    else if (cam.isOrtho()) cam.setOrthoCenterAndHalfHeight({0.0, 1.0, 0.0}, 8.0);
    else cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
}

void frameSelectionOrScene(const SceneStore& scene, ViewportCamera& cam) {
    Vec3d lo{}, hi{};
    const bool any = computeSelectionOrSceneBoundsD(scene, lo, hi);
    framePane(cam, any, lo, hi);
}

void frameAllPanes(const SceneStore& scene, std::array<ViewportPane, 4>& panes) {
    Vec3d lo{}, hi{};
    const bool any = computeSelectionOrSceneBoundsD(scene, lo, hi);
    for (auto& p : panes) framePane(p.cam, any, lo, hi);
}

} // namespace frame::app

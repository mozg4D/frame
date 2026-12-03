#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "editor/selection_tools.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/primitives.hpp"
#include "geometry/spline_patch.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "io/hash_codec.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/material_system.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include "ui/editor_ui.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/yoga_ui.hpp"

#include <algorithm>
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
};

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

void frameSelectionOrScene(const SceneStore& scene, ViewportCamera& cam) {
    Aabb3f box{};
    bool any = false;
    auto expandSlot = [&](u32 slot) {
        if (scene.meshIndices()[slot] == kInvalidU32) return;
        const auto& ls = scene.localSpheres()[slot];
        const Mat4d& w = scene.worldTransforms()[slot];
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f32 r = static_cast<f32>(std::max(static_cast<f64>(ls.r) * w.maxAxisScale(), 0.25));
        box.expand({static_cast<f32>(wc.x) - r, static_cast<f32>(wc.y) - r, static_cast<f32>(wc.z) - r});
        box.expand({static_cast<f32>(wc.x) + r, static_cast<f32>(wc.y) + r, static_cast<f32>(wc.z) + r});
        any = true;
    };

    if (scene.selectedCount() > 0) {
        for (EntityId id : scene.selectedEntities()) {
            if (scene.isAlive(id)) expandSlot(scene.toDense(id));
        }
    }
    if (!any) {
        const u32 lim = std::min<u32>(scene.count(), 4096u);
        for (u32 i = 0; i < lim; ++i) expandSlot(i);
    }
    if (any) {
        const Vec3f c = box.center();
        cam.frameBounds({c.x, c.y, c.z}, std::max(box.radius() * 1.45f, 0.5f));
    } else {
        cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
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
    bool initialRender   = false;
    bool initialRenderW  = false;
    bool selectFirst     = false;
    bool hideUi          = false;
    u32  initialSpp      = 1;
    u32  benchmarkFrames = 90;
    gpu::DlssQuality initialDlssQuality = gpu::DlssQuality::Quality;
    render::PathTracerDenoiser initialDenoiser = render::PathTracerDenoiser::AutoDlssRR;
    std::filesystem::path screenshotPath;
    std::filesystem::path openHashPath;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--debug-gpu") enableDebugGpu = true;
        else if (arg == "--benchmark") benchmarkMode = true;
        else if (arg == "--static-cam") staticCamera = true;
        else if (arg == "--overview") overviewCamera = true;
        else if (arg == "--lod") initialAutoLod = true;
        else if (arg == "--solid") initialSolid = true;
        else if (arg == "--render") initialRender = true;
        else if (arg == "--render-wire") initialRenderW = true;
        else if (arg == "--select-first") selectFirst = true;
        else if (arg == "--no-ui") hideUi = true;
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
            openHashPath = std::filesystem::path(arg.substr(7));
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
    if (!mainWin.create(dx12, L"Frame Native — DX12 Editor & DXR Path Tracer", 1440, 860, true, true)) {
        std::fprintf(stderr, "Failed to create main Win32 window\n");
        return 1;
    }

    render::VisBufRenderer renderer;
    renderer.init(dx12, shaderDir);

    render::DxrPathTracer pathTracer;
    pathTracer.init(dx12, shaderDir);

    render::MaterialSystem materials;
    materials.init(dx12);

    ui::UiRenderer uiRenderer;
    uiRenderer.init(dx12, shaderDir);
    ui::YogaUiContext yogaUi;
    ui::EditorUi      editorUi;

    SceneStore             scene;
    SceneAssets            assets;
    ViewportCamera         mainCam;
    editor::CommandBus     cmdBus;
    editor::TransformGizmo gizmo;
    editor::ClickStackPicker stackPicker;
    editor::GizmoDrawList  gizmoDrawList;

    editor::registerCoreSceneCommands(cmdBus, scene);

    std::filesystem::path currentFilePath = openHashPath;
    std::string statusBanner;

    auto loadHashSceneFromDisk = [&](const std::filesystem::path& path) -> bool {
        hash::HashDocument doc{};
        std::string err;
        if (!hash::loadHashFile(path, doc, &err)) {
            statusBanner = "Open failed: " + err;
            std::fprintf(stderr, "[HASH] Failed to open %s: %s\n", path.string().c_str(), err.c_str());
            return false;
        }
        std::vector<CanonicalMesh> hashMeshes;
        hash::HashImportResult imp{};
        hash::importHashToScene(doc, scene, hashMeshes, jobs, imp, 0.001);

        materials.clearTextures();
        assets.clear();
        for (auto& cm : hashMeshes) assets.addMesh(std::move(cm));
        if (assets.meshlets.empty()) buildDefaultPrimitiveAssets(assets);
        renderer.uploadMeshes(assets.meshlets);
        if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);

        currentFilePath = path;
        editorUi.resetForNewScene();
        stackPicker.reset();

        if (imp.importedMeshes > 0) {
            const Vec3f c = imp.worldBounds.center();
            const f32   r = std::max(imp.worldBounds.radius(), 0.5f);
            mainCam.frameBounds({c.x, c.y, c.z}, r * 1.45);
        } else {
            mainCam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.65, 0.36, 12.0);
        }

        statusBanner = "Opened " + path.filename().string() + " (" + std::to_string(imp.importedMaterials) + " mats, " +
                       std::to_string(imp.importedFaceMasks) + " masks)";
        std::printf("[HASH] Loaded %s: %u entities, %u meshes (%u SplinePatches), %u mats, %u assets, %u masks\n",
                    path.string().c_str(), imp.importedEntities, imp.importedMeshes, imp.evaluatedSplines,
                    imp.importedMaterials, imp.importedAssets, imp.importedFaceMasks);
        return true;
    };

    auto saveHashSceneToDisk = [&](const std::filesystem::path& path) -> bool {
        std::vector<u8> bytes;
        if (!hash::exportSceneToHash(scene, assets.canonical, bytes, 1000.0, true)) {
            statusBanner = "Save failed: encode error";
            return false;
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out.good()) {
            statusBanner = "Save failed: IO error";
            return false;
        }
        currentFilePath = path;
        statusBanner = "Saved " + path.filename().string() + " (" + std::to_string(bytes.size() / 1024) + " KB)";
        return true;
    };

    auto spawnPrimitive = [&](const std::string& kind) {
        CanonicalMesh cm{};
        if (kind == "box")         cm = primitives::makeBeveledBox(1.2f, 1.2f, 1.2f, 0.1f);
        else if (kind == "sphere") cm = primitives::makeSphere(0.65f, 28, 16);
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
        renderer.uploadMeshes(assets.meshlets);
        if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);

        EntityCreateDesc d{};
        d.name        = assets.canonical[mIdx].name + "_" + std::to_string(scene.count() + 1);
        d.local       = Mat4d::translation(mainCam.targetWorld());
        d.meshIndex   = mIdx;
        d.localSphere = assets.spheres[mIdx];
        if (!scene.materials().empty()) {
            d.materialId = std::min(editorUi.activeMaterialIndex(), static_cast<u32>(scene.materials().size()) - 1u);
            d.colorRgba8 = scene.materials()[d.materialId].previewRgba8();
        } else {
            d.colorRgba8 = packRgba8(130, 188, 236, 255);
        }
        const EntityId eid = scene.createEntity(d);
        scene.evaluateHierarchy(jobs);
        cmdBus.dispatch("scene.select", {{"entity", eid}, {"mode", std::string("replace")}});
        editorUi.scrollToSelected(scene);
        statusBanner = "Created " + d.name;
    };

    // Register high-level host commands on CommandBus (accessible to UI, hotkeys, future plugins & AI!)
    cmdBus.registerCommand(
        {"file.openHash", "Open a Frame binary .hash scene", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {loadHashSceneFromDisk(std::filesystem::path(p)), statusBanner};
        });
    cmdBus.registerCommand(
        {"file.saveHash", "Save current scene to binary .hash", {{"path", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& p = *editor::CommandBus::getArg<std::string>(args, "path");
            return {saveHashSceneToDisk(std::filesystem::path(p)), statusBanner};
        });
    cmdBus.registerCommand(
        {"scene.createPrimitive", "Create a primitive or SplinePatch at camera target", {{"kind", editor::ArgType::String, true}}},
        [&](const editor::CommandArgs& args) -> editor::CommandResult {
            const auto& k = *editor::CommandBus::getArg<std::string>(args, "kind");
            spawnPrimitive(k);
            return {true, statusBanner, scene.selectedEntity()};
        });
    cmdBus.registerCommand(
        {"view.frameSelection", "Frame viewport camera around current selection or scene", {}},
        [&](const editor::CommandArgs&) -> editor::CommandResult {
            frameSelectionOrScene(scene, mainCam);
            return {true, "Camera framed"};
        });

    // Initial scene boot
    if (!openHashPath.empty()) {
        if (!loadHashSceneFromDisk(openHashPath)) return 1;
    } else {
        populateStressScene(scene, assets, renderer, initialCount, jobs);
        if (pathTracer.isSupported()) pathTracer.syncMeshes(assets.meshlets, renderer);
        if (overviewCamera) mainCam.setTargetAndAngles({0.0, 5.0, 0.0}, 0.65, 0.58, 420.0);
        else                mainCam.setTargetAndAngles({0.0, 5.2, 0.0}, 0.65, 0.34, 28.0);
    }

    if (selectFirst && scene.count() > 0) {
        cmdBus.dispatch("scene.select", {{"entity", scene.entityIds()[0]}, {"mode", std::string("replace")}});
    }

    std::vector<GpuInstanceData> cpuInstances;
    std::vector<u32>             dirtySlots;

    render::ViewportTargets mainTargets;
    mainTargets.resize(dx12, mainWin.width(), mainWin.height());

    std::unique_ptr<gpu::Win32Window> detachedWin;
    render::ViewportTargets detachedTargets;
    ViewportCamera detachedCam;
    detachedCam.setTargetAndAngles({0.0, 5.0, 0.0}, -0.85, 0.55, 65.0);

    ui::EditorUiState uiState{};
    if (initialRenderW)     uiState.shadingMode = render::ShadingMode::RenderWire;
    else if (initialRender) uiState.shadingMode = render::ShadingMode::Render;
    else if (initialSolid)  uiState.shadingMode = render::ShadingMode::Solid;
    else                    uiState.shadingMode = render::ShadingMode::SolidWire;
    uiState.enableHiZ     = true;
    uiState.enableAutoLod = initialAutoLod;
    uiState.vsync         = !benchmarkMode;
    uiState.ptDenoiser    = initialDenoiser;
    uiState.dlssQuality   = initialDlssQuality;
    uiState.reflexMode    = streamline.reflexMode();
    uiState.slCaps        = streamline.caps();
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

        const f64 frameStartMs = Clock::nowMs();
        streamline.beginFrame(static_cast<u32>(frameCounter), !benchmarkMode && uiState.reflexMode > 0);
        const f32 dtSec = static_cast<f32>(std::clamp((frameStartMs - lastTimeMs) * 0.001, 0.0001, 0.1));
        lastTimeMs = frameStartMs;
        uiState.smoothedFps = uiState.smoothedFps * 0.92f + (1.0f / std::max(dtSec, 1e-4f)) * 0.08f;
        uiState.osDpiScale  = mainWin.dpiScale();
        uiState.effUiScale  = mainWin.dpiScale() * userUiScale;
        uiState.hasDetached = (detachedWin != nullptr);
        uiState.ptStatus    = pathTracer.status();
        uiState.slCaps      = streamline.caps();
        uiState.statusText  = statusBanner;

        if (benchmarkMode && !staticCamera) {
            mainCam.orbit(0.012, 0.0);
        }

        const auto& in = mainWin.input();

        // 1. Keyboard shortcuts (disabled while typing inside a numeric Attribute field!)
        if (!editorUi.isEditingText() && !benchmarkMode) {
            if (in.ctrlDown && in.keyPressed == 'Z') {
                if (in.shiftDown) cmdBus.dispatch("history.redo");
                else              cmdBus.dispatch("history.undo");
            } else if (in.ctrlDown && in.keyPressed == 'Y') {
                cmdBus.dispatch("history.redo");
            } else if (in.ctrlDown && in.keyPressed == 'O') {
                std::filesystem::path chosen;
                if (gpu::Win32Window::showOpenHashDialog(mainWin.hwnd(), chosen)) {
                    cmdBus.dispatch("file.openHash", {{"path", chosen.string()}});
                }
            } else if (in.ctrlDown && in.keyPressed == 'S') {
                std::filesystem::path chosen;
                const std::wstring defName = currentFilePath.empty() ? L"scene.hash" : currentFilePath.filename().wstring();
                if (gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) {
                    cmdBus.dispatch("file.saveHash", {{"path", chosen.string()}});
                }
            } else {
                switch (in.keyPressed) {
                case '1': uiState.shadingMode = render::ShadingMode::Solid; break;
                case '2': uiState.shadingMode = render::ShadingMode::SolidWire; break;
                case '3': uiState.shadingMode = render::ShadingMode::Meshlets; break;
                case '4': uiState.shadingMode = render::ShadingMode::MotionVectors; break;
                case '5': uiState.shadingMode = render::ShadingMode::Curvature; break;
                case '6': uiState.shadingMode = render::ShadingMode::Render; break;
                case '7': uiState.shadingMode = render::ShadingMode::RenderWire; break;
                case 'R': cycleDlssMode(); break;
                case 'H': uiState.enableHiZ = !uiState.enableHiZ; break;
                case 'P': gizmo.togglePivotEdit(); break;
                case 'M': uiState.marqueeMode = !uiState.marqueeMode; break;
                case 'Z': cmdBus.dispatch("view.frameSelection"); break;
                case VK_DELETE: cmdBus.dispatch("scene.deleteSelected"); break;
                case VK_OEM_PLUS:  userUiScale = std::min(userUiScale + 0.125f, 2.0f); break;
                case VK_OEM_MINUS: userUiScale = std::max(userUiScale - 0.125f, 0.75f); break;
                case VK_ESCAPE:
                    if (gizmo.isDragging()) {
                        gizmo.cancelDrag(scene);
                    } else if (marqueeDragging) {
                        marqueeDragging = false;
                    } else {
                        cmdBus.dispatch("scene.clearSelection");
                    }
                    break;
                default: break;
                }
            }
        }

        // 2. Build 3D Gizmo draw list & update Editor Yoga UI
        gizmo.buildDrawList(scene, mainCam, mainWin.width(), mainWin.height(), uiState.effUiScale, gizmoDrawList);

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
            marqueeDragging,
            marqueeRectPx);

        switch (hostEv) {
        case ui::EditorHostEvent::OpenHash: {
            std::filesystem::path chosen;
            if (gpu::Win32Window::showOpenHashDialog(mainWin.hwnd(), chosen)) {
                cmdBus.dispatch("file.openHash", {{"path", chosen.string()}});
            }
            break;
        }
        case ui::EditorHostEvent::SaveHash: {
            std::filesystem::path chosen;
            const std::wstring defName = currentFilePath.empty() ? L"scene.hash" : currentFilePath.filename().wstring();
            if (gpu::Win32Window::showSaveHashDialog(mainWin.hwnd(), chosen, defName)) {
                cmdBus.dispatch("file.saveHash", {{"path", chosen.string()}});
            }
            break;
        }
        case ui::EditorHostEvent::Undo:              cmdBus.dispatch("history.undo"); break;
        case ui::EditorHostEvent::Redo:              cmdBus.dispatch("history.redo"); break;
        case ui::EditorHostEvent::CreateBox:         cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("box")}}); break;
        case ui::EditorHostEvent::CreateSphere:      cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("sphere")}}); break;
        case ui::EditorHostEvent::CreateSplinePatch: cmdBus.dispatch("scene.createPrimitive", {{"kind", std::string("patch")}}); break;
        case ui::EditorHostEvent::SetModeSolid:      uiState.shadingMode = render::ShadingMode::Solid; break;
        case ui::EditorHostEvent::SetModeWire:       uiState.shadingMode = render::ShadingMode::SolidWire; break;
        case ui::EditorHostEvent::SetModeMeshlets:   uiState.shadingMode = render::ShadingMode::Meshlets; break;
        case ui::EditorHostEvent::SetModeMotion:     uiState.shadingMode = render::ShadingMode::MotionVectors; break;
        case ui::EditorHostEvent::SetModeCurvature:  uiState.shadingMode = render::ShadingMode::Curvature; break;
        case ui::EditorHostEvent::SetModeRender:     uiState.shadingMode = render::ShadingMode::Render; break;
        case ui::EditorHostEvent::SetModeRenderWire: uiState.shadingMode = render::ShadingMode::RenderWire; break;
        case ui::EditorHostEvent::CycleDlssMode:     cycleDlssMode(); break;
        case ui::EditorHostEvent::ToggleReflex:
            uiState.reflexMode = (uiState.reflexMode + 1u) % 3u;
            streamline.setReflexMode(uiState.reflexMode);
            break;
        case ui::EditorHostEvent::ToggleCoordSpace:  gizmo.toggleCoordSpace(); break;
        case ui::EditorHostEvent::TogglePivotEdit:   gizmo.togglePivotEdit(); break;
        case ui::EditorHostEvent::ToggleMarqueeMode: uiState.marqueeMode = !uiState.marqueeMode; break;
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
        default: break;
        }

        // 3. Viewport interaction: Transform Gizmo > GPU Marquee > Camera Orbit/Pan/Zoom > Click-Stack Pick
        if (!editorUi.wantsMouse(yogaUi) && !benchmarkMode) {
            if (gizmo.isDragging()) {
                if (in.leftDown) {
                    gizmo.updateDrag(scene, mainCam, mainWin.width(), mainWin.height(), in.mouseX, in.mouseY, in.ctrlDown);
                } else {
                    gizmo.endDrag(scene, cmdBus);
                }
            } else if (marqueeDragging) {
                marqueeRectPx.z = in.mouseX;
                marqueeRectPx.w = in.mouseY;
                if (!in.leftDown) {
                    marqueeDragging = false;
                    const u32 x0 = static_cast<u32>(std::clamp(std::min(marqueeRectPx.x, marqueeRectPx.z), 0.0f, static_cast<f32>(mainTargets.width - 1)));
                    const u32 y0 = static_cast<u32>(std::clamp(std::min(marqueeRectPx.y, marqueeRectPx.w), 0.0f, static_cast<f32>(mainTargets.height - 1)));
                    const u32 x1 = static_cast<u32>(std::clamp(std::max(marqueeRectPx.x, marqueeRectPx.z), 0.0f, static_cast<f32>(mainTargets.width - 1)));
                    const u32 y1 = static_cast<u32>(std::clamp(std::max(marqueeRectPx.y, marqueeRectPx.w), 0.0f, static_cast<f32>(mainTargets.height - 1)));
                    if (x1 > x0 + 3u && y1 > y0 + 3u) {
                        auto hits = renderer.marqueeSelectSync(mainTargets, x0, y0, x1, y1, scene.count());
                        std::string mode = in.shiftDown ? "add" : (in.ctrlDown ? "toggle" : "replace");
                        cmdBus.dispatch("scene.selectMany", {{"entities", std::move(hits)}, {"mode", mode}});
                        statusBanner = "GPU Marquee selected " + std::to_string(scene.selectedCount()) + " objs";
                    }
                }
            } else {
                // Live hover hit-test on Gizmo
                gizmo.hitTest(scene, mainCam, mainWin.width(), mainWin.height(), uiState.effUiScale, in.mouseX, in.mouseY);

                bool captured = false;
                if (in.leftJustPressed) {
                    if (gizmo.beginDrag(scene, mainCam, mainWin.width(), mainWin.height(), uiState.effUiScale, in.mouseX, in.mouseY)) {
                        captured = true;
                    } else if (uiState.marqueeMode || in.shiftDown) {
                        marqueeDragging = true;
                        marqueeRectPx   = {in.mouseX, in.mouseY, in.mouseX, in.mouseY};
                        captured = true;
                    }
                }

                if (!captured) {
                    if (in.leftDown && in.dragged) {
                        mainCam.orbit(in.mouseDeltaX * 0.006, in.mouseDeltaY * 0.006);
                    } else if (in.middleDown || in.rightDown) {
                        mainCam.pan(in.mouseDeltaX, in.mouseDeltaY, static_cast<f32>(mainWin.height()));
                    }
                    if (std::abs(in.wheelDelta) > 1e-4f) {
                        mainCam.zoom(in.wheelDelta);
                    }
                    if (in.leftClicked && gizmo.hoveredPart() == editor::GizmoPart::None) {
                        const auto& pk = renderer.lastPick();
                        const EntityId frontHit = pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid();
                        const EntityId resolved = stackPicker.resolveClick(
                            scene, assets.canonical, mainCam, mainWin.width(), mainWin.height(),
                            in.mouseX, in.mouseY, frontHit);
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
        } else if (gizmo.isDragging() && !in.leftDown) {
            gizmo.endDrag(scene, cmdBus);
        }

        if (detachedWin && !detachedWin->isMinimized()) {
            const auto& din = detachedWin->input();
            if (din.leftDown && din.dragged) detachedCam.orbit(din.mouseDeltaX * 0.006, din.mouseDeltaY * 0.006);
            else if (din.middleDown || din.rightDown) detachedCam.pan(din.mouseDeltaX, din.mouseDeltaY, static_cast<f32>(detachedWin->height()));
            if (std::abs(din.wheelDelta) > 1e-4f) detachedCam.zoom(din.wheelDelta);
        }

        // 4. Evaluate dirty hierarchy, Materials sync, & Floating Origin GPU instance sync
        scene.evaluateHierarchy(jobs);
        materials.syncFromScene(scene, currentFilePath.empty() ? std::filesystem::path{} : currentFilePath.parent_path());
        const bool fullUpload = scene.syncGpuInstances(mainCam.positionWorld(), jobs, cpuInstances, dirtySlots);

        const f32 mainAspect = static_cast<f32>(mainWin.width()) / static_cast<f32>(std::max(mainWin.height(), 1u));
        mainCam.updateMatrices(mainAspect, scene.gpuOrigin());

        const u32 frameIdx = static_cast<u32>(frameCounter % gpu::kFramesInFlight);
        auto* cmd = dx12.beginFrameCommands(frameIdx);
        renderer.readCompletedReadbacks(frameIdx);

        if (!editorUi.wantsMouse(yogaUi) && !gizmo.isDragging() && !benchmarkMode) {
            const auto& pk = renderer.lastPick();
            scene.setHovered(pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid());
        }

        renderer.syncInstances(cmd, frameIdx, cpuInstances, fullUpload, dirtySlots);

        const u32 cursorX = static_cast<u32>(std::clamp(in.mouseX, 0.0f, static_cast<f32>(mainWin.width() - 1)));
        const u32 cursorY = static_cast<u32>(std::clamp(in.mouseY, 0.0f, static_cast<f32>(mainWin.height() - 1)));

        streamline.markSimulationEnd();
        streamline.markRenderSubmitStart();

        const bool useDxrRender = render::isRenderShadingMode(uiState.shadingMode) && pathTracer.isSupported();
        renderer.renderViewport(cmd,
                                frameIdx,
                                mainTargets,
                                nullptr,
                                mainCam,
                                scene.gpuOrigin(),
                                scene.count(),
                                uiState.shadingMode,
                                uiState.enableHiZ,
                                benchmarkMode ? (mainWin.width() / 2) : cursorX,
                                benchmarkMode ? (mainWin.height() / 2) : cursorY,
                                static_cast<f32>(Clock::nowSeconds()),
                                uiState.enableAutoLod,
                                &materials,
                                useDxrRender);

        if (useDxrRender) {
            render::PathTracerSettings ptCfg{};
            ptCfg.denoiser      = uiState.ptDenoiser;
            ptCfg.dlssQuality   = uiState.dlssQuality;
            ptCfg.sppPerFrame   = initialSpp;
            ptCfg.maxBounces    = 4u;
            ptCfg.enableGround  = true;
            ptCfg.showGrid      = !hideUi;
            ptCfg.showWireframe = (uiState.shadingMode == render::ShadingMode::RenderWire);
            ptCfg.enableAtrous  = true;
            pathTracer.render(cmd, frameIdx, mainTargets, renderer, scene, mainCam, ptCfg, 0u);
        }

        // Composite 3D Gizmo + Native Yoga/DirectWrite UI directly onto mainTargets.colorTex, then blit to SwapChain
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
                                    scene.count(),
                                    uiState.shadingMode,
                                    uiState.enableHiZ,
                                    detachedWin->width() / 2,
                                    detachedWin->height() / 2,
                                    static_cast<f32>(Clock::nowSeconds()),
                                    uiState.enableAutoLod,
                                    &materials);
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
            std::printf("\n=== FRAME NATIVE DX12 BENCHMARK (%u OBJECTS @ %ux%u) ===\n",
                        scene.count(), mainWin.width(), mainWin.height());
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
                writeBmpRgba(screenshotPath, mainTargets.width, mainTargets.height, rgba);
                std::printf("Saved screenshot: %s\n", screenshotPath.string().c_str());
            }
            break;
        }
    }

    dx12.waitIdle();
    if (detachedWin) {
        detachedTargets.destroy(dx12);
        detachedWin->destroy();
    }
    pathTracer.shutdown();
    mainTargets.destroy(dx12);
    uiRenderer.shutdown();
    materials.shutdown();
    renderer.shutdown();
    mainWin.destroy();
    dx12.shutdown();
    return 0;
}

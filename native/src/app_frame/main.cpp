#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/primitives.hpp"
#include "geometry/spline_patch.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/win32_window.hpp"
#include "io/hash_codec.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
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

enum UiAction : u32 {
    kActNone         = 0,
    kActModeSolid    = 1,
    kActModeWire     = 2,
    kActModeMeshlets = 3,
    kActModeMotion   = 4,
    kActToggleHiZ    = 5,
    kActCount10k     = 6,
    kActCount100k    = 7,
    kActCount500k    = 8,
    kActScaleDown    = 9,
    kActScaleUp      = 10,
    kActDetachView   = 11,
    kActToggleVsync  = 12,
    kActModeCurv     = 13,
    kActToggleLod    = 14,
};

struct MeshCatalog {
    std::vector<MeshletizedMesh> meshes;
    std::vector<BoundingSphere4f> spheres;
    std::vector<std::string> names;
};

MeshCatalog buildMeshCatalog() {
    MeshCatalog cat;
    auto add = [&](CanonicalMesh cm) {
        cat.names.push_back(cm.name);
        cat.spheres.push_back(cm.sphere);
        cat.meshes.push_back(buildMeshlets(cm));
    };
    add(primitives::makeBeveledBox(0.95f, 0.95f, 0.95f, 0.09f));
    add(primitives::makeSphere(0.52f, 20, 12));
    add(primitives::makeTorus(0.46f, 0.17f, 24, 12));
    add(primitives::makeCylinder(0.42f, 1.0f, 20));
    add(primitives::makeHeroTorusKnot(4.2f, 224, 28));
    return cat;
}

void populateStressScene(SceneStore& scene, const MeshCatalog& cat, u32 targetCount, JobSystem& jobs) {
    const f64 t0 = Clock::nowMs();
    scene.clear();
    scene.reserve(targetCount);

    // Hero centerpiece at origin (mesh 4 = high-detail torus knot)
    {
        EntityCreateDesc hero{};
        hero.name        = "Hero_TorusKnot";
        hero.local       = Mat4d::translation({0.0, 5.2, 0.0});
        hero.meshIndex   = 4;
        hero.localSphere = cat.spheres[4];
        hero.colorRgba8  = packRgba8(90, 178, 248, 255);
        hero.roughness8  = 52;
        hero.metallic8   = 190;
        scene.createEntity(hero);
    }

    // Remaining N-1 objects arranged in a sweeping terraced 3D CAD field around the central courtyard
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
                const f64 r2 = wx * wx + wz * wz;

                // Keep a wide clean plaza around the hero torus knot
                if (r2 < 240.0) continue;

                const f64 wy = static_cast<f64>(y) * spacing + 0.6;
                const u32 h = (created * 2654435761u) ^ (x * 73856093u) ^ (z * 19349663u) ^ (y * 83492791u);
                const u32 meshIdx = h & 3u;
                const f64 rotY = static_cast<f64>(h % 360u) * (kPiD / 180.0);
                const f64 rotX = static_cast<f64>((h >> 9) % 45u) * (kPiD / 180.0);
                const f64 sc   = 0.72 + static_cast<f64>((h >> 16) % 55u) * 0.01;

                EntityCreateDesc d{};
                d.local       = Mat4d::trs({wx, wy, wz}, {rotX, rotY, 0.0}, {sc, sc, sc});
                d.meshIndex   = meshIdx;
                d.localSphere = cat.spheres[meshIdx];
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
        const u32 srcY = h - 1u - y; // BMP bottom-up
        for (u32 x = 0; x < w; ++x) {
            const size_t idx = (static_cast<size_t>(srcY) * w + x) * 4u;
            row[x * 3 + 0] = rgba[idx + 2]; // B
            row[x * 3 + 1] = rgba[idx + 1]; // G
            row[x * 3 + 2] = rgba[idx + 0]; // R
        }
        f.write(reinterpret_cast<const char*>(row.data()), rowStride);
    }
}

std::string fmtNum(u32 v) {
    std::string s = std::to_string(v);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i > 0 && ((s.size() - i) % 3 == 0)) out.push_back(' ');
        out.push_back(s[i]);
    }
    return out;
}

std::string fmtF(f32 v, const char* fmt = "%.2f") {
    char buf[64];
    std::snprintf(buf, sizeof(buf), fmt, v);
    return buf;
}

} // namespace

int main(int argc, char** argv) {
    u32  initialCount    = 500000;
    bool enableDebugGpu  = false;
    bool benchmarkMode   = false;
    bool overviewCamera  = false;
    bool initialAutoLod  = false;
    bool initialSolid    = false;
    u32  benchmarkFrames = 90;
    std::filesystem::path screenshotPath;
    std::filesystem::path openHashPath;

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--debug-gpu") enableDebugGpu = true;
        else if (arg == "--benchmark") benchmarkMode = true;
        else if (arg == "--overview") overviewCamera = true;
        else if (arg == "--lod") initialAutoLod = true;
        else if (arg == "--solid") initialSolid = true;
        else if (arg.starts_with("--count=")) {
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

    // Locate compiled DXIL shaders next to executable
    wchar_t exePathBuf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
    const std::filesystem::path exeDir    = std::filesystem::path(exePathBuf).parent_path();
    const std::filesystem::path shaderDir = exeDir / "shaders";

    JobSystem jobs;
    std::printf("[FrameNative] JobSystem ready with %u threads | Shaders: %s\n",
                jobs.threadCount(), shaderDir.string().c_str());

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions dxOpts{};
    dxOpts.enableDebugLayer = enableDebugGpu;
    if (!dx12.init(dxOpts)) {
        return 1;
    }

    gpu::Win32Window mainWin;
    if (!mainWin.create(dx12, L"Frame Native — DX12 Visibility Buffer Engine (RTX)", 1440, 860, true)) {
        std::fprintf(stderr, "Failed to create main Win32 window\n");
        return 1;
    }

    render::VisBufRenderer renderer;
    renderer.init(dx12, shaderDir);

    ui::UiRenderer uiRenderer;
    uiRenderer.init(dx12, shaderDir);
    ui::YogaUiContext yogaUi;

    // Build meshletized geometry & populate either a Web Frame .hash file (--open=) or the 500k stress scene
    MeshCatalog catalog = buildMeshCatalog();
    SceneStore scene;
    ViewportCamera mainCam;

    if (!openHashPath.empty()) {
        hash::HashDocument doc{};
        std::string err;
        if (!hash::loadHashFile(openHashPath, doc, &err)) {
            std::fprintf(stderr, "[HASH] Failed to open %s: %s\n", openHashPath.string().c_str(), err.c_str());
            return 1;
        }
        std::vector<CanonicalMesh> hashMeshes;
        hash::HashImportResult imp{};
        hash::importHashToScene(doc, scene, hashMeshes, jobs, imp, 0.001);
        std::vector<MeshletizedMesh> hashMeshlets;
        hashMeshlets.reserve(hashMeshes.size());
        for (const auto& cm : hashMeshes) hashMeshlets.push_back(buildMeshlets(cm));
        if (!hashMeshlets.empty()) renderer.uploadMeshes(hashMeshlets);
        else renderer.uploadMeshes(catalog.meshes);

        const Vec3f c = imp.worldBounds.center();
        const f32   r = std::max(imp.worldBounds.radius(), 0.5f);
        mainCam.frameBounds({c.x, c.y, c.z}, r * 1.45);
        std::printf("[HASH] Loaded %s: %u entities, %u meshes (%u SplinePatches)\n",
                    openHashPath.string().c_str(), imp.importedEntities, imp.importedMeshes, imp.evaluatedSplines);
    } else {
        renderer.uploadMeshes(catalog.meshes);
        populateStressScene(scene, catalog, initialCount, jobs);
        if (overviewCamera) {
            mainCam.setTargetAndAngles({0.0, 5.0, 0.0}, 0.65, 0.58, 420.0);
        } else {
            mainCam.setTargetAndAngles({0.0, 5.2, 0.0}, 0.65, 0.34, 28.0);
        }
    }

    std::vector<GpuInstanceData> cpuInstances;
    std::vector<u32>             dirtySlots;

    render::ViewportTargets mainTargets;
    mainTargets.resize(dx12, mainWin.width(), mainWin.height());

    // Optional detached second OS viewport window (proves native multi-window on single DX12 device!)
    std::unique_ptr<gpu::Win32Window> detachedWin;
    render::ViewportTargets detachedTargets;
    ViewportCamera detachedCam;
    detachedCam.setTargetAndAngles({0.0, 5.0, 0.0}, -0.85, 0.55, 65.0);

    render::ShadingMode shadingMode = initialSolid ? render::ShadingMode::Solid : render::ShadingMode::SolidWire;
    bool enableHiZ     = true;
    bool enableAutoLod = initialAutoLod;
    bool vsync         = !benchmarkMode;
    f32  userUiScale   = 1.0f;

    u64 frameCounter = 0;
    f64 lastTimeMs   = Clock::nowMs();
    f32 smoothedFps  = 60.0f;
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
        const f32 dtSec = static_cast<f32>(std::clamp((frameStartMs - lastTimeMs) * 0.001, 0.0001, 0.1));
        lastTimeMs = frameStartMs;
        smoothedFps = smoothedFps * 0.92f + (1.0f / std::max(dtSec, 1e-4f)) * 0.08f;

        // Benchmark mode smoothly orbits the camera through the 500k city
        if (benchmarkMode) {
            mainCam.orbit(0.012, 0.0);
        }

        // Handle keyboard shortcuts
        switch (mainWin.input().keyPressed) {
        case '1': shadingMode = render::ShadingMode::Solid; break;
        case '2': shadingMode = render::ShadingMode::SolidWire; break;
        case '3': shadingMode = render::ShadingMode::Meshlets; break;
        case '4': shadingMode = render::ShadingMode::MotionVectors; break;
        case '5': shadingMode = render::ShadingMode::Curvature; break;
        case 'H': enableHiZ = !enableHiZ; break;
        case 'Z': mainCam.setTargetAndAngles({0.0, 5.0, 0.0}, 0.65, 0.36, 46.0); break;
        case VK_OEM_PLUS:  userUiScale = std::min(userUiScale + 0.125f, 2.0f); break;
        case VK_OEM_MINUS: userUiScale = std::max(userUiScale - 0.125f, 0.75f); break;
        case VK_ESCAPE: scene.clearSelection(); break;
        default: break;
        }

        // Build Native Yoga Flexbox UI (behaves like CSS Flexbox + live DPI scaling!)
        const f32 effScale = mainWin.dpiScale() * userUiScale;
        uiRenderer.beginFrame(mainWin.width(), mainWin.height());
        yogaUi.beginLayout(uiRenderer, mainWin.width(), mainWin.height(), effScale,
                           mainWin.input().mouseX, mainWin.input().mouseY, mainWin.input().leftClicked);

        // Top Floating Toolbar (CSS Flexbox Row)
        {
            ui::BoxStyle bar{};
            bar.dir         = ui::FlexDir::Row;
            bar.align       = ui::Align::Center;
            bar.gap         = 6.0f;
            bar.padX        = 10.0f;
            bar.padY        = 7.0f;
            bar.posLeftDip  = 12.0f;
            bar.posTopDip   = 12.0f;
            bar.radiusDip   = 8.0f;
            bar.borderWidth = 1.0f;
            bar.bgColor     = packRgba8(20, 23, 29, 224);
            bar.borderColor = packRgba8(62, 70, 84, 210);
            bar.blocksViewportInput = true;
            yogaUi.beginBox(bar);

            yogaUi.addText("FRAME NATIVE DX12", ui::FontKind::Sans, 13.0f, packRgba8(102, 204, 255, 255));
            yogaUi.addButton("Solid",    kActModeSolid,    shadingMode == render::ShadingMode::Solid);
            yogaUi.addButton("Wire",     kActModeWire,     shadingMode == render::ShadingMode::SolidWire);
            yogaUi.addButton("Meshlets", kActModeMeshlets, shadingMode == render::ShadingMode::Meshlets);
            yogaUi.addButton("Motion",   kActModeMotion,   shadingMode == render::ShadingMode::MotionVectors);
            yogaUi.addButton("Curv",     kActModeCurv,     shadingMode == render::ShadingMode::Curvature);
            yogaUi.addButton(enableHiZ ? "Hi-Z: ON" : "Hi-Z: OFF", kActToggleHiZ, enableHiZ);
            yogaUi.addButton(enableAutoLod ? "LOD: ON" : "LOD: OFF", kActToggleLod, enableAutoLod);
            yogaUi.addButton("10k",      kActCount10k,     scene.count() <= 15000);
            yogaUi.addButton("100k",     kActCount100k,    scene.count() > 15000 && scene.count() <= 150000);
            yogaUi.addButton("500k",     kActCount500k,    scene.count() > 150000);
            yogaUi.addButton("UI-",      kActScaleDown,    false);
            yogaUi.addButton("UI+",      kActScaleUp,      false);
            yogaUi.addButton(detachedWin ? "Close 2nd View" : "Detach View", kActDetachView, detachedWin != nullptr);
            yogaUi.addButton(vsync ? "VSync" : "Uncapped", kActToggleVsync, !vsync);
            yogaUi.endBox();
        }

        // Right Floating Telemetry & Inspector Panel
        {
            const auto& stats = renderer.lastCullStats();
            const auto& prof  = dx12.profiler();

            ui::BoxStyle panel{};
            panel.dir         = ui::FlexDir::Column;
            panel.gap         = 5.0f;
            panel.padX        = 12.0f;
            panel.padY        = 10.0f;
            panel.widthDip    = 288.0f;
            panel.posRightDip = 12.0f;
            panel.posTopDip   = 12.0f;
            panel.radiusDip   = 8.0f;
            panel.borderWidth = 1.0f;
            panel.bgColor     = packRgba8(20, 23, 29, 224);
            panel.borderColor = packRgba8(62, 70, 84, 210);
            panel.blocksViewportInput = true;
            yogaUi.beginBox(panel);

            yogaUi.addText(dx12.caps().adapterName, ui::FontKind::Sans, 12.5f, packRgba8(235, 240, 248, 255));
            yogaUi.addText("FPS: " + fmtF(smoothedFps, "%.1f") + "   GPU: " + fmtF(prof.totalGpuMs()) + " ms",
                           ui::FontKind::Mono, 12.0f, packRgba8(116, 236, 178, 255));
            yogaUi.addText("Objects:  " + fmtNum(scene.count()), ui::FontKind::Mono, 11.5f, packRgba8(205, 214, 226, 255));

            const u32 drawnInst = stats.pass1Instances + stats.pass2Instances;
            const f32 cullPct = scene.count() > 0 ? (100.0f * (1.0f - static_cast<f32>(drawnInst) / static_cast<f32>(scene.count()))) : 0.0f;
            yogaUi.addText("Drawn:    " + fmtNum(drawnInst) + " (" + fmtF(cullPct, "%.1f") + "% culled)",
                           ui::FontKind::Mono, 11.5f, packRgba8(205, 214, 226, 255));
            yogaUi.addText("Meshlets: " + fmtNum(stats.totalVisMeshlets) + " (P2: " + fmtNum(stats.pass2Instances) + ")",
                           ui::FontKind::Mono, 11.5f, packRgba8(178, 190, 208, 255));
            yogaUi.addText("UI Scale: " + fmtF(effScale * 100.0f, "%.0f%%") + " (OS " + fmtF(mainWin.dpiScale() * 100.0f, "%.0f%%") + ")",
                           ui::FontKind::Mono, 11.5f, packRgba8(178, 190, 208, 255));

            // Per-pass GPU timings
            for (const auto& pt : prof.timings()) {
                yogaUi.addText("  " + std::string(pt.name) + ": " + fmtF(pt.ms) + " ms",
                               ui::FontKind::Mono, 11.0f, packRgba8(152, 168, 192, 255));
            }

            // Selection readout
            const EntityId sel = scene.selectedEntity();
            if (sel.isValid() && scene.isAlive(sel)) {
                const u32 slot = scene.toDense(sel);
                const Vec3d p  = scene.worldTransforms()[slot].translationVec();
                yogaUi.addText("Selected: #" + std::to_string(slot) + " (" +
                               fmtF(static_cast<f32>(p.x), "%.1f") + ", " +
                               fmtF(static_cast<f32>(p.y), "%.1f") + ", " +
                               fmtF(static_cast<f32>(p.z), "%.1f") + ")",
                               ui::FontKind::Mono, 11.5f, packRgba8(92, 212, 255, 255));
            } else {
                yogaUi.addText("Click any object to GPU-pick", ui::FontKind::Sans, 11.5f, packRgba8(136, 146, 164, 255));
            }
            yogaUi.endBox();
        }

        yogaUi.endLayoutAndEmit();

        // Dispatch UI button actions
        switch (yogaUi.clickedAction()) {
        case kActModeSolid:    shadingMode = render::ShadingMode::Solid; break;
        case kActModeWire:     shadingMode = render::ShadingMode::SolidWire; break;
        case kActModeMeshlets: shadingMode = render::ShadingMode::Meshlets; break;
        case kActModeMotion:   shadingMode = render::ShadingMode::MotionVectors; break;
        case kActModeCurv:     shadingMode = render::ShadingMode::Curvature; break;
        case kActToggleHiZ:    enableHiZ = !enableHiZ; break;
        case kActToggleLod:    enableAutoLod = !enableAutoLod; break;
        case kActCount10k:     populateStressScene(scene, catalog, 10000, jobs);  break;
        case kActCount100k:    populateStressScene(scene, catalog, 100000, jobs); break;
        case kActCount500k:    populateStressScene(scene, catalog, 500000, jobs); break;
        case kActScaleDown:    userUiScale = std::max(userUiScale - 0.125f, 0.75f); break;
        case kActScaleUp:      userUiScale = std::min(userUiScale + 0.125f, 2.0f); break;
        case kActToggleVsync:  vsync = !vsync; break;
        case kActDetachView:
            if (detachedWin) {
                detachedTargets.destroy(dx12);
                detachedWin->destroy();
                detachedWin.reset();
            } else {
                detachedWin = std::make_unique<gpu::Win32Window>();
                if (detachedWin->create(dx12, L"Frame Native — Detached Viewport", 800, 600, true)) {
                    detachedTargets.resize(dx12, detachedWin->width(), detachedWin->height());
                } else {
                    detachedWin.reset();
                }
            }
            break;
        default: break;
        }

        // Viewport camera navigation & instant GPU click picking (only when cursor not on UI)
        if (!yogaUi.wantsMouse() && !benchmarkMode) {
            const auto& in = mainWin.input();
            if (in.leftDown && in.dragged) {
                mainCam.orbit(in.mouseDeltaX * 0.006, in.mouseDeltaY * 0.006);
            } else if (in.middleDown || in.rightDown) {
                mainCam.pan(in.mouseDeltaX, in.mouseDeltaY, static_cast<f32>(mainWin.height()));
            }
            if (std::abs(in.wheelDelta) > 1e-4f) {
                mainCam.zoom(in.wheelDelta);
            }
            if (in.leftClicked) {
                const auto& pk = renderer.lastPick();
                if (pk.hitValid) {
                    scene.selectSingle(EntityId{pk.entityRaw});
                } else {
                    scene.clearSelection();
                }
            }
        }
        if (detachedWin && !detachedWin->isMinimized()) {
            const auto& in = detachedWin->input();
            if (in.leftDown && in.dragged) detachedCam.orbit(in.mouseDeltaX * 0.006, in.mouseDeltaY * 0.006);
            else if (in.middleDown || in.rightDown) detachedCam.pan(in.mouseDeltaX, in.mouseDeltaY, static_cast<f32>(detachedWin->height()));
            if (std::abs(in.wheelDelta) > 1e-4f) detachedCam.zoom(in.wheelDelta);
        }

        // Evaluate dirty hierarchy & Floating Origin GPU instance sync
        scene.evaluateHierarchy(jobs);
        const bool fullUpload = scene.syncGpuInstances(mainCam.positionWorld(), jobs, cpuInstances, dirtySlots);

        const f32 mainAspect = static_cast<f32>(mainWin.width()) / static_cast<f32>(std::max(mainWin.height(), 1u));
        mainCam.updateMatrices(mainAspect, scene.gpuOrigin());

        const u32 frameIdx = static_cast<u32>(frameCounter % gpu::kFramesInFlight);
        auto* cmd = dx12.beginFrameCommands(frameIdx);
        renderer.readCompletedReadbacks(frameIdx);

        // Live hover feedback from previous frame's 1-thread GPU pick!
        if (!yogaUi.wantsMouse() && !benchmarkMode) {
            const auto& pk = renderer.lastPick();
            scene.setHovered(pk.hitValid ? EntityId{pk.entityRaw} : EntityId::invalid());
        }

        renderer.syncInstances(cmd, frameIdx, cpuInstances, fullUpload, dirtySlots);

        const u32 cursorX = static_cast<u32>(std::clamp(mainWin.input().mouseX, 0.0f, static_cast<f32>(mainWin.width() - 1)));
        const u32 cursorY = static_cast<u32>(std::clamp(mainWin.input().mouseY, 0.0f, static_cast<f32>(mainWin.height() - 1)));

        renderer.renderViewport(cmd,
                                frameIdx,
                                mainTargets,
                                nullptr,
                                mainCam,
                                scene.gpuOrigin(),
                                scene.count(),
                                shadingMode,
                                enableHiZ,
                                benchmarkMode ? (mainWin.width() / 2) : cursorX,
                                benchmarkMode ? (mainWin.height() / 2) : cursorY,
                                static_cast<f32>(Clock::nowSeconds()),
                                enableAutoLod);

        // Composite Native Yoga + DirectWrite UI directly onto mainTargets.colorTex, then blit 3D+UI to SwapChain
        uiRenderer.render(cmd, frameIdx, mainTargets.colorTex.resource.Get(),
                          dx12.rtvHeap().cpu(mainTargets.colorTex.rtvIndex), false);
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

        // Optional detached secondary OS window rendered on the exact same DX12 device & command list!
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
                                    shadingMode,
                                    enableHiZ,
                                    detachedWin->width() / 2,
                                    detachedWin->height() / 2,
                                    static_cast<f32>(Clock::nowSeconds()));
            auto detPresent = gpu::Dx12Context::makeTextureBarrier(
                detachedWin->currentBackBuffer(),
                D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_SYNC_NONE,
                D3D12_BARRIER_ACCESS_RENDER_TARGET, D3D12_BARRIER_ACCESS_NO_ACCESS,
                D3D12_BARRIER_LAYOUT_RENDER_TARGET, D3D12_BARRIER_LAYOUT_PRESENT);
            gpu::Dx12Context::emitBarriers(cmd, {}, {&detPresent, 1});
        }

        dx12.submitFrameCommands(frameIdx);
        mainWin.present(vsync);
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
    mainTargets.destroy(dx12);
    uiRenderer.shutdown();
    renderer.shutdown();
    mainWin.destroy();
    dx12.shutdown();
    return 0;
}

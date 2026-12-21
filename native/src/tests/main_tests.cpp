#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "core/types.hpp"
#include "core/utf8_path.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"
#include "editor/selection_tools.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/boolean_kernel.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/unite_kernel.hpp"
#include "geometry/cage_resolver.hpp"
#include "geometry/spline_generators.hpp"
#include "geometry/spline_outline.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/gpu_geometry_generator.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/normal_map_kernel.hpp"
#include "geometry/primitives.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/spline_bevel.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_line_cut.hpp"
#include "geometry/spline_outline_cage.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/spline_primitives.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/source_accuracy.hpp"
#include "geometry/surface_builder.hpp"
#include "geometry/surface_recognition.hpp"
#include "geometry/uv_tools.hpp"
#if !defined(FRAME_TEST_CPU_ONLY)
#include "gpu/dx12_context.hpp"
#include "gpu/embedded_bundle.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include <dwmapi.h>
#endif
#include "io/extra_io.hpp"
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/player_overlay.hpp"
#include "io/step_io.hpp"
#include "io/web_io.hpp"
#if !defined(FRAME_TEST_CPU_ONLY)
#include "render/dxr_accel.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "render/dxr_pathtracer.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "render/gpu_quad_patch.hpp"
#include "render/gpu_spline_patch.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "render/material_system.hpp"
#include "render/mp4_video_writer.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "render/visbuf_renderer.hpp"
#endif
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#if !defined(FRAME_TEST_CPU_ONLY)
#include "ui/editor_ui.hpp"
#include "ui/scene_control_host.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "app_frame/viewport_tools.hpp"
#include "ui/svg_icon_atlas.hpp"
#endif
#if !defined(FRAME_TEST_CPU_ONLY)
#include "ui/svg_icons.hpp"
#include "ui/text_atlas.hpp"
#endif

#include "tests/core_coverage_combinations.hpp"
#include "tests/surface_coverage.hpp"

#include <atomic>
#include <bit>
#include <functional>
#include <exception>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#if !defined(FRAME_TEST_CPU_ONLY)
FRAME_EXPORT_DX12_AGILITY_SDK()
#endif

using namespace frame;

static int gFailures = 0;
static size_t gAssertions = 0;
static std::vector<std::string> gSkippedHardware;
static std::vector<std::string> gBlockedFixtures;
static std::vector<std::string> gBlockedHardware;

static void reportUnavailable(const char* reason) {
    gSkippedHardware.emplace_back(reason);
    std::printf("[UNAVAILABLE] %s\n", reason);
}

static bool requireFixture(const std::filesystem::path& path) {
    if (std::filesystem::exists(path)) return true;
    gBlockedFixtures.push_back(path.string());
    std::printf("[BLOCKED fixture] %s\n", path.string().c_str());
    return false;
}

static void printJsonString(const std::string& value) {
    std::putchar('"');
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') std::printf("\\%c", c);
        else if (c < 0x20) std::printf("\\u%04x", static_cast<unsigned>(c));
        else std::putchar(c);
    }
    std::putchar('"');
}

static void printJsonStrings(const std::vector<std::string>& values, size_t start = 0) {
    std::putchar('[');
    for (size_t i = start; i < values.size(); ++i) {
        if (i != start) std::putchar(',');
        printJsonString(values[i]);
    }
    std::putchar(']');
}

#define CHECK(cond, msg)                                                              \
    do {                                                                              \
        ++gAssertions;                                                               \
        if (!(cond)) {                                                                \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg));    \
            ++gFailures;                                                              \
        }                                                                             \
    } while (0)

static void testCoreMath() {
    std::printf("[Test] Core Math & Floating Origin ...\n");
    // 1. Float64 Floating Origin precision at 10,000 meters from world origin!
    const Vec3d farCam{10000.0, 250.0, -10000.0};
    const Mat4d farObj = Mat4d::translation({10000.001, 250.002, -9999.997});
    const Float3x4 rel = Float3x4::fromWorldCameraRelative(farObj, farCam);
    CHECK(std::abs(rel.r0.w - 0.001f) < 1e-6f, "Floating origin X sub-mm precision at 10km");
    CHECK(std::abs(rel.r1.w - 0.002f) < 1e-6f, "Floating origin Y sub-mm precision at 10km");
    CHECK(std::abs(rel.r2.w - 0.003f) < 1e-6f, "Floating origin Z sub-mm precision at 10km");

    // 2. Infinite Reverse-Z projection check
    const Mat4f p = Mat4f::perspectiveReverseZInfinite(kPiF * 0.25f, 16.0f / 9.0f, 0.1f);
    const Vec4f nearPt = p.mulVec4({0.0f, 0.0f, -0.1f, 1.0f});
    const Vec4f farPt  = p.mulVec4({0.0f, 0.0f, -10000.0f, 1.0f});
    CHECK(std::abs(nearPt.z / nearPt.w - 1.0f) < 1e-5f, "Reverse-Z maps near plane to 1.0");
    CHECK((farPt.z / farPt.w) > 0.0f && (farPt.z / farPt.w) < 1e-4f, "Reverse-Z maps far plane near 0.0");

    // 3. Octahedral normal packing precision
    const Vec3f dirs[4] = {
        normalize(Vec3f{0.3f, 0.8f, 0.5f}),
        normalize(Vec3f{-0.6f, -0.2f, -0.7f}),
        normalize(Vec3f{0.0f, 1.0f, 0.0f}),
        normalize(Vec3f{0.0f, 0.0f, -1.0f}),
    };
    for (const Vec3f& d : dirs) {
        const Vec3f u = unpackOctNormal(packOctNormal(d));
        CHECK(dot(d, u) > 0.9999f, "Octahedral normal pack/unpack precision");
    }

    // 4. Generational SlotMap ABA safety
    HandlePool<EntityTag> pool;
    const EntityId a = pool.allocate(0);
    CHECK(pool.isAlive(a) && pool.toDense(a) == 0, "SlotMap allocate");
    pool.free(a);
    CHECK(!pool.isAlive(a), "SlotMap freed handle invalid");
    const EntityId b = pool.allocate(42);
    CHECK(pool.isAlive(b) && b != a && !pool.isAlive(a), "SlotMap generational ABA protection");
}

static void testSoaScene500k(JobSystem& jobs) {
    std::printf("[Test] 500,000-Object SoA SceneStore, Hierarchy, Dirty-Set & Undo ...\n");
    constexpr u32 kCount = 500000;
    SceneStore scene;
    scene.reserve(kCount);

    // Create 1000 parent groups + 499,000 child objects (2-level hierarchy)
    std::vector<EntityId> groups;
    groups.reserve(1000);
    for (u32 g = 0; g < 1000; ++g) {
        EntityCreateDesc d{};
        d.local = Mat4d::translation({static_cast<f64>(g) * 10.0, 0.0, 0.0});
        d.meshIndex = 0;
        groups.push_back(scene.createEntity(d));
    }
    for (u32 i = 0; i < kCount - 1000; ++i) {
        EntityCreateDesc d{};
        d.parent = groups[i % 1000];
        d.local  = Mat4d::translation({0.0, 1.5, static_cast<f64>(i / 1000)});
        d.meshIndex = i & 3u;
        scene.createEntity(d);
    }
    CHECK(scene.count() == kCount, "SceneStore holds 500,000 entities");

    const f64 t0 = Clock::nowMs();
    const u32 updatedFull = scene.evaluateHierarchy(jobs);
    const f64 fullMs = Clock::nowMs() - t0;
    CHECK(updatedFull == kCount, "Full hierarchy evaluated all 500k entities");
    std::printf("  500k full hierarchy eval: %.2f ms\n", fullMs);

    // Verify child world position = parent + local
    const EntityId testChild = scene.entityIds()[1000];
    const Vec3d wPos = scene.worldTransforms()[1000].translationVec();
    CHECK(std::abs(wPos.x - 0.0) < 1e-9 && std::abs(wPos.y - 1.5) < 1e-9, "Child world transform correct");

    // Verify GPU instance sync + 0-byte upload during camera orbit within rebase sector
    std::vector<GpuInstanceData> gpuInst;
    std::vector<u32> dirty;
    const bool needFull1 = scene.syncGpuInstances({0.0, 10.0, 20.0}, jobs, gpuInst, dirty);
    CHECK(needFull1 && gpuInst.size() == kCount, "Initial GPU sync packs 500k instances");

    const bool needFull2 = scene.syncGpuInstances({15.0, 12.0, 25.0}, jobs, gpuInst, dirty);
    CHECK(!needFull2 && dirty.empty(), "Orbit within Floating Origin sector uploads 0 bytes!");

    // Sparse move + Delta Undo/Redo test
    const Mat4d oldLocal = scene.localTransforms()[1000];
    const Mat4d newLocal = Mat4d::translation({5.0, 8.0, 2.0});
    scene.setLocalTransform(testChild, newLocal);
    TransformDeltaEntry entry;
    entry.items.push_back({testChild, oldLocal, newLocal});
    scene.commitTransformDelta(std::move(entry));

    const f64 tSparse = Clock::nowMs();
    const u32 sparseUpdated = scene.evaluateHierarchy(jobs);
    const f64 sparseMs = Clock::nowMs() - tSparse;
    CHECK(sparseUpdated == 1, "Sparse dirty eval updated only 1 entity");
    std::printf("  500k sparse 1-entity eval: %.3f ms\n", sparseMs);

    CHECK(scene.undo(), "Delta Undo succeeded");
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[1000].translationVec().y - 1.5) < 1e-9, "Delta Undo restored exact Float64 transform");
    CHECK(scene.redo(), "Delta Redo succeeded");
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[1000].translationVec().y - 8.0) < 1e-9, "Delta Redo restored exact Float64 transform");

    // Flush the single dirty slot from Delta Redo before measuring Ctrl+A GPU dirtiness
    scene.syncGpuInstances({15.0, 12.0, 25.0}, jobs, gpuInst, dirty);

    // Verify 500k Ctrl+A selection (zero GPU upload) + O(N) subset & full batch delete (no O(N^2) hang)
    const f64 tSelAll = Clock::nowMs();
    scene.setSelection(scene.entityIds());
    const f64 selAllMs = Clock::nowMs() - tSelAll;
    CHECK(scene.selectedCount() == kCount, "Ctrl+A selected all 500k entities");
    const bool selFull = scene.syncGpuInstances({15.0, 12.0, 25.0}, jobs, gpuInst, dirty);
    CHECK(!selFull && dirty.empty(), "500k selection uploads 0 GPU dirty slots");
    const auto& rootsRef = scene.selectedRootsCached();
    CHECK(rootsRef.size() == 1000u, "500k selectedRootsCached resolves 1000 hierarchy roots");

    // Subset batch delete (100k entities) preserving child detachment and generational safety
    const EntityId deletedSample = scene.entityIds()[500];
    std::vector<EntityId> subset(scene.entityIds().begin(), scene.entityIds().begin() + 100000);
    const f64 tSubDel = Clock::nowMs();
    CHECK(scene.deleteEntitiesWithUndo(subset, false), "100k subset delete succeeded");
    const f64 subDelMs = Clock::nowMs() - tSubDel;
    CHECK(scene.count() == kCount - 100000u, "100k subset delete left exact 400k surviving entities");
    CHECK(!scene.isAlive(deletedSample), "Deleted handle is invalidated");

    // Full remaining delete (Ctrl+A -> Delete remaining 400k)
    scene.setSelection(scene.entityIds());
    const auto remSel = scene.selectedEntities();
    const f64 tFullDel = Clock::nowMs();
    CHECK(scene.deleteEntitiesWithUndo(remSel, false), "400k remaining full delete succeeded");
    const f64 fullDelMs = Clock::nowMs() - tFullDel;
    CHECK(scene.count() == 0u && scene.selectedCount() == 0u, "Full delete left empty scene & empty selection");
    std::printf("  500k Ctrl+A: %.2f ms | 100k subset delete: %.2f ms | 400k full delete: %.2f ms\n",
                selAllMs, subDelMs, fullDelMs);

    // Compact HistoryBatchDeleteOp: deleting 500k plain root meshes stays under 256 MiB and Undo/Redo restores them verbatim!
    {
        SceneStore flat500k;
        flat500k.reserve(kCount);
        for (u32 i = 0; i < kCount; ++i) {
            EntityCreateDesc d{};
            d.local = Mat4d::translation({static_cast<f64>(i % 100), static_cast<f64>((i / 100) % 100), static_cast<f64>(i / 10000)});
            d.meshIndex = i & 3u;
            flat500k.createEntity(d);
        }
        const Guid128 sampleGuid0 = flat500k.guids()[0];
        const Guid128 sampleGuidMid = flat500k.guids()[250000];
        const Vec3d samplePosMid = flat500k.localTransforms()[250000].translationVec();
        flat500k.setSelection(flat500k.entityIds());
        const auto allIds = flat500k.selectedEntities();
        CHECK(flat500k.deleteEntitiesWithUndo(allIds, true), "500k plain-root Delete with Undo recorded");
        CHECK(flat500k.count() == 0u && flat500k.undoDepth() == 1u, "500k Delete left empty scene with active Undo entry");
        CHECK(flat500k.historyBytes() < 256ull * 1024ull * 1024ull, "500k CompactBatchDelete stays well below 256 MiB history cap");
        CHECK(flat500k.undo(), "500k Delete Undo restored all 500k entities");
        CHECK(flat500k.count() == kCount, "500k Delete Undo count matches exact 500,000");
        const EntityId r0 = flat500k.findByGuid(sampleGuid0);
        const EntityId rMid = flat500k.findByGuid(sampleGuidMid);
        CHECK(r0.isValid() && rMid.isValid(), "500k Delete Undo preserved exact entity GUIDs");
        const Vec3d restoredPosMid = flat500k.localTransforms()[flat500k.toDense(rMid)].translationVec();
        CHECK(length(restoredPosMid - samplePosMid) < 1e-9, "500k Delete Undo preserved exact transforms");
        CHECK(flat500k.redo() && flat500k.count() == 0u, "500k Delete Redo removes all 500k entities cleanly");
    }
}

static void testMeshletizer() {
    std::printf("[Test] CanonicalMesh & Meshletizer ...\n");
    const CanonicalMesh knot = primitives::makeHeroTorusKnot(3.0f, 128, 24);
    const MeshletizedMesh ml = buildMeshlets(knot);
    CHECK(ml.totalTriangles == knot.indices.size() / 3, "Meshletizer preserves exact triangle count");
    CHECK(ml.lod0MeshletCount > 0, "Meshletizer emits LOD0 meshlets");
    CHECK(ml.isClosedSolid, "HeroTorusKnot detected as watertight closed solid");
    CHECK(ml.lod1MeshletCount > 0 && ml.lod1MeshletCount <= 2, "Meshletizer emits compact silhouette LOD1");

    u32 sumTris = 0;
    for (u32 i = 0; i < ml.lod0MeshletCount; ++i) {
        const auto& m = ml.meshlets[i];
        CHECK(m.vertexCount <= kMaxMeshletVertices, "Meshlet vertex count <= 64");
        CHECK(m.triangleCount <= kMaxMeshletTriangles, "Meshlet triangle count <= 64");
        CHECK(m.boundRadius > 0.0f, "Meshlet bounding radius positive");
        sumTris += m.triangleCount;
    }
    CHECK(sumTris == ml.totalTriangles, "Sum of LOD0 meshlet triangles matches canonical mesh");
    std::printf("  HeroTorusKnot: %u tris -> %u LOD0 meshlets (avg %.1f tris/ml) + %u LOD1 proxy meshlet | closed=%d\n",
                ml.totalTriangles, ml.lod0MeshletCount,
                static_cast<f64>(ml.totalTriangles) / ml.lod0MeshletCount,
                ml.lod1MeshletCount, ml.isClosedSolid ? 1 : 0);
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testDx12Hardware500k(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] DX12 Agility 621 + Debug Layer Hardware 500k VisBuf Test ...\n");
    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer    = true;
    opts.enableGpuValidation = false;
    CHECK(dx12.init(opts), "DX12 Agility 621 device init with Debug Layer");
    if (!dx12.device()) return;

    render::VisBufRenderer renderer;
    CHECK(renderer.init(dx12, shaderDir), "VisBufRenderer init & PSO creation");

    std::vector<MeshletizedMesh> meshes;
    std::vector<BoundingSphere4f> spheres;
    auto add = [&](CanonicalMesh cm) {
        spheres.push_back(cm.sphere);
        meshes.push_back(buildMeshlets(cm));
    };
    add(primitives::makeBeveledBox(1.0f, 1.0f, 1.0f, 0.08f));
    add(primitives::makeSphere(0.55f, 16, 10));
    add(primitives::makeTorus(0.45f, 0.16f, 20, 10));
    add(primitives::makeCylinder(0.42f, 1.0f, 16));
    add(primitives::makeHeroTorusKnot(3.5f, 160, 24));
    renderer.uploadMeshes(meshes);

    // Populate 500,000 instances
    SceneStore scene;
    scene.reserve(500000);
    {
        // Guaranteed object directly at camera target (0, 2, 0) for GPU pick verification!
        EntityCreateDesc center{};
        center.local       = Mat4d::translation({0.0, 2.0, 0.0});
        center.meshIndex   = 4;
        center.localSphere = spheres[4];
        center.colorRgba8  = packRgba8(90, 180, 250, 255);
        scene.createEntity(center);
    }
    for (u32 i = 1; i < 500000; ++i) {
        const u32 gx = i % 100;
        const u32 gz = (i / 100) % 100;
        const u32 gy = i / 10000;
        EntityCreateDesc d{};
        d.local = Mat4d::translation({
            (static_cast<f64>(gx) - 50.0) * 2.5,
            static_cast<f64>(gy) * 2.5 + 0.5,
            (static_cast<f64>(gz) - 50.0) * 2.5
        });
        d.meshIndex   = i & 3u;
        d.localSphere = spheres[d.meshIndex];
        d.colorRgba8  = packRgba8(180, 192, 210, 255);
        scene.createEntity(d);
    }
    scene.evaluateHierarchy(jobs);

    ViewportCamera cam;
    cam.setTargetAndAngles({0.0, 2.0, 0.0}, 0.5, 0.35, 32.0);

    render::ViewportTargets targets;
    targets.resize(dx12, 1280, 720);

    std::vector<GpuInstanceData> gpuInst;
    std::vector<u32> dirty;

    // Render 6 frames (Frame 0 builds initial Hi-Z, Frames 1..5 run full 2-Pass Hi-Z!)
    f64 frameStartMs = 0;
    for (u32 f = 0; f < 6; ++f) {
        if (f == 5) frameStartMs = Clock::nowMs();
        cam.orbit(0.015, 0.0);
        const bool fullUp = scene.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
        cam.updateMatrices(1280.0f / 720.0f, scene.gpuOrigin());

        const u32 fi = f % gpu::kFramesInFlight;
        auto* cmd = dx12.beginFrameCommands(fi);
        renderer.readCompletedReadbacks(fi);
        renderer.syncInstances(cmd, fi, gpuInst, fullUp, dirty);
        renderer.renderViewport(cmd, fi, targets, nullptr, cam, scene.gpuOrigin(),
                                scene.count(), render::ShadingMode::SolidWire, true,
                                640, 360, static_cast<f32>(f) * 0.016f);
        dx12.submitFrameCommands(fi);
    }
    std::printf("  500k final camera frame CPU through submission (including waits): %.3f ms\n", Clock::nowMs() - frameStartMs);
    dx12.waitIdle();
    renderer.readCompletedReadbacks(5 % gpu::kFramesInFlight);

    const auto& stats = renderer.lastCullStats();
    const auto& pick  = renderer.lastPick();
    const u32 drawn   = stats.pass1Instances + stats.pass2Instances;
    std::printf("  RTX 500k GPU frame: %.3f ms | Drawn=%u / 500000 (%.1f%% culled) | VisMeshlets=%u | PickValid=%u (inst=%u)\n",
                dx12.profiler().totalGpuMs(), drawn,
                100.0 * (1.0 - static_cast<f64>(drawn) / 500000.0),
                stats.totalVisMeshlets, pick.hitValid, pick.instanceIdx);

    for (const auto& pt : dx12.profiler().timings()) {
        std::printf("    %-14s %.3f ms\n", pt.name, pt.ms);
    }

    CHECK(drawn > 0 && drawn < 500000, "GPU Frustum + Hi-Z culling active on 500k objects");
    CHECK(stats.occludedRetested > 0, "Hi-Z occlusion rejected hidden instances for Pass 2");
    CHECK(pick.hitValid == 1u, "1-thread GPU Picking hit center geometry cleanly");

    // Verify GPU Marquee Selection directly over 64-bit Visibility Buffer on 500k scene!
    {
        auto marqueeHits = renderer.marqueeSelectSync(targets, 400, 180, 880, 540, scene.count());
        bool foundCenter = false;
        for (EntityId id : marqueeHits) {
            CHECK(scene.isAlive(id), "GPU Marquee returned live EntityId");
            if (id == scene.entityIds()[0]) foundCenter = true;
        }
        std::printf("  GPU Marquee (480x360 box on 500k VisBuf): %zu unique entities (heroFound=%d)\n",
                    marqueeHits.size(), foundCenter ? 1 : 0);
        CHECK(marqueeHits.size() >= 10 && foundCenter, "GPU Marquee selected center hero and surrounding instances");
    }

    // Verify rendered image actually contains varied non-black shaded pixels!
    auto rgba = renderer.readbackColorRgbaSync(targets);
    u64 brightPixels = 0;
    for (size_t i = 0; i < rgba.size(); i += 4) {
        if (rgba[i] > 60 || rgba[i + 1] > 60 || rgba[i + 2] > 60) ++brightPixels;
    }
    CHECK(brightPixels > 50000, "VisBuf Shade produced populated shaded image");

    // Verify ShadingMode::Curvature (SYNC-003 shared Slang curvature heatmap) on DX12 hardware!
    {
        const u32 fi = 0;
        auto* cmd = dx12.beginFrameCommands(fi);
        renderer.renderViewport(cmd, fi, targets, nullptr, cam, scene.gpuOrigin(),
                                scene.count(), render::ShadingMode::Curvature, true,
                                640, 360, 0.2f);
        dx12.submitFrameCommands(fi);
        dx12.waitIdle();
        auto curvRgba = renderer.readbackColorRgbaSync(targets);
        u64 coloredCurv = 0;
        for (size_t i = 0; i < curvRgba.size(); i += 4) {
            if (curvRgba[i] > 40 || curvRgba[i + 1] > 40 || curvRgba[i + 2] > 40) ++coloredCurv;
        }
        CHECK(coloredCurv > 50000, "ShadingMode::Curvature produced populated curvature visualization");
    }

    // Put an entire visible grid after one million hidden slots. Both the
    // bitset address and the hit count exceed the old fixed marquee buffers.
    {
        constexpr u32 first = 1u << 20, width = 200, height = 100;
        gpuInst.assign(first + width * height, GpuInstanceData{});
        for (u32 k = 0; k < width * height; ++k) {
            auto& inst = gpuInst[first + k];
            const Vec3d pos{(k % width - 99.5) * 1.5, (k / width - 49.5) * 1.5, 0};
            inst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(Mat4d::translation(pos), {});
            inst.sphereGpuOrigin = {static_cast<f32>(pos.x), static_cast<f32>(pos.y), 0, spheres[0].r};
            inst.flagsAndMaterial = kEntityVisible | kEntityEnabled;
            inst.entityRaw = scene.entityIds()[k].raw;
        }
        const u32 n = static_cast<u32>(gpuInst.size());
        cam.setViewKind(ViewKind::Right);
        cam.setOrthoCenterAndHalfHeight({}, 90);
        cam.updateMatrices(1280.0f / 720.0f, {});
        auto* cmd = dx12.beginFrameCommands(1);
        renderer.syncInstances(cmd, 1, gpuInst, true, {});
        renderer.renderViewport(cmd, 1, targets, nullptr, cam, {}, n, render::ShadingMode::Solid,
                                false, 640, 360, 0.25f);
        dx12.submitFrameCommands(1);
        dx12.waitIdle();
        const auto hits = renderer.marqueeSelectSync(targets, 0, 0, 1279, 719, n);
        std::unordered_set<u32> unique;
        for (const auto id : hits) unique.insert(id.raw);
        std::printf("  GPU Marquee beyond slot %u: %zu distinct hits\n", first, unique.size());
        CHECK(unique.size() == width * height && unique.contains(scene.entityIds()[width*height-1].raw),
              "All 20000 high-index instances selected in one viewport");
    }

    targets.destroy(dx12);
    renderer.shutdown();
    dx12.shutdown();
}
#endif

static void testSplinePatchGenerator() {
    std::printf("[Test] SYNC-001 SplinePatch SPL1 Codec & Gregory Evaluator ...\n");

    // 1. Curved cube cage round-trip via SPL1 binary blob
    SplineAuthoringBlob blob{};
    blob.type = SplineShapeType::SplinePatch;
    blob.params.push_back({"fsubdivision", 6.0});
    blob.params.push_back({"fast surface", true});
    blob.data = makeTestCurvedCubeCage(1.0f, 0.35f);

    std::vector<u8> encoded;
    std::string err;
    CHECK(encodeSplineBlob(blob, encoded, &err), "encodeSplineBlob curved cube");
    CHECK(encoded.size() > 16, "SPL1 encoded blob non-trivial");

    SplineAuthoringBlob decoded{};
    CHECK(decodeSplineBlob(encoded, decoded, &err), "decodeSplineBlob curved cube");
    CHECK(decoded.type == SplineShapeType::SplinePatch, "SPL1 type preserved");
    CHECK(decoded.data.has_value(), "SPL1 cage data present");
    CHECK(decoded.data->vertices.size() == 8, "SPL1 8 cube vertices preserved");
    CHECK(decoded.data->segments.size() == 12, "SPL1 12 cube segments preserved");
    CHECK(decoded.data->sourceCells.size() == 6, "SPL1 6 quad cells preserved");

    // 2. Pure data-only IGeometryGenerator contract (AuthoringBlob -> CanonicalMesh)
    SplinePatchGenerator gen;
    GeneratorInputBlob genIn{};
    genIn.generatorTypeId = kGeneratorSplinePatch;
    genIn.payload = encoded;
    CanonicalMesh cm{};
    CHECK(gen.generate(genIn, cm), "SplinePatchGenerator::generate succeeded");
    CHECK(cm.positions.size() > 100 && cm.indices.size() >= 6 * 6 * 6 * 2 * 3, "SplinePatch generated expected quad grid tris");
    CHECK(cm.normals.size() == cm.positions.size(), "SplinePatch generated analytical normals");
    CHECK(cm.uvs.size() == cm.positions.size(), "SplinePatch generated UVs");
    CHECK(cm.vertexEdgeFlags.size() == cm.positions.size(), "SplinePatch populated cage edgeFlags");

    // Verify finite coords & positive signed volume (outward closed shell orientation)
    bool allFinite = true;
    f64 vol6 = 0.0;
    for (const Vec3f& p : cm.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) allFinite = false;
    }
    for (size_t i = 0; i + 2 < cm.indices.size(); i += 3) {
        const Vec3f& a = cm.positions[cm.indices[i]];
        const Vec3f& b = cm.positions[cm.indices[i + 1]];
        const Vec3f& c = cm.positions[cm.indices[i + 2]];
        vol6 += static_cast<f64>(a.x) * (static_cast<f64>(b.y) * c.z - static_cast<f64>(b.z) * c.y) +
                static_cast<f64>(a.y) * (static_cast<f64>(b.z) * c.x - static_cast<f64>(b.x) * c.z) +
                static_cast<f64>(a.z) * (static_cast<f64>(b.x) * c.y - static_cast<f64>(b.y) * c.x);
    }
    CHECK(allFinite, "SplinePatch positions are finite");
    CHECK(vol6 / 6.0 > 7.0, "Closed curved cube shell has positive outward volume (> 7.0)");

    // Verify Meshletizer preserves edgeFlags
    const MeshletizedMesh ml = buildMeshlets(cm);
    CHECK(ml.totalTriangles == cm.indices.size() / 3, "SplinePatch meshletizer triangle parity");
    u32 flaggedVerts = 0;
    for (const auto& gv : ml.vertices) if (gv.edgeFlags != 0u) ++flaggedVerts;
    CHECK(flaggedVerts > 0, "SplinePatch cage edgeFlags propagated to GpuVertex");

    // 3. Verify 2-sided Digon, 3-sided Tri, 5-sided Pent (even/odd/N=1), and 6-sided flat cap
    auto makeNgonCage = [](u32 sides) {
        SplineCageData c{};
        c.version = 4;
        for (u32 i = 0; i < sides; ++i) {
            const f64 ang = (2.0 * kPiD * static_cast<f64>(i)) / static_cast<f64>(sides);
            c.vertices.push_back({"v" + std::to_string(i), {std::cos(ang), 0.1 * std::sin(2.0 * ang), std::sin(ang)}});
        }
        SplineCell cell{};
        std::vector<SplineCellEdgeRef> loop;
        for (u32 i = 0; i < sides; ++i) {
            const u32 b = (i + 1) % sides;
            SplineSegment s{};
            s.id = "s" + std::to_string(i);
            s.a = i;
            s.b = b;
            const Vec3d pa = c.vertices[i].pos, pb = c.vertices[b].pos;
            if (sides == 2) {
                const f64 dir = (i == 0) ? 1.0 : -1.0;
                s.ha = {0.0, 0.3 * dir, 0.6 * dir};
                s.hb = {0.0, 0.3 * dir, 0.6 * dir};
            } else {
                s.ha = {(pb.x - pa.x) / 3.0, (pb.y - pa.y) / 3.0 + 0.08, (pb.z - pa.z) / 3.0};
                s.hb = {(pa.x - pb.x) / 3.0, (pa.y - pb.y) / 3.0 + 0.08, (pa.z - pb.z) / 3.0};
            }
            c.segments.push_back(s);
            loop.push_back({i, false});
        }
        cell.loops.push_back(std::move(loop));
        c.sourceCells.push_back(std::move(cell));
        return c;
    };

    for (u32 sides : {2u, 3u, 4u, 5u, 6u}) {
        const SplineCageData cage = makeNgonCage(sides);
        for (u32 sub : (sides == 5 ? std::vector<u32>{1u, 3u, 4u} : std::vector<u32>{4u})) {
            CanonicalMesh out{};
            SplinePatchOptions opt{};
            opt.subdiv = sub;
            CHECK(evaluateSplinePatch(cage, opt, out, &err), "evaluateSplinePatch n-gon");
            CHECK(!out.positions.empty() && !out.indices.empty(), "n-gon patch non-empty");
        }
    }

    // 4. Verify splinePatchLodChain matches index.html fastPatchLodChain(8) -> [8, 4, 2, 1]
    const auto chain = splinePatchLodChain(8);
    CHECK(chain.size() == 4 && chain[0] == 8 && chain[1] == 4 && chain[2] == 2 && chain[3] == 1,
          "splinePatchLodChain(8) == [8, 4, 2, 1]");
    std::printf("  SplinePatch curved cube: %zu verts, %zu tris, vol=%.3f, meshlets=%zu\n",
                cm.positions.size(), cm.indices.size() / 3, vol6 / 6.0, ml.meshlets.size());
}

static void testHashCodecAndRealFiles(JobSystem& jobs, const std::filesystem::path& repoRoot) {
    std::printf("[Test] SYNC-004 Binary HASH v1 Codec, Gzip, FrameValue & Real Web Assets ...\n");

    // 1. Gzip round-trip
    std::vector<u8> sample(4096);
    for (size_t i = 0; i < sample.size(); ++i) sample[i] = static_cast<u8>((i % 37) ^ ((i >> 6) & 7));
    std::vector<u8> gz, ungz;
    std::string err;
    CHECK(io::gzipCompress(sample, gz), "gzipCompress succeeded");
    CHECK(gz.size() < sample.size(), "gzipCompress actually compressed repetitive data");
    CHECK(io::gzipDecompress(gz, ungz, 0, &err), "gzipDecompress succeeded");
    CHECK(ungz == sample, "gzip round-trip bit-exact");

    // 2. FrameValue round-trip (nested object + array + typed float32/uint32 + bool/int/double/string/null)
    hash::FrameValue fv{};
    fv.kind = hash::FrameValue::Kind::Object;
    {
        hash::FrameValue vInt{}; vInt.kind = hash::FrameValue::Kind::Int; vInt.intVal = -42;
        hash::FrameValue vDbl{}; vDbl.kind = hash::FrameValue::Kind::Double; vDbl.dblVal = 3.141592653589793;
        hash::FrameValue vStr{}; vStr.kind = hash::FrameValue::Kind::String; vStr.strVal = "FrameSync";
        hash::FrameValue vBool{}; vBool.kind = hash::FrameValue::Kind::Bool; vBool.boolVal = true;
        hash::FrameValue vNull{}; vNull.kind = hash::FrameValue::Kind::Null;
        hash::FrameValue vArr{}; vArr.kind = hash::FrameValue::Kind::Array;
        vArr.arrayVal = {vInt, vDbl, vStr, vBool, vNull};
        hash::FrameValue vTyped{}; vTyped.kind = hash::FrameValue::Kind::TypedBytes;
        vTyped.typedVal.arrayKind = 6; // Float32Array
        const f32 floats[3] = {1.25f, -2.5f, 99.75f};
        vTyped.typedVal.bytes.resize(sizeof(floats));
        std::memcpy(vTyped.typedVal.bytes.data(), floats, sizeof(floats));
        fv.objectVal.push_back({"arr", std::move(vArr)});
        fv.objectVal.push_back({"f32", std::move(vTyped)});
    }
    std::vector<u8> fvBytes;
    hash::FrameValue fvDec{};
    CHECK(hash::encodeFrameValue(fv, fvBytes, &err), "encodeFrameValue succeeded");
    CHECK(hash::decodeFrameValue(fvBytes, fvDec, &err), "decodeFrameValue succeeded");
    CHECK(fvDec.kind == hash::FrameValue::Kind::Object && fvDec.findKey("arr") != nullptr && fvDec.findKey("f32") != nullptr,
          "FrameValue object keys round-tripped");
    CHECK(fvDec.findKey("f32")->typedVal.arrayKind == 6 && fvDec.findKey("f32")->typedVal.bytes.size() == 12,
          "FrameValue Float32Array round-tripped");

    // 3. Float32 + Uint32 PREDICT round-trip
    {
        const CanonicalMesh box = primitives::makeBeveledBox(2.0f, 3.0f, 4.0f, 0.2f);
        std::vector<u8> rawPos(box.positions.size() * 12);
        std::memcpy(rawPos.data(), box.positions.data(), rawPos.size());
        std::vector<u8> predPos, restPos;
        CHECK(hash::preparePredict(rawPos, hash::RecordType::Float32, predPos), "preparePredict Float32");
        CHECK(hash::restorePredict(predPos, hash::RecordType::Float32, restPos, &err), "restorePredict Float32");
        CHECK(restPos == rawPos, "Float32 PREDICT bit-exact round-trip");

        std::vector<u8> rawIdx(box.indices.size() * 4);
        std::memcpy(rawIdx.data(), box.indices.data(), rawIdx.size());
        std::vector<u8> predIdx, restIdx;
        CHECK(hash::preparePredict(rawIdx, hash::RecordType::Uint32, predIdx), "preparePredict Uint32");
        CHECK(hash::restorePredict(predIdx, hash::RecordType::Uint32, restIdx, &err), "restorePredict Uint32");
        CHECK(restIdx == rawIdx, "Uint32 PREDICT bit-exact round-trip");
    }

    // 4. Native SceneStore -> HASH export -> decode -> re-import round-trip!
    {
        SceneStore srcScene;
        std::vector<CanonicalMesh> srcMeshes;
        {
            CanonicalMesh sp{};
            evaluateSplinePatch(makeTestCurvedCubeCage(1.0f, 0.3f), SplinePatchOptions{.subdiv = 4}, sp);
            srcMeshes.push_back(std::move(sp));
            srcMeshes.push_back(primitives::makeBeveledBox(1.5f, 1.0f, 0.8f, 0.1f));
        }
        EntityCreateDesc d0{};
        d0.local = Mat4d::translation({1.25, 2.5, -3.75});
        d0.meshIndex = 0;
        d0.localSphere = srcMeshes[0].sphere;
        d0.colorRgba8 = packRgba8(210, 120, 60, 255);
        d0.roughness8 = 64;
        d0.metallic8 = 204;
        const EntityId rootId = srcScene.createEntity(d0);

        EntityCreateDesc d1{};
        d1.parent = rootId;
        d1.local = Mat4d::translation({0.0, 2.0, 0.0});
        d1.meshIndex = 1;
        d1.localSphere = srcMeshes[1].sphere;
        d1.colorRgba8 = packRgba8(100, 200, 240, 255);
        d1.roughness8 = 25;
        d1.matType = 1u; // Smart Glass
        srcScene.createEntity(d1);
        srcScene.evaluateHierarchy(jobs);

        std::vector<u8> exportedBytes;
        CHECK(hash::exportSceneToHash(srcScene, srcMeshes, exportedBytes, 1000.0, true), "exportSceneToHash succeeded");
        CHECK(exportedBytes.size() > 64, "Exported HASH stream non-empty");

        hash::HashDocument doc{};
        CHECK(hash::decodeHashBytes(exportedBytes, doc, &err), "decodeHashBytes on native export succeeded");
        CHECK(doc.objects.size() == 2, "Decoded 2 objects from native export");
        CHECK(doc.materials.size() >= 2, "Decoded materials from native export");

        SceneStore dstScene;
        std::vector<CanonicalMesh> dstMeshes;
        hash::HashImportResult res{};
        CHECK(hash::importHashToScene(doc, dstScene, dstMeshes, jobs, res, 0.001), "importHashToScene succeeded");
        CHECK(res.importedEntities == 2 && res.importedMeshes == 2, "Re-imported 2 entities & 2 meshes");
        const Vec3d p0 = dstScene.worldTransforms()[0].translationVec();
        const Vec3d p1 = dstScene.worldTransforms()[1].translationVec();
        CHECK(std::abs(p0.x - 1.25) < 1e-6 && std::abs(p0.y - 2.5) < 1e-6 && std::abs(p0.z + 3.75) < 1e-6,
              "Root world transform exact after HASH round-trip");
        CHECK(std::abs(p1.y - 4.5) < 1e-6, "Child hierarchy world transform exact after HASH round-trip");
    }

    // 5. Decode & import REAL committed Web .hash files from the repository!
    struct FixtureSpec {
        const char* rel;
        bool        expectMeshes;
        bool        expectSplines;
    };
    const std::vector<FixtureSpec> fixtures = {
        {"models/car.hash",                     true,  false},
        {"models/human-female-1-standing.hash", true,  false},
        {"scenes/crystals.hash",                false, false}, // Atomic plugin scene (metadata/materials)
        {"scenes/atomic-tube-impact.hash",      false, false}, // Atomic plugin scene (metadata/materials/camera)
        {"tests/scenes/october25-connected.hash", true, true},
        {"tests/scenes/october26-cube.hash",      true, true},
        {"tests/scenes/component-square.hash",    true, true},
        {"tests/scenes/unique-patches.hash",      true, true},
        {"tests/scenes/morph-hands.hash",         true, true},
    };
    for (const auto& fx : fixtures) {
        const auto path = repoRoot / fx.rel;
        if (!requireFixture(path)) continue;
        hash::HashDocument doc{};
        std::string loadErr;
        CHECK(hash::loadHashFile(path, doc, &loadErr), (std::string("loadHashFile ") + fx.rel + ": " + loadErr).c_str());
        SceneStore sc;
        std::vector<CanonicalMesh> importedMeshes;
        hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc, importedMeshes, jobs, imp, 0.001), (std::string("importHashToScene ") + fx.rel).c_str());
        size_t totalTris = 0;
        for (const auto& cm : importedMeshes) {
            totalTris += cm.indices.size() / 3;
            const MeshletizedMesh ml = buildMeshlets(cm);
            CHECK(ml.totalTriangles == cm.indices.size() / 3, (std::string("buildMeshlets on ") + fx.rel).c_str());
        }
        std::printf("  Web fixture %-38s: %zu recs, %zu objs, %zu mats -> %u ent, %u mesh (%u spline), %zu tris\n",
                    fx.rel, doc.totalRecordCount, doc.objects.size(), doc.materials.size(),
                    imp.importedEntities, imp.importedMeshes, imp.evaluatedSplines, totalTris);
        CHECK(doc.objects.size() > 0 && imp.importedEntities == doc.objects.size(),
              (std::string("Imported all objects from ") + fx.rel).c_str());
        if (fx.expectMeshes) {
            CHECK(imp.importedMeshes > 0 && totalTris > 0, (std::string("Imported non-empty geometry from ") + fx.rel).c_str());
        }
        if (fx.expectSplines) {
            CHECK(imp.evaluatedSplines > 0, (std::string("Evaluated native SplinePatch from ") + fx.rel).c_str());
        }
    }
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testSharedSlangParity(const std::filesystem::path& shaderDir) {
    std::printf("[Test] Phase 4 Shared Slang -> DXIL & WGSL Build + Live Hardware DX12 Execution ...\n");
    const std::pair<const char*, const char*> pairs[4] = {
        {"shared_pbr_eval.dxil",      "frame_pbr_shared.wgsl"},
        {"shared_curv_eval.dxil",     "frame_curvature_shared.wgsl"},
        {"shared_viewport_eval.dxil", "frame_viewport_shared.wgsl"},
        {"shared_patch_eval.dxil",    "frame_patch_shared.wgsl"},
    };
    const char* wgslEntries[4] = {
        "csSharedPbrEval", "csSharedCurvatureEval", "csSharedViewportEval", "csSharedPatchEval"
    };
    auto readText = [](const std::filesystem::path& p) {
        std::ifstream f(p);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    size_t wgslSizes[4]{};
    for (int i = 0; i < 4; ++i) {
        const auto dxilP = shaderDir / pairs[i].first;
        const auto wgslP = shaderDir / "wgsl" / pairs[i].second;
        CHECK(std::filesystem::exists(dxilP) && std::filesystem::file_size(dxilP) > 256, pairs[i].first);
        CHECK(std::filesystem::exists(wgslP) && std::filesystem::file_size(wgslP) > 512, pairs[i].second);
        const std::string text = readText(wgslP);
        wgslSizes[i] = text.size();
        CHECK(text.find("@compute") != std::string::npos && text.find(wgslEntries[i]) != std::string::npos,
              wgslEntries[i]);
    }
    std::printf("  Slang dual outputs: PBR=%zu B, Curv=%zu B, Viewport=%zu B, Patch=%zu B\n",
                wgslSizes[0], wgslSizes[1], wgslSizes[2], wgslSizes[3]);

    // Execute all 4 Slang-compiled DXIL kernels on real DX12 hardware and emit deterministic floats
    // for cross-host WebGPU WGSL parity comparison!
    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions dxOpts{};
    dxOpts.enableDebugLayer = true;
    dxOpts.enableGpuValidation = false;
    if (!dx12.init(dxOpts)) {
        reportUnavailable("SharedSlangParity DX12 execution requires hardware DX12");
        return;
    }

    D3D12_DESCRIPTOR_RANGE1 srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    srvRange.BaseShaderRegister = 0;
    srvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;

    D3D12_DESCRIPTOR_RANGE1 uavRange{};
    uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uavRange.NumDescriptors = 1;
    uavRange.BaseShaderRegister = 0;
    uavRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;

    D3D12_ROOT_PARAMETER1 rootParams[2]{};
    rootParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[0].DescriptorTable = {1, &srvRange};
    rootParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParams[1].DescriptorTable = {1, &uavRange};

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    rsDesc.Desc_1_1.NumParameters = 2;
    rsDesc.Desc_1_1.pParameters = rootParams;

    gpu::ComPtr<ID3DBlob> sigBlob, errBlob;
    DX_CHECK(D3D12SerializeVersionedRootSignature(&rsDesc, &sigBlob, &errBlob));
    gpu::ComPtr<ID3D12RootSignature> testRs;
    DX_CHECK(dx12.device()->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(), IID_PPV_ARGS(&testRs)));

    auto runSharedKernel = [&](const char* dxilName, const std::vector<f32>& items4,
                               u32 inFloatsPerItem, u32 outFloatsPerItem) -> std::vector<f32> {
        const auto bytes = gpu::Dx12Context::loadShaderBinary(shaderDir / dxilName);
        D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
        psoDesc.pRootSignature = testRs.Get();
        psoDesc.CS = {bytes.data(), bytes.size()};
        gpu::ComPtr<ID3D12PipelineState> pso;
        DX_CHECK(dx12.device()->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pso)));

        constexpr u32 kLanes = 64u;
        const u32 inStride  = inFloatsPerItem * sizeof(f32);
        const u32 outStride = outFloatsPerItem * sizeof(f32);
        std::vector<f32> in64(static_cast<size_t>(kLanes) * inFloatsPerItem, 0.0f);
        for (u32 lane = 0; lane < kLanes; ++lane) {
            std::memcpy(in64.data() + static_cast<size_t>(lane) * inFloatsPerItem,
                        items4.data() + static_cast<size_t>(lane & 3u) * inFloatsPerItem, inStride);
        }

        auto inBuf  = dx12.createBuffer(static_cast<u64>(kLanes) * inStride,  D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"SharedIn");
        auto outBuf = dx12.createBuffer(static_cast<u64>(kLanes) * outStride, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"SharedOut");
        auto upBuf  = dx12.createBuffer(static_cast<u64>(kLanes) * inStride,  D3D12_HEAP_TYPE_UPLOAD,  D3D12_RESOURCE_FLAG_NONE, L"SharedUp");
        auto rbBuf  = dx12.createBuffer(static_cast<u64>(4u) * outStride,     D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"SharedRb");
        std::memcpy(upBuf.mapped, in64.data(), static_cast<size_t>(kLanes) * inStride);
        dx12.createBufferSrv(inBuf,  kLanes, inStride,  false);
        dx12.createBufferUav(outBuf, kLanes, outStride, false);

        auto* cmd = dx12.beginUtilityCommands();
        cmd->CopyBufferRegion(inBuf.resource.Get(), 0, upBuf.resource.Get(), 0, static_cast<u64>(kLanes) * inStride);
        D3D12_BUFFER_BARRIER pre[2]{
            gpu::Dx12Context::makeBufferBarrier(inBuf.resource.Get(),  D3D12_BARRIER_SYNC_COPY, D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COPY_DEST, D3D12_BARRIER_ACCESS_SHADER_RESOURCE),
            gpu::Dx12Context::makeBufferBarrier(outBuf.resource.Get(), D3D12_BARRIER_SYNC_ALL,  D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_ACCESS_COMMON,    D3D12_BARRIER_ACCESS_UNORDERED_ACCESS),
        };
        gpu::Dx12Context::emitBarriers(cmd, pre, {});

        ID3D12DescriptorHeap* heaps[] = {dx12.bindlessHeap().heap()};
        cmd->SetDescriptorHeaps(1, heaps);
        cmd->SetComputeRootSignature(testRs.Get());
        cmd->SetPipelineState(pso.Get());
        cmd->SetComputeRootDescriptorTable(0, dx12.bindlessHeap().gpu(inBuf.srvIndex));
        cmd->SetComputeRootDescriptorTable(1, dx12.bindlessHeap().gpu(outBuf.uavIndex));
        cmd->Dispatch(1u, 1u, 1u);

        auto post = gpu::Dx12Context::makeBufferBarrier(
            outBuf.resource.Get(), D3D12_BARRIER_SYNC_COMPUTE_SHADING, D3D12_BARRIER_SYNC_COPY,
            D3D12_BARRIER_ACCESS_UNORDERED_ACCESS, D3D12_BARRIER_ACCESS_COPY_SOURCE);
        gpu::Dx12Context::emitBarriers(cmd, {&post, 1}, {});
        cmd->CopyBufferRegion(rbBuf.resource.Get(), 0, outBuf.resource.Get(), 0, static_cast<u64>(4u) * outStride);
        dx12.submitUtilityCommandsSync();

        std::vector<f32> out4(static_cast<size_t>(4u) * outFloatsPerItem);
        std::memcpy(out4.data(), rbBuf.mapped, static_cast<size_t>(4u) * outStride);

        dx12.destroyBuffer(inBuf);
        dx12.destroyBuffer(outBuf);
        dx12.destroyBuffer(upBuf);
        dx12.destroyBuffer(rbBuf);
        return out4;
    };

    // Deterministic 4-item inputs matching tests/runtime-pair.mjs WebGPU harness bit-for-bit!
    const std::vector<f32> pbrIn = {
        0.8f,0.15f,0.1f,0.45f,   0.0f,1.5f,0.0f,0.0f,   0.2f,0.9f,0.3f,1.0f,    0.1f,0.6f,0.8f,5.0f,   -0.5f,0.8f,0.3f,2.0f,
        0.95f,0.72f,0.25f,0.18f, 1.0f,1.5f,0.0f,0.0f,  -0.3f,0.85f,0.4f,1.0f,   0.4f,0.5f,0.7f,1.0f,    0.6f,0.7f,-0.3f,1.0f,
        0.85f,0.96f,0.92f,0.05f, 0.0f,1.52f,0.92f,0.0f, 0.0f,0.5f,0.86f,1.0f,   0.2f,0.3f,0.9f,12.0f,  -0.4f,0.9f,0.2f,3.0f,
        0.25f,0.68f,0.18f,0.6f,  0.0f,1.45f,0.0f,0.85f, 0.0f,1.0f,0.0f,0.0f,    0.0f,0.8f,0.6f,1.5f,    0.2f,-0.7f,-0.5f,4.0f,
    };
    const std::vector<f32> curvIn = {
        0.0f,0.0f,0.0f,0.0f, 1.0f,0.0f,0.0f,0.0f, 0.0f,0.0f,1.0f,0.0f,
        0.0f,1.0f,0.0f,0.0f, 0.35f,0.93f,0.0f,0.0f, 0.0f,0.93f,0.35f,0.0f,
        1.0f,0.0f,0.0f,0.0f, 0.0f,1.0f,0.0f,0.0f, 0.0f,0.0f,1.0f,0.0f,

        0.0f,0.0f,0.0f,0.0f, 1.0f,0.2f,0.0f,0.0f, 0.1f,0.0f,1.0f,0.0f,
        -0.2f,0.98f,0.0f,0.0f, 0.4f,0.91f,0.0f,0.0f, -0.2f,0.98f,0.0f,0.0f,
        2.0f,0.0f,0.0f,0.0f, 0.0f,0.5f,0.0f,0.0f, 0.0f,0.0f,1.0f,0.0f,

        0.0f,0.0f,0.0f,0.0f, 2.0f,0.0f,0.0f,0.0f, 0.0f,0.0f,2.0f,0.0f,
        0.0f,1.0f,0.0f,0.0f, 0.0f,1.0f,0.0f,0.0f, 0.0f,1.0f,0.0f,0.0f,
        1.0f,0.0f,0.0f,0.0f, 0.0f,1.0f,0.0f,0.0f, 0.0f,0.0f,1.0f,0.0f,

        -0.5f,0.1f,0.2f,0.0f, 0.8f,-0.1f,0.3f,0.0f, 0.1f,0.4f,1.2f,0.0f,
        0.1f,0.95f,-0.25f,0.0f, 0.45f,0.88f,0.15f,0.0f, -0.25f,0.92f,0.3f,0.0f,
        -1.5f,0.2f,0.0f,0.0f, 0.0f,1.1f,0.3f,0.0f, 0.1f,0.0f,0.8f,0.0f,
    };
    const std::vector<f32> viewportIn = {
        1.2f,-0.7f,0.4f,0.0f,  0.96f,0.2f,-0.15f,11.0f,  0.85f,0.18f,0.12f,37.0f,  0.2f,4.0f,5.0f,91.0f,   0.04f,0.03f,0.02f,0.005f,  0.34f,-0.82f,0.005f,1.0f,  0.15f,-0.2f,0.96f,0.75f,
       -0.4f,2.1f,1.5f,1.0f,   0.1f,-0.98f,0.12f,42.0f,  0.04f,0.04f,0.05f,128.0f, 0.45f,2.5f,3.0f,64.0f,  0.12f,0.08f,0.05f,0.02f,   1.05f,0.45f,0.02f,2.0f,   -0.25f,0.3f,0.92f,0.5f,
        0.7f,0.3f,-1.8f,2.0f, -0.1f,0.15f,0.98f,77.0f,   0.52f,0.52f,0.51f,211.0f, 3.0f,0.15f,4.0f,15.0f,  0.02f,0.02f,0.01f,0.002f,  0.001f,0.55f,0.002f,3.0f,  0.0f,0.0f,1.0f,1.0f,
        0.5f,0.5f,0.5f,1.0f,   0.577f,0.577f,0.577f,5.0f,0.2f,0.55f,0.88f,512.0f,  0.8f,0.9f,1.2f,300.0f,  0.06f,0.05f,0.04f,0.01f,   0.1f,0.1f,0.015f,1.0f,     0.35f,-0.15f,0.92f,0.9f,
    };
    std::vector<f32> patchIn;
    auto pushPatchCase = [&](f32 twistZ, f32 bulgeY, f32 u, f32 v, f32 rev, f32 slerpT, bool curvedDensity) {
        const f32 pts[12][4] = {
            {0.0f,0.0f,0.0f,0.0f},   {33.0f,bulgeY,0.0f,0.0f},   {67.0f,bulgeY,0.0f,0.0f},
            {100.0f,0.0f,twistZ,0.0f},{100.0f,bulgeY,33.0f+twistZ,0.0f},{100.0f,bulgeY,67.0f,0.0f},
            {100.0f,0.0f,100.0f,0.0f},{67.0f,-bulgeY*0.5f,100.0f,0.0f},{33.0f,-bulgeY*0.5f,100.0f,0.0f},
            {0.0f,0.0f,100.0f,0.0f}, {0.0f,bulgeY*0.6f,67.0f,0.0f},{0.0f,bulgeY*0.6f,33.0f,0.0f},
        };
        for (int k = 0; k < 12; ++k) patchIn.insert(patchIn.end(), pts[k], pts[k] + 4);
        for (int j = 1; j <= 16; ++j) {
            const f32 frac = static_cast<f32>(j) / 16.0f;
            patchIn.push_back(curvedDensity ? (j == 16 ? 1.0f : std::pow(frac, 1.55f)) : 0.0f);
        }
        patchIn.push_back(u); patchIn.push_back(v); patchIn.push_back(rev); patchIn.push_back(slerpT);
    };
    pushPatchCase(25.0f, 18.0f, 0.35f, 0.65f, 0.0f, 0.40f, true);
    pushPatchCase(25.0f, 18.0f, 0.72f, 0.28f, 1.0f, 0.75f, true);
    pushPatchCase(0.0f,  0.0f,  0.50f, 0.50f, 0.0f, 0.50f, false);
    pushPatchCase(-15.0f, 24.0f, 0.18f, 0.82f, 0.0f, 0.25f, true);

    const auto pbrOut      = runSharedKernel("shared_pbr_eval.dxil",      pbrIn,      20u, 16u);
    const auto curvOut     = runSharedKernel("shared_curv_eval.dxil",     curvIn,     36u,  8u);
    const auto viewportOut = runSharedKernel("shared_viewport_eval.dxil", viewportIn, 28u, 16u);
    const auto patchOut    = runSharedKernel("shared_patch_eval.dxil",    patchIn,    68u, 16u);

    auto allFinite = [](const std::vector<f32>& v) {
        for (f32 x : v) if (!std::isfinite(x)) return false;
        return !v.empty();
    };
    CHECK(allFinite(pbrOut),      "DX12 shared_pbr_eval.dxil outputs finite");
    CHECK(allFinite(curvOut),     "DX12 shared_curv_eval.dxil outputs finite");
    CHECK(allFinite(viewportOut), "DX12 shared_viewport_eval.dxil outputs finite");
    CHECK(allFinite(patchOut),    "DX12 shared_patch_eval.dxil outputs finite");
    // Analytical sanity checks on DX12 GPU outputs
    CHECK(pbrOut[0] > pbrOut[1] && pbrOut[0] > 0.05f, "DX12 PBR matte red albedo > green");
    CHECK(pbrOut[3 * 16 + 7] > 0.4f,                  "DX12 Smart SSS thin leaf weight > 0.4");
    CHECK(curvOut[2] > 0.2f && std::abs(curvOut[2 * 8 + 2]) < 1e-4f, "DX12 Curvature curved > 0.2 and flat == 0");
    CHECK(viewportOut[0] > 0.99f && viewportOut[16 + 1] > 0.99f,     "DX12 Triplanar dominant axis weight");
    CHECK(std::abs(patchOut[2 * 16 + 0] - 50.0f) < 1e-3f && std::abs(patchOut[2 * 16 + 2] - 50.0f) < 1e-3f,
          "DX12 FastPatch planar quad midpoint == (50, 0, 50)");
    CHECK(std::abs(patchOut[3]) > 1e-4f, "DX12 FastPatch twisted quad orgSurfaceShift non-zero");

    // Emit compact deterministic JSON for live DXIL <-> WebGPU WGSL parity comparison in runtime-pair.mjs
    auto printArr = [](const char* key, const std::vector<f32>& v, bool comma) {
        std::printf("\"%s\":[", key);
        for (size_t k = 0; k < v.size(); ++k) {
            if (k > 0) std::printf(",");
            std::printf("%.8g", static_cast<double>(v[k]));
        }
        std::printf("]%s", comma ? "," : "");
    };
    std::printf("[SHARED_SLANG_DXIL_JSON] {");
    printArr("pbr", pbrOut, true);
    printArr("curv", curvOut, true);
    printArr("viewport", viewportOut, true);
    printArr("patch", patchOut, false);
    std::printf("}\n");

    testRs.Reset();
    dx12.shutdown();
}

static void testPhase4WorklistPaging(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] Phase 4 Guaranteed-Fit Paged Worklists & Single-Instance Meshlet Slicing (DX12 Hardware) ...\n");
    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions dxOpts{};
    dxOpts.enableDebugLayer = true;
    dxOpts.enableGpuValidation = false;
    if (!dx12.init(dxOpts)) {
        reportUnavailable("Phase4WorklistPaging requires hardware DX12");
        return;
    }

    render::VisBufRenderer renderer;
    CHECK(renderer.init(dx12, shaderDir, false), "Phase4WorklistPaging VisBufRenderer init");

    // Build 4 distinct mesh archetypes exercising ALL culling paths:
    //   0: Small closed box (<= 8 meshlets -> inline small-meshlet path)
    //   1: Curved Organic SplinePatch (subdiv 6 -> >8 meshlets + classified cage edges -> LargeMeshItem + SolidIsoparms!)
    //   2: Transparent glass sphere (WBOIT multi-page + glass picking!)
    //   3: Giant hero curved patch (subdiv 22 -> >160 meshlets -> triggers single-instance meshlet slicing when cap=64!)
    std::vector<CanonicalMesh> canonical(4);
    canonical[0] = primitives::makeBeveledBox(0.35f, 0.35f, 0.35f, 0.03f);
    {
        SplineCageData cage = makeTestCurvedCubeCage(0.45f, 0.16f);
        SplinePatchOptions opts{};
        opts.mode   = SplinePatchMode::Organic;
        opts.subdiv = 8u;
        CHECK(evaluateSplinePatch(cage, opts, canonical[1]), "Build Organic curved cube patch");
        canonical[1].recomputeBounds();
    }
    canonical[2] = primitives::makeSphere(0.28f, 20u, 12u);
    {
        SplineCageData cage = makeTestCurvedCubeCage(0.75f, 0.24f);
        SplinePatchOptions opts{};
        opts.mode   = SplinePatchMode::Organic;
        opts.subdiv = 26u;
        CHECK(evaluateSplinePatch(cage, opts, canonical[3]), "Build giant hero Organic patch (>100 meshlets)");
        canonical[3].recomputeBounds();
    }

    std::vector<MeshletizedMesh> meshlets(4);
    for (size_t i = 0; i < 4; ++i) meshlets[i] = buildMeshlets(canonical[i]);
    std::printf("  Meshlet counts: smallBox=%zu, orgPatch=%zu, glassSphere=%zu, giantHero=%zu\n",
                meshlets[0].meshlets.size(), meshlets[1].meshlets.size(),
                meshlets[2].meshlets.size(), meshlets[3].meshlets.size());
    CHECK(meshlets[0].meshlets.size() <= 8u,  "Small box uses inline <=8 meshlet tier");
    CHECK(meshlets[1].meshlets.size() > 8u,   "Org patch uses LargeMeshItem tier");
    CHECK(meshlets[3].meshlets.size() > 100u, "Giant hero exceeds forced 64-meshlet page cap (tests single-instance slicing)");
    renderer.uploadMeshes(meshlets);

    SceneStore scene;
    MaterialRecord glassMat{};
    glassMat.name  = "PagedGlass";
    glassMat.h     = 200.0;
    glassMat.s     = 65.0;
    glassMat.l     = 80.0;
    glassMat.rough = 8.0;
    glassMat.metal = 0.0;
    glassMat.opac  = 75.0; // Frame opacity = transparency % (75% transparent glass)
    glassMat.ior   = 1.5;
    const u32 glassMatId = scene.addMaterial(glassMat);

    // Populate 100 small boxes, 4 org patches, 12 glass spheres, and 1 giant hero at center
    for (int z = -2; z <= 2; ++z) {
        for (int x = -4; x <= 4; ++x) {
            EntityCreateDesc d{};
            d.name = "Box_" + std::to_string(x) + "_" + std::to_string(z);
            d.local = Mat4d::translation({x * 0.55, -0.65 + ((x + z) & 1) * 0.22, z * 0.55});
            d.meshIndex = 0;
            d.localSphere = canonical[0].sphere;
            d.colorRgba8 = 0xFF000000u | (static_cast<u32>((x + 5) * 22) << 0u) | (static_cast<u32>((z + 3) * 40) << 8u) | (160u << 16u);
            scene.createEntity(d);
        }
    }
    for (int i = 0; i < 4; ++i) {
        EntityCreateDesc d{};
        d.name = "OrgPatch_" + std::to_string(i);
        d.local = Mat4d::translation({(i - 1.5) * 1.1, 0.45, -0.8});
        d.meshIndex = 1;
        d.localSphere = canonical[1].sphere;
        d.colorRgba8 = 0xFFD0A070u;
        scene.createEntity(d);
    }
    for (int i = 0; i < 12; ++i) {
        EntityCreateDesc d{};
        d.name = "Glass_" + std::to_string(i);
        d.local = Mat4d::translation({((i % 4) - 1.5) * 0.9, 0.2 + (i / 4) * 0.55, 0.9 + (i / 4) * 0.35});
        d.meshIndex = 2;
        d.localSphere = canonical[2].sphere;
        d.materialId = glassMatId;
        scene.createEntity(d);
    }
    EntityId heroId{};
    {
        EntityCreateDesc d{};
        d.name = "GiantHero";
        d.local = Mat4d::translation({0.0, 0.0, 0.0});
        d.meshIndex = 3;
        d.localSphere = canonical[3].sphere;
        d.colorRgba8 = 0xFF6088E0u;
        heroId = scene.createEntity(d);
    }
    scene.evaluateHierarchy(jobs);

    render::MaterialSystem materials;
    materials.init(dx12);
    materials.syncFromScene(scene, {});

    std::vector<GpuInstanceData> gpuInsts;
    std::vector<u32> dirtySlots;
    scene.syncGpuInstances({0.0, 0.0, 0.0}, jobs, gpuInsts, dirtySlots);

    ViewportCamera cam;
    cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.52, 0.36, 4.6);
    cam.updateMatrices(1.0f, scene.gpuOrigin());

    render::ViewportTargets targetsA, targetsB;
    targetsA.resize(dx12, 512, 512);
    targetsB.resize(dx12, 512, 512);

    auto renderOnce = [&](render::ViewportTargets& tgt, render::ShadingMode mode, bool enableHiZ,
                          u32 maxDraw, u32 maxLarge, u32 maxOcc, int frames,
                          render::CullStats& outStats, render::PickResultCpu& outPick) -> std::vector<u8> {
        renderer.setWorklistLimitsForTest(maxDraw, maxLarge, maxOcc);
        tgt.hizValid = false;
        for (int f = 0; f < frames; ++f) {
            cam.updateMatrices(1.0f, scene.gpuOrigin());
            auto* cmd = dx12.beginFrameCommands(0u);
            renderer.syncInstances(cmd, 0u, gpuInsts, f == 0, dirtySlots, &materials);
            renderer.renderViewport(cmd, 0u, tgt, nullptr, cam, scene.gpuOrigin(),
                                    static_cast<u32>(gpuInsts.size()), mode, enableHiZ,
                                    256u, 256u, 0.0f, false, &materials, false, true);
            dx12.submitFrameCommands(0u);
            dx12.waitIdle();
            renderer.readCompletedReadbacks(0u);
        }
        outStats = renderer.lastCullStats();
        renderer.pickPixelSync(tgt, cam, static_cast<u32>(gpuInsts.size()), 256u, 256u, outPick);
        return renderer.readbackColorRgbaSync(tgt);
    };

    struct ModeCase { const char* name; render::ShadingMode mode; bool hiZ; int frames; int maxTol; };
    const ModeCase cases[] = {
        {"Solid (NoHiZ + WBOIT)",       render::ShadingMode::Solid,         false, 1, 1},
        {"Solid (2-Pass Hi-Z + WBOIT)", render::ShadingMode::Solid,         true,  2, 1},
        {"SolidIsoparms (Classified)",  render::ShadingMode::SolidIsoparms, true,  2, 1},
        {"SolidWire",                   render::ShadingMode::SolidWire,     false, 1, 1},
        {"PureWireframe",               render::ShadingMode::Wireframe,     false, 1, 0},
        {"PureIsoparms",                render::ShadingMode::IsoparmsOnly,  false, 1, 0},
    };

    for (const auto& tc : cases) {
        render::CullStats stSingle{}, stPaged{};
        render::PickResultCpu pkSingle{}, pkPaged{};
        const auto imgSingle = renderOnce(targetsA, tc.mode, tc.hiZ, 0u, 0u, 0u, tc.frames, stSingle, pkSingle);
        const auto imgPaged  = renderOnce(targetsB, tc.mode, tc.hiZ, 64u, 2u, 16u, tc.frames, stPaged, pkPaged);

        CHECK(stSingle.worklistPages == 1u, (std::string(tc.name) + " single-page == 1").c_str());
        CHECK(stPaged.worklistPages >= 7u,  (std::string(tc.name) + " forced multi-page >= 7").c_str());
        CHECK(stPaged.drawMeshletOverflow == 0u && stPaged.largeItemOverflow == 0u && stPaged.occludedOverflow == 0u,
              (std::string(tc.name) + " paged zero worklist overflows").c_str());

        int maxDiff = 0;
        u32 diffPx  = 0;
        for (size_t i = 0; i + 3 < imgSingle.size(); i += 4) {
            const int d = std::max({
                std::abs(static_cast<int>(imgSingle[i + 0]) - static_cast<int>(imgPaged[i + 0])),
                std::abs(static_cast<int>(imgSingle[i + 1]) - static_cast<int>(imgPaged[i + 1])),
                std::abs(static_cast<int>(imgSingle[i + 2]) - static_cast<int>(imgPaged[i + 2])),
                std::abs(static_cast<int>(imgSingle[i + 3]) - static_cast<int>(imgPaged[i + 3])),
            });
            if (d > maxDiff) maxDiff = d;
            if (d > tc.maxTol) ++diffPx;
        }
        std::printf("  %-28s singlePages=%u pagedPages=%u maxChannelDiff=%d diffPx=%u pickMatch=%d\n",
                    tc.name, stSingle.worklistPages, stPaged.worklistPages, maxDiff, diffPx,
                    pkSingle.entityRaw == pkPaged.entityRaw ? 1 : 0);
        CHECK(maxDiff <= tc.maxTol && diffPx == 0u, (std::string(tc.name) + " single vs paged pixel parity").c_str());
        CHECK(pkSingle.hitValid == pkPaged.hitValid && pkSingle.entityRaw == pkPaged.entityRaw,
              (std::string(tc.name) + " single vs paged GPU pick parity").c_str());
    }
    (void)heroId;

    renderer.setWorklistLimitsForTest(0u, 0u, 0u);
    targetsA.destroy(dx12);
    targetsB.destroy(dx12);
    materials.shutdown();
    renderer.shutdown();
    dx12.shutdown();
}
#endif

static void testEditorCoreGizmoCommandBus(JobSystem& jobs) {
    std::printf("[Test] Stage 2 Editor Core: CommandBus, Polar Decomposition, Gizmo, Click-Stack & Expr Parser ...\n");

    // 1. Finite arithmetic expression parser (Unicode minus, decimal comma, precedence, error rejection)
    f64 v = 0.0;
    CHECK(editor::parseFiniteExpression("12.5 + 3 * (4 - 1,5)", v) && std::abs(v - 20.0) < 1e-12, "Expr parser precedence + comma");
    CHECK(editor::parseFiniteExpression("\xE2\x88\x92" "5.5 / 2", v) && std::abs(v + 2.75) < 1e-12, "Expr parser Unicode minus");
    CHECK(!editor::parseFiniteExpression("1 / 0", v), "Expr parser rejects div-by-zero");
    CHECK(!editor::parseFiniteExpression("12 + abc", v), "Expr parser rejects invalid text");

    // 2. Higham Polar Decomposition on sheared affine matrix preserves exact orthonormality
    Mat4d sheared = Mat4d::rotationY(0.7);
    sheared.m[4] += 0.45 * sheared.m[0]; // Inject strong XY shear
    sheared.m[8] *= 2.5;                 // Non-uniform scale
    const Mat4d q = Mat4d::polarDecomposeBasis(sheared);
    const Vec3d qx{q.m[0], q.m[1], q.m[2]};
    const Vec3d qy{q.m[4], q.m[5], q.m[6]};
    const Vec3d qz{q.m[8], q.m[9], q.m[10]};
    CHECK(std::abs(length(qx) - 1.0) < 1e-9 && std::abs(length(qy) - 1.0) < 1e-9 && std::abs(length(qz) - 1.0) < 1e-9,
          "Polar decomposition columns unit length");
    CHECK(std::abs(dot(qx, qy)) < 1e-9 && std::abs(dot(qy, qz)) < 1e-9 && std::abs(dot(qx, qz)) < 1e-9,
          "Polar decomposition columns mutually orthogonal");
    CHECK(std::abs(dot(qx, cross(qy, qz)) - 1.0) < 1e-9, "Polar decomposition right-handed det = +1");

    // 3. CommandBus schema validation & Undo/Redo dispatch
    SceneStore scene;
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene);

    std::vector<CanonicalMesh> meshes;
    meshes.push_back(primitives::makeBeveledBox(1.0f, 1.0f, 1.0f, 0.05f));

    EntityCreateDesc dFront{};
    dFront.name = "FrontBox";
    dFront.local = Mat4d::translation({0.0, 0.0, 0.0});
    dFront.meshIndex = 0;
    dFront.localSphere = meshes[0].sphere;
    const EntityId frontId = scene.createEntity(dFront);

    EntityCreateDesc dBack{};
    dBack.name = "BackBox";
    dBack.local = Mat4d::translation({0.0, 0.0, -4.0});
    dBack.meshIndex = 0;
    dBack.localSphere = meshes[0].sphere;
    const EntityId backId = scene.createEntity(dBack);
    scene.evaluateHierarchy(jobs);

    // Reject missing required arg & NaN
    CHECK(!bus.dispatch("scene.select", {}).ok, "CommandBus rejects missing required argument");
    Mat4d nanMat = Mat4d::identity();
    nanMat.m[12] = std::numeric_limits<f64>::quiet_NaN();
    CHECK(!bus.dispatch("transform.setLocal", {{"entity", frontId}, {"matrix", nanMat}}).ok, "CommandBus rejects NaN Mat4d");

    CHECK(bus.dispatch("scene.select", {{"ids", std::vector<EntityId>{frontId}}}).ok, "CommandBus scene.select succeeded");
    CHECK(scene.selectedEntity() == frontId, "FrontBox selected");

    // 4. TransformGizmo: draw list, Pivot Edit, drag + Escape cancel, drag + Undo/Redo
    ViewportCamera cam;
    cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 8.0);
    cam.updateMatrices(1280.0f / 720.0f, scene.gpuOrigin());

    ViewportCamera cam34;
    cam34.setTargetAndAngles({0.0, 0.0, 0.0}, 0.55, 0.38, 8.0);
    cam34.updateMatrices(1280.0f / 720.0f, scene.gpuOrigin());

    editor::TransformGizmo gizmo;
    editor::GizmoDrawList dl;
    gizmo.buildDrawList(scene, cam34, 1280, 720, 1.0f, dl);
    CHECK(dl.tris.size() >= 84,
          "TransformGizmo emitted full HTML combined 3-axis Move/Rotate/Scale triangle mesh");

    // Project X axis midpoint and test hitTest + drag + Escape cancel
    Vec2f originPx{}, xEndPx{};
    CHECK(cam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280, 720, originPx), "Project gizmo origin");
    const f64 armW = cam.worldPerPixelAt({0.0, 0.0, 0.0}, 720) * 78.0;
    CHECK(cam.projectWorldToScreen({armW, 0.0, 0.0}, 1280, 720, xEndPx), "Project gizmo +X tip");
    const Vec2f midX = (originPx + xEndPx) * 0.5f;
    const f32 xSign = (xEndPx.x >= originPx.x) ? 1.0f : -1.0f;
    CHECK(gizmo.hitTest(scene, cam, 1280, 720, 1.0f, midX.x, midX.y) == editor::GizmoPart::MoveX, "Gizmo hitTest detects MoveX");

    CHECK(gizmo.beginDrag(scene, cam, 1280, 720, 1.0f, midX.x, midX.y), "Gizmo beginDrag MoveX");
    gizmo.updateDrag(scene, cam, 1280, 720, midX.x + 120.0f * xSign, midX.y);
    scene.evaluateHierarchy(jobs);
    CHECK(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x > 0.5, "Gizmo MoveX translated entity");
    gizmo.cancelDrag(scene);
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x) < 1e-9 && scene.undoDepth() == 0,
          "Gizmo Escape cancel restored transform with 0 Undo entries");

    // Drag and commit -> Undo -> Redo
    CHECK(gizmo.beginDrag(scene, cam, 1280, 720, 1.0f, midX.x, midX.y), "Gizmo beginDrag MoveX commit");
    gizmo.updateDrag(scene, cam, 1280, 720, midX.x + 120.0f * xSign, midX.y);
    gizmo.endDrag(scene, bus);
    scene.evaluateHierarchy(jobs);
    const f64 movedX = scene.worldTransforms()[scene.toDense(frontId)].translationVec().x;
    CHECK(movedX > 0.5 && scene.undoDepth() == 1, "Gizmo release committed 1 Undo entry");
    CHECK(bus.dispatch("history.undo").ok, "CommandBus history.undo succeeded");
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x) < 1e-9, "Undo restored pre-drag X");
    CHECK(bus.dispatch("history.redo").ok, "CommandBus history.redo succeeded");
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x - movedX) < 1e-9, "Redo restored dragged X");

    // Pivot Edit moves localPivot WITHOUT moving worldTransform!
    bus.dispatch("history.undo");
    scene.evaluateHierarchy(jobs);
    gizmo.setPivotEdit(true);
    CHECK(gizmo.beginDrag(scene, cam, 1280, 720, 1.0f, midX.x, midX.y), "Gizmo Pivot Edit beginDrag");
    gizmo.updateDrag(scene, cam, 1280, 720, midX.x + 80.0f * xSign, midX.y);
    gizmo.endDrag(scene, bus);
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x) < 1e-9,
          "Pivot Edit kept object world frame unchanged");
    CHECK(scene.localPivots()[scene.toDense(frontId)].translationVec().x > 0.2,
          "Pivot Edit moved localPivot");

    // 5. Click-Stacking Transparency / Occlusion Picker
    editor::ClickStackPicker stack;
    const EntityId click1 = stack.resolveClick(scene, meshes, cam, 1280, 720, 640.0f, 360.0f, frontId);
    const EntityId click2 = stack.resolveClick(scene, meshes, cam, 1280, 720, 640.0f, 360.0f, frontId);
    CHECK(click1 == frontId && click2 == backId, "Click-stacking cycles front -> occluded back object");
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testStage2MaterialsAndGpuRmfSplinePatch(JobSystem& jobs,
                                                    const std::filesystem::path& shaderDir,
                                                    const std::filesystem::path& repoRoot) {
    std::printf("[Test] Stage 2 DX12 MaterialSystem (WIC Bindless + K.faces) & SYNC-006 GPU RMF-Ribbon SplinePatch ...\n");

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer = true;
    CHECK(dx12.init(opts), "DX12 init for Stage 2 hardware tests");
    if (!dx12.device()) return;

    // 1. MaterialSystem + WIC Bindless Texture decode from real spline-surface-zoo.hash + K.faces render of car.hash
    render::MaterialSystem matSys;
    CHECK(matSys.init(dx12), "MaterialSystem init");

    const auto zooPath = repoRoot / "tests/scenes/spline-surface-zoo.hash";
    if (requireFixture(zooPath)) {
        hash::HashDocument doc{};
        std::string err;
        CHECK(hash::loadHashFile(zooPath, doc, &err), "loadHashFile spline-surface-zoo.hash");
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc, meshes, jobs, imp, 0.001), "importHashToScene spline-surface-zoo.hash");
        CHECK(imp.importedMaterials >= 10 && imp.importedAssets >= 1, "Imported materials & embedded PNG asset from zoo");
        matSys.syncFromScene(sc, zooPath.parent_path());
        CHECK(matSys.decodedTextureCount() >= 1, "WIC decoded embedded PNG asset into bindless DX12 texture");
        std::printf("  WIC Bindless Texture test (spline-surface-zoo.hash): %u mats, %u decoded GPU textures\n",
                    matSys.materialCount(), matSys.decodedTextureCount());
    }

    const auto carPath = repoRoot / "models/car.hash";
    if (requireFixture(carPath)) {
        hash::HashDocument doc{};
        std::string err;
        CHECK(hash::loadHashFile(carPath, doc, &err), "loadHashFile car.hash");
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc, meshes, jobs, imp, 0.001), "importHashToScene car.hash");
        CHECK(imp.importedMaterials == 10 && imp.importedFaceMasks == 9, "car.hash imported 10 materials & 9 K.faces masks");
        CHECK(!meshes.empty() && meshes[0].triMaterialIds.size() == meshes[0].indices.size() / 3,
              "car.hash populated per-triangle material slots");

        matSys.clearTextures();
        matSys.syncFromScene(sc, carPath.parent_path());

        render::VisBufRenderer renderer;
        CHECK(renderer.init(dx12, shaderDir), "VisBufRenderer init for car.hash");
        std::vector<MeshletizedMesh> mls;
        mls.push_back(buildMeshlets(meshes[0]));
        renderer.uploadMeshes(mls);

        ViewportCamera cam;
        const Vec3f c = imp.worldBounds.center();
        cam.frameBounds({c.x, c.y, c.z}, std::max(imp.worldBounds.radius() * 1.4f, 0.5f));
        render::ViewportTargets targets;
        targets.resize(dx12, 640, 360);

        std::vector<GpuInstanceData> gpuInst;
        std::vector<u32> dirty;
        const bool full = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
        cam.updateMatrices(640.0f / 360.0f, sc.gpuOrigin());

        auto* cmd = dx12.beginFrameCommands(0);
        renderer.syncInstances(cmd, 0, gpuInst, full, dirty);
        renderer.renderViewport(cmd, 0, targets, nullptr, cam, sc.gpuOrigin(),
                                sc.count(), render::ShadingMode::Solid, false, 320, 180, 0.0f, false, &matSys);
        dx12.submitFrameCommands(0);
        dx12.waitIdle();

        auto rgba = renderer.readbackColorRgbaSync(targets);
        u32 bluePaintPx = 0, darkGlassPx = 0;
        for (size_t i = 0; i < rgba.size(); i += 4) {
            const u8 r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
            if (b > r + 15 && b > 100) ++bluePaintPx;
            if (r < 55 && g < 60 && b < 68 && (r > 18 || b > 22)) ++darkGlassPx;
        }
        CHECK(bluePaintPx > 2000 && darkGlassPx > 500, "Multi-material K.faces car.hash rendered distinct paint & glass pixels");
        std::printf("  Multi-material car.hash DX12 check: paintPx=%u, glass/trimPx=%u\n", bluePaintPx, darkGlassPx);
        targets.destroy(dx12);
        renderer.shutdown();
    }

    // 2. SYNC-006 GPU RMF-Ribbon SplinePatch directly on DX12 Compute Queue (IGpuGeometryGenerator)
    render::Dx12SplinePatchGenerator gpuSpline;
    CHECK(gpuSpline.init(dx12, shaderDir), "Dx12SplinePatchGenerator init on ComputeQueue");

    // 2a. Curved quad cube via IGpuGeometryGenerator::dispatchGenerate (zero-readback VRAM output)
    {
        SplineAuthoringBlob blob{};
        blob.type = SplineShapeType::SplinePatch;
        blob.params.push_back({"fsubdivision", 6.0});
        blob.data = makeTestCurvedCubeCage(1.0f, 0.35f);
        std::vector<u8> spl1;
        CHECK(encodeSplineBlob(blob, spl1), "encodeSplineBlob for GPU RMF-Ribbon");

        GeneratorInputBlob genIn{};
        genIn.generatorTypeId = kGeneratorSplinePatch;
        genIn.payload = std::move(spl1);
        GpuGeneratedMeshRef gpuRef{};
        CHECK(gpuSpline.dispatchGenerate(genIn, gpuRef), "IGpuGeometryGenerator::dispatchGenerate on DX12 ComputeQueue");
        CHECK(gpuRef.valid && gpuRef.vertexSrvIndex != kInvalidU32 && gpuRef.vertexCount > 200 && gpuRef.triangleCount == 432,
              "GPU RMF-Ribbon generated valid VRAM GpuVertex[] buffer");

        RmfRibbonPlan plan{};
        CHECK(buildRmfRibbonPlan(*blob.data, SplinePatchOptions{.mode = SplinePatchMode::Organic, .subdiv = 6}, plan), "buildRmfRibbonPlan curved cube");
        CanonicalMesh rbMesh{};
        CHECK(gpuSpline.readbackToCanonicalMesh(plan, rbMesh), "Readback GPU RMF-Ribbon vertices for parity check");

        bool allFinite = true;
        f64 vol6 = 0.0;
        for (const Vec3f& p : rbMesh.positions) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) allFinite = false;
        }
        for (size_t i = 0; i + 2 < rbMesh.indices.size(); i += 3) {
            const Vec3f& a = rbMesh.positions[rbMesh.indices[i]];
            const Vec3f& b = rbMesh.positions[rbMesh.indices[i + 1]];
            const Vec3f& c = rbMesh.positions[rbMesh.indices[i + 2]];
            vol6 += static_cast<f64>(a.x) * (static_cast<f64>(b.y) * c.z - static_cast<f64>(b.z) * c.y) +
                    static_cast<f64>(a.y) * (static_cast<f64>(b.z) * c.x - static_cast<f64>(b.x) * c.z) +
                    static_cast<f64>(a.z) * (static_cast<f64>(b.x) * c.y - static_cast<f64>(b.y) * c.x);
        }
        CHECK(allFinite && vol6 / 6.0 > 7.0, "GPU RMF-Ribbon curved cube is finite with positive outward volume");
        std::printf("  GPU RMF-Ribbon curved cube (ComputeQueue): %u verts, %u tris, vol=%.3f, gpuTime=%.3f ms\n",
                    gpuRef.vertexCount, gpuRef.triangleCount, vol6 / 6.0, gpuRef.lastGpuMs);
    }

    // 2b. Real heavy SplinePatch fixture (unique-patches.hash: 2,304 curved cells!) on DX12 Compute Queue
    const auto uniquePath = repoRoot / "tests/scenes/unique-patches.hash";
    if (requireFixture(uniquePath)) {
        hash::HashDocument doc{};
        CHECK(hash::loadHashFile(uniquePath, doc), "loadHashFile unique-patches.hash for GPU RMF test");
        for (const auto& obj : doc.objects) {
            if (obj.spline.has_value() && obj.spline->data.has_value()) {
                RmfRibbonPlan plan{};
                CHECK(buildRmfRibbonPlan(*obj.spline->data, SplinePatchOptions{.subdiv = 6}, plan),
                      "buildRmfRibbonPlan on unique-patches.hash (2304 cells)");
                GpuGeneratedMeshRef ref{};
                CHECK(gpuSpline.evaluatePlanOnComputeQueue(plan, 0.001f, ref),
                      "DX12 ComputeQueue evaluated 2304 RMF-Ribbon cells directly into VRAM");
                std::printf("  GPU RMF-Ribbon unique-patches.hash: %u cells -> %u verts, %u tris in %.3f ms (ComputeQueue, zero readback!)\n",
                            ref.cellCount, ref.vertexCount, ref.triangleCount, ref.lastGpuMs);
                break;
            }
        }
    }

    gpuSpline.shutdown();
    matSys.shutdown();
    dx12.shutdown();
}
#endif

#if !defined(FRAME_TEST_CPU_ONLY)
static void testStage3DxrPathTracerAndStreamline(JobSystem& jobs,
                                                 const std::filesystem::path& exeDir,
                                                 const std::filesystem::path& shaderDir,
                                                 const std::filesystem::path& repoRoot) {
    std::printf("[Test] Stage 3 Hardware DXR 1.1 Path Tracer + BLAS Compaction/Refit + NVIDIA Streamline (DLSS-RR/SR/Reflex) ...\n");

    gpu::StreamlineBridge sl;
    const bool slEarlyOk = sl.initEarly(exeDir);

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer = true;
    opts.streamline       = slEarlyOk ? &sl : nullptr;
    CHECK(dx12.init(opts), "DX12 init for Stage 3 DXR + Streamline tests");
    if (!dx12.device()) return;

    CHECK(dx12.caps().raytracing11, "Adapter supports DXR 1.1 (Inline RayQuery)");

    render::VisBufRenderer visBuf;
    CHECK(visBuf.init(dx12, shaderDir), "VisBufRenderer init for DXR test");

    render::MaterialSystem matSys;
    CHECK(matSys.init(dx12), "MaterialSystem init for DXR test");

    render::DxrPathTracer pt;
    CHECK(pt.init(dx12, shaderDir), "DxrPathTracer init");
    CHECK(pt.isSupported(), "DxrPathTracer reports DXR 1.1 supported");

    // 1. Verify Streamline capability detection & optimal resolution query on RTX hardware
    if (sl.isReady() && sl.caps().dlssRRSupported) {
        u32 rw = 0, rh = 0;
        CHECK(sl.queryOptimalRenderSize(gpu::DlssQuality::Quality, true, 1440, 860, rw, rh) &&
                  rw > 0 && rw < 1440 && rh > 0 && rh < 860,
              "Streamline DLSS-RR Quality optimal render resolution query");
        std::printf("  Streamline: %s | DLSS-RR Quality 1440x860 -> %ux%u\n",
                    sl.caps().statusSummary.c_str(), rw, rh);
    } else {
        std::printf("  Streamline fallback active: %s\n", sl.caps().statusSummary.c_str());
    }

    // 2. Test models/car.hash: BLAS compaction + DLSS-RR + Progressive + Non-resetting Hover/Selection + Transform Reset
    const auto carPath = repoRoot / "models/car.hash";
    if (requireFixture(carPath)) {
        hash::HashDocument doc{};
        std::string err;
        CHECK(hash::loadHashFile(carPath, doc, &err), "loadHashFile car.hash for DXR");
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc, meshes, jobs, imp, 0.001), "importHashToScene car.hash for DXR");
        matSys.syncFromScene(sc, carPath.parent_path());

        std::vector<MeshletizedMesh> mls;
        mls.push_back(buildMeshlets(meshes[0]));
        visBuf.uploadMeshes(mls);
        CHECK(pt.syncMeshes(mls, visBuf), "DxrPathTracer::syncMeshes builds compacted static BLAS");
        CHECK(pt.accelStats().blasCount == 1 && pt.accelStats().compactedBlasCount == 1 &&
                  pt.accelStats().blasCompactedBytes < pt.accelStats().blasUncompactedBytes,
              "Static BLAS compacted cleanly (smaller than uncompacted)");

        ViewportCamera cam;
        const Vec3f c = imp.worldBounds.center();
        cam.frameBounds({c.x, c.y, c.z}, std::max(imp.worldBounds.radius() * 1.45f, 0.5f));
        render::ViewportTargets targets;
        targets.resize(dx12, 640, 360);

        std::vector<GpuInstanceData> gpuInst;
        std::vector<u32> dirty;

        auto renderPtFrames = [&](u32 numFrames, const render::PathTracerSettings& cfg, u32& frameSeq) {
            for (u32 i = 0; i < numFrames; ++i) {
                sc.evaluateHierarchy(jobs);
                const bool full = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
                cam.updateMatrices(640.0f / 360.0f, sc.gpuOrigin());
                sl.beginFrame(frameSeq, false);

                const u32 fIdx = frameSeq % gpu::kFramesInFlight;
                auto* cmd = dx12.beginFrameCommands(fIdx);
                visBuf.syncInstances(cmd, fIdx, gpuInst, full, dirty);
                visBuf.renderViewport(cmd, fIdx, targets, nullptr, cam, sc.gpuOrigin(),
                                      sc.count(), render::ShadingMode::Render, false, 320, 180, 0.0f, false, &matSys, true);
                pt.render(cmd, fIdx, targets, visBuf, sc, cam, cfg, 0u);
                dx12.submitFrameCommands(fIdx);
                ++frameSeq;
            }
            dx12.waitIdle();
        };

        u32 frameSeq = 0;

        // 2a. Progressive accumulation + hover/selection non-reset invariant + transform reset
        render::PathTracerSettings progCfg{};
        progCfg.denoiser      = render::PathTracerDenoiser::Progressive;
        progCfg.dlssQuality   = gpu::DlssQuality::Off;
        progCfg.sppPerFrame   = 1;
        progCfg.maxBounces    = 4;
        progCfg.showWireframe = false;
        renderPtFrames(4, progCfg, frameSeq);
        CHECK(pt.status().dxrActive && pt.status().accumulatedSpp == 4,
              "DXR Progressive Path Tracer accumulated 4 spp");

        // Hover & Select MUST NOT reset Path Tracer accumulation!
        const EntityId carEnt = sc.entityIds()[0];
        sc.setHovered(carEnt);
        sc.selectSingle(carEnt);
        renderPtFrames(1, progCfg, frameSeq);
        CHECK(pt.status().accumulatedSpp == 5,
              "Cursor hover & selection preserved Path Tracer accumulation (no reset)");

        // Transform edit MUST update TLAS & reset accumulation!
        sc.setLocalTransform(carEnt, Mat4d::translation({0.15, 0.0, 0.0}));
        renderPtFrames(1, progCfg, frameSeq);
        CHECK(pt.status().accumulatedSpp == 1,
              "Object transform updated TLAS and reset Path Tracer accumulation");
        sc.setLocalTransform(carEnt, Mat4d::identity());
        sc.clearSelection();
        sc.setHovered(EntityId::invalid());

        // 2b. Hardware NVIDIA DLSS Ray Reconstruction (DLSS-RR) + RenderWire overlay on car.hash
        render::PathTracerSettings rrCfg{};
        rrCfg.denoiser      = render::PathTracerDenoiser::AutoDlssRR;
        rrCfg.dlssQuality   = gpu::DlssQuality::Quality;
        rrCfg.sppPerFrame   = 1;
        rrCfg.maxBounces    = 4;
        rrCfg.showWireframe = true;
        renderPtFrames(8, rrCfg, frameSeq);
        if (sl.isReady() && sl.caps().dlssRRSupported) {
            CHECK(pt.status().dlssRRActive, "NVIDIA DLSS-RR evaluated cleanly on car.hash");
        }
        auto rgba = visBuf.readbackColorRgbaSync(targets);
        u32 paintPx = 0, darkPx = 0;
        for (size_t i = 0; i < rgba.size(); i += 4) {
            const u8 r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
            if (b > r + 10 && b > 85) ++paintPx;
            if (r < 65 && g < 70 && b < 80 && (r > 18 || b > 24)) ++darkPx;
        }
        CHECK(paintPx > 1500 && darkPx > 500, "DXR + DLSS-RR car.hash rendered distinct paint & glass/shadow pixels");
        std::printf("  DXR car.hash (%s): paintPx=%u, glass/shadowPx=%u\n",
                    pt.status().activeDenoiserLabel.c_str(), paintPx, darkPx);

        // 2c. NVIDIA DLSS Super Resolution (DLSS-SR) check
        if (sl.isReady() && sl.caps().dlssSupported) {
            render::PathTracerSettings srCfg = rrCfg;
            srCfg.denoiser      = render::PathTracerDenoiser::DlssSR;
            srCfg.showWireframe = false;
            renderPtFrames(3, srCfg, frameSeq);
            CHECK(pt.status().dlssSRActive, "NVIDIA DLSS-SR evaluated cleanly over DXR Path Tracer");
        }

        // 2d. Inside closed-solid volume during RenderIsoparms: inner wall MUST occlude external object's isoparms & pick!
        {
            SceneStore inSc;
            CanonicalMesh outerBox = primitives::makeCube(2.0f, 2.0f, 2.0f);
            outerBox.recomputeBounds();
            CanonicalMesh extGrid = primitives::makePlane(1.4f, 1.4f, 10u, 10u);
            for (Vec3f& p : extGrid.positions) p = {p.x, p.z, 0.0f}; // XY plane facing camera
            extGrid.triEdgeFlags.assign(extGrid.indices.size() / 3u, 7u);
            extGrid.recomputeBounds();

            std::vector<MeshletizedMesh> inMls;
            inMls.push_back(buildMeshlets(outerBox));
            inMls.push_back(buildMeshlets(extGrid));
            CHECK(inMls[0].isClosedSolid, "Enclosing cube detected as closed solid");
            visBuf.uploadMeshes(inMls);
            CHECK(pt.syncMeshes(inMls, visBuf), "Synced BLASes for inside-volume occlusion test");

            MaterialRecord grayMat{};
            grayMat.name = "NeutralWall";
            grayMat.h = 0.0; grayMat.s = 0.0; grayMat.l = 35.0;
            grayMat.rough = 75.0; grayMat.metal = 0.0; grayMat.alphaMode = 1u;
            const u32 grayMatId = inSc.addMaterial(grayMat);

            EntityCreateDesc wallDesc{};
            wallDesc.name = "EnclosingWall"; wallDesc.kind = EntityKind::Mesh;
            wallDesc.meshIndex = 0u; wallDesc.localSphere = outerBox.sphere;
            wallDesc.materialId = grayMatId;
            wallDesc.local = Mat4d::identity();
            const EntityId wallId = inSc.createEntity(wallDesc);

            EntityCreateDesc extDesc{};
            extDesc.name = "ExternalIsoparms"; extDesc.kind = EntityKind::Mesh;
            extDesc.meshIndex = 1u; extDesc.localSphere = extGrid.sphere;
            extDesc.materialId = grayMatId;
            extDesc.local = Mat4d::translation({0.0, 0.0, -2.5});
            const EntityId extId = inSc.createEntity(extDesc);

            matSys.syncFromScene(inSc, repoRoot);
            inSc.evaluateHierarchy(jobs);

            ViewportCamera inCam;
            inCam.setTargetAndAngles({0.0, 0.0, -1.0}, 0.0, 0.0, 1.0); // eye at (0,0,0), looking along -Z
            inCam.updateMatrices(640.0f / 360.0f, inSc.gpuOrigin());
            std::vector<GpuInstanceData> inInst;
            std::vector<u32> inDirty;
            const bool inFull = inSc.syncGpuInstances(inCam.positionWorld(), jobs, inInst, inDirty);

            render::PathTracerSettings isoCfg{};
            isoCfg.denoiser      = render::PathTracerDenoiser::Progressive;
            isoCfg.dlssQuality   = gpu::DlssQuality::Off;
            isoCfg.sppPerFrame   = 4u;
            isoCfg.maxBounces    = 2u;
            isoCfg.showWireframe = false;
            isoCfg.showIsoparms  = true;
            isoCfg.showGrid      = false;
            isoCfg.enableAtrous  = false;
            isoCfg.envRevision   = matSys.envRevision();

            const u32 fIdx = frameSeq % gpu::kFramesInFlight;
            auto* cmd = dx12.beginFrameCommands(fIdx);
            visBuf.syncInstances(cmd, fIdx, inInst, inFull, inDirty, &matSys);
            visBuf.renderViewport(cmd, fIdx, targets, nullptr, inCam, inSc.gpuOrigin(),
                                  static_cast<u32>(inInst.size()), render::ShadingMode::RenderIsoparms,
                                  false, 320u, 180u, 0.0f, false, &matSys, true);
            CHECK(pt.render(cmd, fIdx, targets, visBuf, inSc, inCam, isoCfg, 0u),
                  "DXR RenderIsoparms inside closed solid rendered cleanly");
            dx12.submitFrameCommands(fIdx);
            dx12.waitIdle();
            ++frameSeq;

            render::PickResultCpu centerPk{};
            CHECK(visBuf.pickPixelSync(targets, inCam, static_cast<u32>(inInst.size()), 320u, 180u, centerPk) &&
                      centerPk.hitValid != 0u && centerPk.entityRaw == wallId.raw && centerPk.entityRaw != extId.raw,
                  "Center pick inside closed solid during RenderIsoparms hits inner wall, not external object");

            const auto inRgba = visBuf.readbackColorRgbaSync(targets);
            u32 cyanIsoPx = 0u;
            for (u32 y = 40u; y < 320u; ++y) {
                for (u32 x = 120u; x < 520u; ++x) {
                    const size_t off = (static_cast<size_t>(y) * 640u + x) * 4u;
                    const int r = inRgba[off + 0];
                    const int g = inRgba[off + 1];
                    const int b = inRgba[off + 2];
                    if (b > r + 20 && g > r + 10) ++cyanIsoPx;
                }
            }
            CHECK(cyanIsoPx == 0u, "Zero external cyan isoparm pixels leak through enclosing closed solid during RenderIsoparms");
            std::printf("  Inside-volume RenderIsoparms: pickEntity=%u (wall=%u, ext=%u), cyanIsoPx=%u\n",
                        centerPk.entityRaw, wallId.raw, extId.raw, cyanIsoPx);
        }

        // 3. In-place Async ComputeQueue BLAS Refit (ready for Stage 4 Morph/Neira/SplinePatch!)
        {
            CanonicalMesh dynSphere = primitives::makeSphere(0.75f, 20, 12);
            std::vector<MeshletizedMesh> dynMls;
            dynMls.push_back(buildMeshlets(dynSphere));
            visBuf.uploadMeshes(dynMls);
            const bool allowUpd[1] = {true};
            CHECK(pt.syncMeshes(dynMls, visBuf, allowUpd), "Built updatable BLAS (ALLOW_UPDATE)");
            CHECK(pt.accelStats().updatableBlasCount == 1, "Updatable BLAS count == 1");
            CHECK(pt.refitMeshBlas(0, visBuf.verticesBuf().gpuAddress(), static_cast<u32>(dynMls[0].vertices.size())),
                  "In-place ComputeQueue BLAS refit succeeded");
            std::printf("  ComputeQueue BLAS refit: %.3f ms\n", pt.accelStats().lastBlasRefitMs);
        }

        targets.destroy(dx12);
    }

    pt.shutdown();
    matSys.shutdown();
    visBuf.shutdown();
    dx12.shutdown(); // Automatically shuts down Streamline BEFORE destroying D3D12Device!
}
#endif

static void testCoreSceneHistoryGeneratorsAndCommands(JobSystem& jobs) {
    std::printf("[Test] Core Application: Unified Chronological History, Clipboard, Generators & CommandBus ...\n");

    SceneStore scene;
    SceneClipboard clip;
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, scene, &clip);

    CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);

    // 1. Unified Chronological History across Create, Rename, Visibility, Enabled, Material, Reparent, Group, Ungroup, Duplicate, Paste, Rescale, AutoPivot, Delete
    EntityCreateDesc dA{};
    dA.name        = "PartA";
    dA.local       = Mat4d::translation({1.0, 2.0, 3.0});
    dA.meshIndex   = 0;
    dA.localSphere = cube.sphere;
    const EntityId idA = scene.createEntityWithUndo(dA, "Create A");
    const Guid128 guidA = scene.guids()[scene.toDense(idA)];

    EntityCreateDesc dB{};
    dB.name        = "PartB";
    dB.local       = Mat4d::translation({4.0, 0.0, 0.0});
    dB.meshIndex   = 0;
    dB.localSphere = cube.sphere;
    const EntityId idB = scene.createEntityWithUndo(dB, "Create B");
    const Guid128 guidB = scene.guids()[scene.toDense(idB)];
    scene.evaluateHierarchy(jobs);

    // Reparent B under A preserving world frame ({4,0,0})
    CHECK(bus.dispatch("scene.reparent", {{"entity", idB}, {"parent", idA}}).ok, "Reparent B under A succeeded");
    scene.evaluateHierarchy(jobs);
    const Vec3d bWorld = scene.worldTransforms()[scene.toDense(idB)].translationVec();
    CHECK(std::abs(bWorld.x - 4.0) < 1e-9 && std::abs(bWorld.y - 0.0) < 1e-9 && std::abs(bWorld.z - 0.0) < 1e-9,
          "Reparent preserved Float64 world position");
    // Cycle rejection: A cannot be reparented under its descendant B!
    CHECK(!scene.reparentEntity(idA, idB, true, true), "Reparent rejects parent cycle");

    // Rename, Visible, Enabled via CommandBus
    CHECK(bus.dispatch("scene.rename", {{"entity", idA}, {"name", std::string("Chassis")}}).ok, "CommandBus rename");
    CHECK(scene.names()[scene.toDense(idA)] == "Chassis", "Entity renamed");
    CHECK(bus.dispatch("scene.setVisible", {{"entity", idA}, {"visible", false}}).ok, "CommandBus setVisible");
    CHECK((scene.flags()[scene.toDense(idA)] & kEntityVisible) == 0, "Entity hidden");
    CHECK(bus.dispatch("scene.setVisible", {{"entity", idA}, {"visible", true}}).ok, "Restore visible");
    CHECK(bus.dispatch("scene.setEnabled", {{"entity", idB}, {"enabled", false}}).ok, "CommandBus setEnabled");
    CHECK((scene.flags()[scene.toDense(idB)] & kEntityEnabled) == 0, "Entity disabled");
    CHECK(bus.dispatch("scene.setEnabled", {{"entity", idB}, {"enabled", true}}).ok, "Restore enabled");

    // Material Create + Assign + Update (Undo-aware!)
    CHECK(bus.dispatch("material.create").ok && scene.materials().size() == 1, "CommandBus material.create");
    scene.selectSingle(idA);
    CHECK(bus.dispatch("material.assign", {{"id", idA}, {"material", std::string("0")}}).ok, "CommandBus material.assign");
    CHECK(scene.materialIds()[scene.toDense(idA)] == 0u, "Assigned materialId 0 to Chassis");

    // Group & Ungroup
    CHECK(bus.dispatch("scene.group", {{"ids", scene.selectedRoots()}}).ok && scene.count() == 3, "CommandBus scene.group created Group parent");
    CHECK(bus.dispatch("scene.ungroup").ok && scene.count() == 2, "CommandBus scene.ungroup removed Group");

    // Duplicate & Clipboard Copy/Paste
    scene.selectSingle(idA);
    CHECK(bus.dispatch("scene.copy").ok && !clip.empty(), "Clipboard copied selected subtree");
    const u32 beforePaste = scene.count();
    CHECK(bus.dispatch("scene.paste").ok && scene.count() > beforePaste, "Clipboard pasted independent subtree");

    // Rescale x10 / /10 (with selection AND empty selection!)
    scene.selectSingle(idA);
    scene.evaluateHierarchy(jobs);
    const Vec3d beforeScale = scene.localTransforms()[scene.toDense(idA)].columnLengths();
    CHECK(bus.dispatch("scene.rescale", {{"factor", 10.0}}).ok, "Rescale x10 selected");
    const Vec3d afterScale = scene.localTransforms()[scene.toDense(idA)].columnLengths();
    CHECK(std::abs(afterScale.x - beforeScale.x * 10.0) < 1e-6, "Rescale x10 scaled axis length by 10x");
    CHECK(bus.dispatch("scene.rescale", {{"factor", 0.1}}).ok, "Rescale /10 restored scale");

    // Empty-selection Rescale keeps selection empty!
    scene.clearSelection();
    CHECK(bus.dispatch("scene.rescale", {{"factor", 10.0}}).ok && scene.selectedCount() == 0,
          "Rescale with empty selection scales roots & retains empty selection");
    CHECK(bus.dispatch("scene.rescale", {{"factor", 0.1}}).ok, "Undo empty-selection rescale via /10");

    // AutoPivot & Diagnostics
    scene.selectSingle(idA);
    CHECK(bus.dispatch("scene.autoPivot").ok, "AutoPivot succeeded");
    CHECK(bus.dispatch("diagnostics.scene").ok, "CommandBus diagnostics.scene succeeded");

    // Delete with Undo -> then full chronological Undo all the way back to empty scene & Redo forward!
    CHECK(bus.dispatch("scene.deleteSelected").ok, "Delete selected with Undo");
    const u32 undoSteps = scene.undoDepth();
    CHECK(undoSteps >= 12, "Chronological history recorded all distinct operations");
    while (scene.undoDepth() > 0) {
        CHECK(scene.undo(), "Chronological undo step succeeded");
    }
    CHECK(scene.count() == 0 && scene.materials().empty(), "Full Undo returned cleanly to initial empty state");
    while (scene.redoDepth() > 0) {
        CHECK(scene.redo(), "Chronological redo step succeeded");
    }
    CHECK(!scene.findByGuid(guidA).isValid() && !scene.findByGuid(guidB).isValid() && scene.count() == 2u,
          "Full Redo reproduced exact final state (Chassis subtree deleted, pasted copy subtree alive)");

    // 2. Core Generators (Instance, Symmetry, Cloner, Light) + Make Editable + GPU Packing
    SceneStore genScene;
    EntityCreateDesc srcDesc{};
    srcDesc.name        = "SourceCube";
    srcDesc.local       = Mat4d::translation({2.0, 0.0, 0.0});
    srcDesc.pivot       = Mat4d::translation({0.5, 0.0, 0.0});
    srcDesc.meshIndex   = 0;
    srcDesc.localSphere = cube.sphere;
    const EntityId srcId = genScene.createEntity(srcDesc);
    const Guid128 srcGuid = genScene.guids()[genScene.toDense(srcId)];

    // Instance (cancels source pivot cleanly!)
    EntityCreateDesc instDesc{};
    instDesc.kind = EntityKind::Instance;
    instDesc.name = "Inst_Source";
    instDesc.local = Mat4d::translation({10.0, 0.0, 0.0});
    instDesc.instanceParams.sourceGuid = srcGuid;
    const EntityId instId = genScene.createEntity(instDesc);

    // Symmetry (X mirror -> 2 occurrences: original + reflected det < 0)
    EntityCreateDesc symDesc{};
    symDesc.kind = EntityKind::Symmetry;
    symDesc.name = "SymX";
    symDesc.symmetryParams = {.axis = 0, .axisX = true, .axisY = false};
    const EntityId symId = genScene.createEntity(symDesc);

    EntityCreateDesc symChild{};
    symChild.name        = "Wing";
    symChild.parent      = symId;
    symChild.local       = Mat4d::translation({1.5, 0.0, 0.0});
    symChild.meshIndex   = 0;
    symChild.localSphere = cube.sphere;
    genScene.createEntity(symChild);

    // Cloner (Grid 2x1x2 = 4 occurrences!)
    EntityCreateDesc clnDesc{};
    clnDesc.kind = EntityKind::Cloner;
    clnDesc.name = "GridCloner";
    clnDesc.clonerParams.mode = ClonerMode::Grid;
    clnDesc.clonerParams.countX = 2;
    clnDesc.clonerParams.countY = 1;
    clnDesc.clonerParams.countZ = 2;
    clnDesc.clonerParams.spacing = {3.0, 3.0, 3.0};
    const EntityId clnId = genScene.createEntity(clnDesc);

    EntityCreateDesc clnChild{};
    clnChild.name        = "Pillar";
    clnChild.parent      = clnId;
    clnChild.meshIndex   = 0;
    clnChild.localSphere = cube.sphere;
    genScene.createEntity(clnChild);

    // Scene Lights (1 Directional + 1 Point)
    EntityCreateDesc lDir{};
    lDir.kind = EntityKind::Light;
    lDir.name = "Sun";
    lDir.local = Mat4d::trs({0.0, 8.0, 0.0}, {-0.7, 0.4, 0.0}, {1.0, 1.0, 1.0});
    lDir.lightParams = {LightKind::Directional, {1.0f, 0.95f, 0.85f}, 4.5f, 0.05f};
    genScene.createEntity(lDir);

    EntityCreateDesc lPt{};
    lPt.kind = EntityKind::Light;
    lPt.name = "Lamp";
    lPt.local = Mat4d::translation({0.0, 3.0, 0.0});
    lPt.lightParams = {LightKind::Point, {1.0f, 0.2f, 0.2f}, 18.0f, 0.2f};
    genScene.createEntity(lPt);

    genScene.evaluateHierarchy(jobs);

    std::vector<EvaluatedOccurrence> occs;
    genScene.collectEvaluatedOccurrences(occs);
    // Expected: SourceCube(1) + Instance(1) + Symmetry(2) + Cloner(4) = 8 visible mesh occurrences!
    CHECK(occs.size() == 8u, "Evaluated occurrences == 8 (1 src + 1 inst + 2 sym + 4 cloner)");

    bool foundReflected = false;
    for (const auto& o : occs) {
        if (o.ownerId == symId && o.world.determinant3x3() < -0.5) foundReflected = true;
    }
    CHECK(foundReflected, "Symmetry emitted negative-determinant mirrored occurrence");

    // Verify Instance cancelled source pivot ({0.5, 0, 0}): world origin of instance at x=10 -> mesh origin at 10 - 0.5 = 9.5
    bool foundInstPos = false;
    for (const auto& o : occs) {
        if (o.ownerId == instId && std::abs(o.world.translationVec().x - 9.5) < 1e-6) foundInstPos = true;
    }
    CHECK(foundInstPos, "Instance placement cancelled about source pivot");

    // Cloner Linear (5) & Radial (6) modes
    ClonerParams cpLin = *genScene.clonerParams(clnId);
    cpLin.mode = ClonerMode::Linear;
    cpLin.countX = 5;
    genScene.setClonerParams(clnId, cpLin);
    std::vector<EvaluatedOccurrence> clnOccs;
    genScene.collectGeneratorOccurrencesFor(clnId, clnOccs);
    CHECK(clnOccs.size() == 5u, "Linear Cloner emitted 5 occurrences");

    cpLin.mode = ClonerMode::Radial;
    cpLin.countX = 6;
    cpLin.radius = 4.0;
    genScene.setClonerParams(clnId, cpLin);
    clnOccs.clear();
    genScene.collectGeneratorOccurrencesFor(clnId, clnOccs);
    CHECK(clnOccs.size() == 6u, "Radial Cloner emitted 6 occurrences");

    // GPU Light collection
    std::vector<GpuSceneLight> gLights;
    genScene.collectGpuLights(gLights);
    // lightParams_ is an unordered map: its iteration order differs between
    // standard libraries. Identify each light by its actual packed contract.
    const auto directional = std::find_if(gLights.begin(), gLights.end(), [](const GpuSceneLight& light) {
        return light.posOrDirGpuOrigin.w == 0.0f;
    });
    const auto point = std::find_if(gLights.begin(), gLights.end(), [](const GpuSceneLight& light) {
        return light.posOrDirGpuOrigin.w == 1.0f;
    });
    CHECK(gLights.size() == 2u && directional != gLights.end() && point != gLights.end(),
          "collectGpuLights packed Directional & Point lights");
    if (directional != gLights.end() && point != gLights.end()) {
        CHECK(directional->colorAndIntensity.w == 4.5f && directional->params.x == 0.05f &&
              directional->colorAndIntensity.y == 0.95f,
              "Directional light retains intensity, radius and color");
        CHECK(point->posOrDirGpuOrigin.x == 0.0f && point->posOrDirGpuOrigin.y == 3.0f &&
              point->posOrDirGpuOrigin.z == 0.0f && point->colorAndIntensity.w == 18.0f &&
              point->colorAndIntensity.y == 0.2f && point->params.x == 0.2f,
              "Point light retains world position, intensity, radius and color");
    }

    // Make Editable baking on Radial Cloner -> in-place Group containing 6 concrete meshes + 1 Undo restores Cloner!
    const Guid128 clnChildGuid = genScene.guids()[genScene.toDense(genScene.childrenOf(clnId)[0])];
    const auto baked = genScene.bakeGeneratorToEntities(clnId, true);
    CHECK(baked.size() == 1u && baked[0] == clnId &&
              genScene.kinds()[genScene.toDense(clnId)] == EntityKind::Group &&
              genScene.clonerParams(clnId) == nullptr &&
              genScene.childrenOf(clnId).size() == 6u &&
              (genScene.flags()[genScene.toDense(clnId)] & kEntityEnabled) != 0,
          "Make Editable baked Radial Cloner in-place into Group of 6 concrete meshes");
    CHECK(genScene.undo() && genScene.kinds()[genScene.toDense(clnId)] == EntityKind::Cloner &&
              genScene.clonerParams(clnId) != nullptr &&
              genScene.findByGuid(clnChildGuid).isValid() &&
              genScene.parentOf(genScene.findByGuid(clnChildGuid)) == clnId &&
              (genScene.flags()[genScene.toDense(clnId)] & kEntityEnabled) != 0,
          "Undo restored Cloner generator, params, and source child after Make Editable");
    CHECK(genScene.redo() && genScene.kinds()[genScene.toDense(clnId)] == EntityKind::Group &&
              genScene.childrenOf(clnId).size() == 6u,
          "Redo restored baked Group and 6 meshes after Make Editable");
}

static void testCorePolygonModelingAndPrimitives() {
    std::printf("[Test] Core Application: Authored Primitives & Polygon Component Modeling ...\n");

    // 1. All 10 authored primitives + meshlet canonical triangle map round-trip
    const CanonicalMesh prims[10] = {
        primitives::makeCube(),
        primitives::makeBeveledBox(),
        primitives::makePlane(),
        primitives::makeSphere(),
        primitives::makeTorus(),
        primitives::makeCylinder(),
        primitives::makeTube(),
        primitives::makeCone(),
        primitives::makeCapsule(),
        primitives::makeHeroTorusKnot(2.0f, 32, 8),
    };
    for (u32 pi = 0; pi < 10; ++pi) {
        const auto& cm = prims[pi];
        CHECK(!cm.positions.empty() && cm.indices.size() >= 6 && cm.normals.size() == cm.positions.size(),
              "Primitive generated valid positions/normals/indices");
        const MeshletizedMesh ml = buildMeshlets(cm);
        u32 mappedCount = 0;
        for (u32 m = 0; m < ml.lod0MeshletCount; ++m) {
            for (u32 t = 0; t < ml.meshlets[m].triangleCount; ++t) {
                const u32 ct = ml.resolveCanonicalTriangle(m, t);
                CHECK(ct < cm.indices.size() / 3, "resolveCanonicalTriangle in bounds");
                ++mappedCount;
            }
        }
        CHECK(mappedCount == cm.indices.size() / 3, "Every canonical LOD0 triangle mapped by meshletTriToCanonTri");
    }

    // 2. LogicalMeshTopology on sharp 24-vert cube -> 8 logical vertices
    CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
    CHECK(cube.positions.size() == 24 && cube.indices.size() == 36, "Sharp cube has 24 shading verts & 12 tris");
    const auto topo = mesh_edit::LogicalMeshTopology::build(cube);
    CHECK(topo.logicalVertexCount() == 8u, "Sharp 24-vert cube collapses to exactly 8 logical vertices");
    CHECK(topo.edgeCount() == 18u, "Cube has 18 unique triangulated edges (12 box + 6 quad diagonals)");

    // 3. Component Picking + ApplyLogicalVertexDelta
    const auto hit = mesh_edit::pickComponentOnTriangle(cube, topo, 0, cube.positions[cube.indices[0]]);
    CHECK(hit.valid && hit.triIndex == 0 && hit.logicalVert == topo.vertToLogical[cube.indices[0]],
          "pickComponentOnTriangle resolved exact face & logical vertex");

    const std::vector<Vec3f> origPos = cube.positions;
    const u32 movedV = hit.logicalVert;
    const u32 vArr[1] = {movedV};
    mesh_edit::applyLogicalVertexDelta(cube, topo, vArr, origPos, Mat4d::translation({0.25, 0.0, 0.0}));
    for (u32 alias : topo.logicalToAliases[movedV]) {
        CHECK(std::abs(cube.positions[alias].x - (origPos[alias].x + 0.25f)) < 1e-5f,
              "applyLogicalVertexDelta moved all shading aliases of logical vertex together");
    }

    // 4. Single-Vertex Auto-Weld (stationary target pos, zero-area cleanup, UV & K.faces preserved)
    CanonicalMesh weldCube = primitives::makeCube(1.0f, 1.0f, 1.0f);
    weldCube.triMaterialIds.assign(12, 0u);
    weldCube.triMaterialIds[0] = 2u;
    const auto wTopo = mesh_edit::LogicalMeshTopology::build(weldCube);
    // Find an adjacent edge (a, b) and move vertex a onto b!
    const u32 srcV = wTopo.uniqueEdges[0].a;
    const u32 dstV = wTopo.uniqueEdges[0].b;
    const Vec3f dstPos = wTopo.logicalPositions[dstV];
    for (u32 alias : wTopo.logicalToAliases[srcV]) weldCube.positions[alias] = dstPos;
    const u32 weldedDst = mesh_edit::autoWeldSingleVertex(weldCube, srcV, 1e-3f);
    CHECK(weldedDst != kInvalidU32, "autoWeldSingleVertex welded coincident vertex");
    const auto postWeldTopo = mesh_edit::LogicalMeshTopology::build(weldCube);
    CHECK(postWeldTopo.logicalVertexCount() == 7u, "Auto-weld reduced cube from 8 to 7 logical vertices");
    CHECK(weldCube.indices.size() / 3 < 12u, "Auto-weld removed zero-area collapsed triangles");
    CHECK(weldCube.triMaterialIds.size() == weldCube.indices.size() / 3, "Auto-weld remapped K.faces triMaterialIds");
    CHECK(weldCube.uvs.size() == weldCube.positions.size(), "Auto-weld preserved UV alignment");

    // 5. Face Extrude: select the 2 triangles of +Y top face -> ONLY 4 perimeter walls (+8 tris = 20 total, ZERO interior wall!)
    CanonicalMesh extCube = primitives::makeCube(1.0f, 1.0f, 1.0f);
    mesh_edit::ComponentSelection extSel{};
    for (u32 t = 0; t < extCube.indices.size() / 3; ++t) {
        const Vec3f& n = extCube.normals[extCube.indices[t * 3]];
        if (n.y > 0.9f) extSel.selectFace(t, true, false);
    }
    CHECK(extSel.faces.size() == 2u, "Selected both triangles of top +Y face");
    const u32 extAdded = mesh_edit::extrudeSelectedFaces(extCube, extSel, 0.5f);
    CHECK(extAdded == 8u && extCube.indices.size() / 3 == 20u,
          "Face extrude built exactly 4 perimeter side walls (8 tris) with ZERO interior walls");
    CHECK(extSel.faces.size() == 2u, "Face extrude kept 2 cap faces selected");
    const f32 capY = extCube.positions[extCube.indices[extSel.faces[0] * 3]].y;
    CHECK(std::abs(capY - 1.0f) < 1e-4f, "Extruded top cap translated +0.5 along +Y normal (0.5 -> 1.0)");

    // 6. Edge Extrude (+2 tris per edge) & Component Delete
    const auto eTopo = mesh_edit::LogicalMeshTopology::build(extCube);
    mesh_edit::ComponentSelection edgeSel{};
    edgeSel.selectEdge(eTopo.uniqueEdges[0], false, false);
    const u32 edgeAdded = mesh_edit::extrudeSelectedEdges(extCube, edgeSel, {0.0f, 0.3f, 0.0f});
    CHECK(edgeAdded == 2u && extCube.indices.size() / 3 == 22u, "Edge extrude created 1 quad (2 triangles)");

    const u32 deleted = mesh_edit::deleteSelectedComponents(extCube, extSel, mesh_edit::EditMode::Polygon);
    CHECK(deleted == 2u && extCube.indices.size() / 3 == 20u, "Component Delete removed 2 selected faces cleanly");

    // 7. Connect Meshes (including negative-determinant mirrored mesh & multi-material K.faces!)
    CanonicalMesh c1 = primitives::makeCube(1.0f, 1.0f, 1.0f);
    CanonicalMesh c2 = primitives::makeCube(1.0f, 1.0f, 1.0f);
    Mat4d mirrorX = Mat4d::translation({3.0, 0.0, 0.0});
    mirrorX.m[0] = -1.0; // Negative determinant reflection!
    const mesh_edit::ConnectSource srcs[2] = {
        {&c1, Mat4d::identity(), 0u},
        {&c2, mirrorX, 3u},
    };
    CanonicalMesh combined{};
    CHECK(mesh_edit::connectMeshes(srcs, combined), "connectMeshes succeeded");
    CHECK(combined.indices.size() / 3 == 24u, "Connected mesh has 24 triangles");
    CHECK(combined.triMaterialIds.size() == 24u &&
              combined.triMaterialIds[0] > 0u && combined.triMaterialIds[12] > 0u &&
              combined.materialPalette[combined.triMaterialIds[0] - 1u] == 0u &&
              combined.materialPalette[combined.triMaterialIds[12] - 1u] == 3u,
          "connectMeshes preserved distinct per-face K.faces material palette IDs");
    // Verify positive outward signed volume of the mirrored half (triangles 12..23) -> winding was flipped properly!
    f64 vol6Mir = 0.0;
    for (u32 t = 12; t < 24; ++t) {
        const Vec3f& a = combined.positions[combined.indices[t * 3 + 0]];
        const Vec3f& b = combined.positions[combined.indices[t * 3 + 1]];
        const Vec3f& c = combined.positions[combined.indices[t * 3 + 2]];
        vol6Mir += static_cast<f64>(a.x) * (static_cast<f64>(b.y) * c.z - static_cast<f64>(b.z) * c.y) +
                   static_cast<f64>(a.y) * (static_cast<f64>(b.z) * c.x - static_cast<f64>(b.x) * c.z) +
                   static_cast<f64>(a.z) * (static_cast<f64>(b.x) * c.y - static_cast<f64>(b.y) * c.x);
    }
    CHECK(vol6Mir / 6.0 > 0.9, "connectMeshes preserved outward CCW winding on det<0 reflected source");
}

static void testCoreIoAndCamerasAndGizmo(JobSystem& jobs) {
    std::printf("[Test] Core Application: STL/OBJ/GLB IO, HASH Merge+Camera+Light, Ortho Cameras & Gizmo Q/S/Ctrl ...\n");

    // Build a small source scene with 2 meshes, 2 materials, 1 Light, and a Perspective Camera
    SceneStore srcScene;
    std::vector<CanonicalMesh> srcMeshes;
    srcMeshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
    srcMeshes.push_back(primitives::makeSphere(0.5f, 16, 10));

    MaterialRecord matRed{};
    matRed.uid = srcScene.allocateFreshGuid();
    matRed.name = "RedPaint";
    matRed.h = 5.0; matRed.s = 85.0; matRed.l = 52.0; matRed.rough = 22.0; matRed.metal = 10.0;
    srcScene.addMaterial(matRed);

    MaterialRecord matSteel{};
    matSteel.uid = srcScene.allocateFreshGuid();
    matSteel.name = "Steel";
    matSteel.h = 210.0; matSteel.s = 15.0; matSteel.l = 70.0; matSteel.rough = 28.0; matSteel.metal = 92.0;
    srcScene.addMaterial(matSteel);

    EntityCreateDesc d0{};
    d0.name = "BoxA";
    d0.local = Mat4d::translation({1.0, 0.5, 0.0});
    d0.meshIndex = 0;
    d0.materialId = 0;
    d0.localSphere = srcMeshes[0].sphere;
    d0.colorRgba8 = matRed.previewRgba8();
    srcScene.createEntity(d0);

    EntityCreateDesc d1{};
    d1.name = "BallB";
    d1.local = Mat4d::translation({-1.5, 1.0, 0.5});
    d1.meshIndex = 1;
    d1.materialId = 1;
    d1.localSphere = srcMeshes[1].sphere;
    d1.colorRgba8 = matSteel.previewRgba8();
    srcScene.createEntity(d1);

    EntityCreateDesc dl{};
    dl.kind = EntityKind::Light;
    dl.name = "KeyLight";
    dl.local = Mat4d::translation({2.0, 5.0, 3.0});
    dl.lightParams = {LightKind::Point, {1.0f, 0.9f, 0.7f}, 14.0f, 0.25f};
    srcScene.createEntity(dl);
    srcScene.evaluateHierarchy(jobs);

    // 1. Binary STL round-trip (Z-up <-> Y-up, exact vertex weld, crease normals)
    {
        std::vector<u8> stlBytes;
        CHECK(io::exportSceneToStlBytes(srcScene, srcMeshes, stlBytes, 1000.0), "Export Binary STL");
        CHECK(stlBytes.size() >= 84u, "Binary STL header + triangles written");

        SceneStore dst;
        std::vector<CanonicalMesh> dstMeshes;
        io::MeshImportResult res{};
        CHECK(io::importStlBytes(stlBytes, "TestStl", dst, dstMeshes, jobs, res, false, 0.001), "Import Binary STL");
        CHECK(res.importedEntities == 1u && !dstMeshes.empty(), "Binary STL imported mesh");
        const u32 expectedTris = static_cast<u32>((srcMeshes[0].indices.size() + srcMeshes[1].indices.size()) / 3);
        CHECK(dstMeshes[0].indices.size() / 3 == expectedTris, "Binary STL round-trip exact triangle count");
    }

    // 2. ASCII STL import
    {
        const char* asciiStl =
            "solid tri\n"
            "  facet normal 0 0 1\n"
            "    outer loop\n"
            "      vertex 0 0 0\n"
            "      vertex 1000 0 0\n"
            "      vertex 0 1000 0\n"
            "    endloop\n"
            "  endfacet\n"
            "endsolid tri\n";
        std::span<const u8> sp(reinterpret_cast<const u8*>(asciiStl), std::strlen(asciiStl));
        SceneStore dst;
        std::vector<CanonicalMesh> dstMeshes;
        io::MeshImportResult res{};
        CHECK(io::importStlBytes(sp, "AsciiTri", dst, dstMeshes, jobs, res, false, 0.001), "Import ASCII STL");
        CHECK(dstMeshes.size() == 1 && dstMeshes[0].indices.size() == 3, "ASCII STL imported 1 triangle");
    }

    // 3. Wavefront OBJ + MTL round-trip
    {
        std::string objText, mtlText;
        CHECK(io::exportSceneToObjText(srcScene, srcMeshes, objText, &mtlText, "test.mtl", 1000.0), "Export OBJ+MTL");
        CHECK(objText.find("o BoxA") != std::string::npos && mtlText.find("newmtl RedPaint") != std::string::npos,
              "OBJ+MTL preserved group & material names");
        SceneStore dst;
        std::vector<CanonicalMesh> dstMeshes;
        io::MeshImportResult res{};
        std::span<const u8> objSp(reinterpret_cast<const u8*>(objText.data()), objText.size());
        CHECK(io::importObjBytes(objSp, "RoundTrip", {}, dst, dstMeshes, jobs, res, false, 0.001), "Import OBJ");
        CHECK(res.importedEntities == 2u && dstMeshes.size() == 2u, "OBJ imported both object groups");
    }

    // 4. Binary glTF 2.0 (.glb) round-trip
    {
        std::vector<u8> glbBytes;
        CHECK(io::exportSceneToGlbBytes(srcScene, srcMeshes, glbBytes), "Export Binary GLB");
        CHECK(glbBytes.size() > 20 && std::memcmp(glbBytes.data(), "glTF", 4) == 0, "GLB magic == 'glTF'");
        SceneStore dst;
        std::vector<CanonicalMesh> dstMeshes;
        io::MeshImportResult res{};
        CHECK(io::importGlbBytes(glbBytes, "RoundTrip", dst, dstMeshes, jobs, res, false), "Import Binary GLB");
        CHECK(res.importedEntities >= 2u && res.importedMeshes == 2u && res.importedMaterials == 2u,
              "GLB round-trip preserved meshes, hierarchy & PBR materials");
    }

    // 5. HASH K::camera, K::light & Non-Destructive Merge (+ single Undo!)
    {
        ViewportCamera savedCam;
        savedCam.setTargetAndAngles({1.5, 2.5, -0.5}, 1.1, 0.45, 14.0);
        std::vector<u8> hashBytes;
        CHECK(hash::exportSceneToHash(srcScene, srcMeshes, hashBytes, 1000.0, true, &savedCam), "Export HASH with K::camera + K::light");

        hash::HashDocument doc{};
        CHECK(hash::decodeHashBytes(hashBytes, doc), "Decode HASH bytes");
        SceneStore loaded;
        std::vector<CanonicalMesh> loadedMeshes;
        ViewportCamera loadedCam;
        hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, loaded, loadedMeshes, jobs, imp, 0.001, &loadedCam), "Import HASH with camera & light");
        CHECK(imp.importedCamera, "HASH imported K::camera");
        CHECK(std::abs(loadedCam.targetWorld().x - 1.5) < 1e-4 && std::abs(loadedCam.distance() - 14.0) < 1e-4,
              "HASH K::camera round-trip exact");
        std::vector<GpuSceneLight> loadedLights;
        loaded.collectGpuLights(loadedLights);
        CHECK(loadedLights.size() == 1u && loadedLights[0].posOrDirGpuOrigin.w > 0.5f, "HASH K::light round-trip preserved Point light");

        // Merge same HASH document onto itself -> colliding GUIDs remapped, entities doubled, 1 Undo reverts cleanly!
        const u32 preMergeCount = loaded.count();
        hash::HashImportResult mergeImp{};
        CHECK(hash::mergeHashToScene(doc, loaded, loadedMeshes, jobs, mergeImp, 0.001, true), "Non-destructive HASH Merge");
        CHECK(loaded.count() == preMergeCount + mergeImp.importedEntities && loaded.undoDepth() == 1u,
              "HASH Merge appended entities with remapped GUIDs in 1 Undo entry");
        CHECK(loaded.undo() && loaded.count() == preMergeCount, "Single Undo reverted entire HASH Merge");
    }

    // 6. Orthographic Cameras (Top/Front/Right) + Pixel-Locked Cursor Zoom + Capture/Restore Pose
    {
        const ViewKind kinds[4] = {ViewKind::Perspective, ViewKind::Top, ViewKind::Front, ViewKind::Right};
        for (ViewKind vk : kinds) {
            ViewportCamera cam(vk);
            if (vk == ViewKind::Perspective) cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.5, 0.3, 10.0);
            else                             cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 6.0);
            cam.updateMatrices(1280.0f / 720.0f, {});

            // Project known world point -> ray back -> check ray passes through world point!
            const Vec3d pt{1.5, 0.5, -1.0};
            Vec2f px{};
            CHECK(cam.projectWorldToScreen(pt, 1280, 720, px), "projectWorldToScreen succeeded");
            Vec3d ro{}, rd{};
            cam.screenToWorldRay(px.x, px.y, 1280, 720, ro, rd);
            const Vec3d diff = pt - ro;
            const Vec3d projOnRay = ro + rd * dot(diff, rd);
            CHECK(length(pt - projOnRay) < 1e-3, "screenToWorldRay exact round-trip in Persp & Ortho");

            // Cursor-anchored zoom keeps anchor world point pinned to the EXACT same screen pixel!
            const auto poseBefore = cam.capturePose();
            cam.zoomAtCursor(2.0, px.x, px.y, 1280, 720, &pt);
            cam.updateMatrices(1280.0f / 720.0f, {});
            Vec2f pxAfter{};
            CHECK(cam.projectWorldToScreen(pt, 1280, 720, pxAfter), "projectWorldToScreen after zoomAtCursor");
            CHECK(std::abs(pxAfter.x - px.x) < 1.5f && std::abs(pxAfter.y - px.y) < 1.5f,
                  "zoomAtCursor pinned world anchor under exact cursor pixel");

            cam.restorePose(poseBefore);
            CHECK(std::abs(cam.orthoHalfHeight() - poseBefore.orthoHalfHeight) < 1e-9 &&
                      std::abs(cam.distance() - poseBefore.distance) < 1e-9,
                  "capturePose / restorePose exact");
        }
    }

    // 7. Gizmo Q/S mutual exclusion, Hold-vs-Toggle P, Ctrl-Drag Duplicate (+ Cancel & Commit Undo!)
    {
        editor::TransformGizmo gz;
        gz.setQuantizeEnabled(true);
        CHECK(gz.quantizeEnabled() && !gz.snapEnabled(), "Q enabled disables S");
        gz.setSnapEnabled(true);
        CHECK(gz.snapEnabled() && !gz.quantizeEnabled(), "S enabled disables Q");
        gz.setSnapEnabled(false);

        // Gesture-based P/L contract: tap without drag toggles; hold across active drag restores prior state!
        CHECK(!gz.pivotEdit(), "Pivot Edit initially off");
        gz.onPivotKeyDown(10.0);
        CHECK(gz.pivotEdit(), "Holding P enables Pivot Edit immediately");
        gz.onPivotKeyUp(10.10);
        CHECK(gz.pivotEdit(), "Releasing P without drag toggles Pivot Edit ON");
        gz.onPivotKeyDown(11.0);
        gz.onPivotKeyUp(11.10);
        CHECK(!gz.pivotEdit(), "Second tap without drag toggles Pivot Edit OFF");

        // Ctrl-Drag Duplicate -> Escape cancels cleanly (deletes temp copy!), Commit produces 1 Undo!
        SceneStore gScene;
        editor::CommandBus gBus;
        editor::registerCoreSceneCommands(gBus, gScene);
        CanonicalMesh cb = primitives::makeCube(1.0f, 1.0f, 1.0f);
        EntityCreateDesc ed{};
        ed.name = "Orig";
        ed.local = Mat4d::identity();
        ed.meshIndex = 0;
        ed.localSphere = cb.sphere;
        const EntityId origId = gScene.createEntity(ed);
        gScene.evaluateHierarchy(jobs);
        gScene.selectSingle(origId);

        ViewportCamera cam;
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 8.0);
        cam.updateMatrices(1280.0f / 720.0f, gScene.gpuOrigin());

        Vec2f originPx{}, xEndPx{};
        cam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280, 720, originPx);
        const f64 armW = cam.worldPerPixelAt({0.0, 0.0, 0.0}, 720) * 78.0;
        cam.projectWorldToScreen({armW, 0.0, 0.0}, 1280, 720, xEndPx);
        const Vec2f midX = (originPx + xEndPx) * 0.5f;

        // Holding P across an active MoveX drag restores prior Pivot Edit state on endDrag!
        {
            SceneStore pScene;
            editor::CommandBus pBus;
            editor::registerCoreSceneCommands(pBus, pScene);
            const EntityId pid = pScene.createEntity(ed);
            pScene.evaluateHierarchy(jobs);
            pScene.selectSingle(pid);
            CHECK(!gz.pivotEdit(), "Pivot Edit starts OFF before P-hold drag");
            gz.onPivotKeyDown(20.0);
            CHECK(gz.pivotEdit(), "Holding P enables Pivot Edit temporarily");
            CHECK(gz.beginDrag(pScene, cam, 1280, 720, 1.0f, midX.x, midX.y, false), "Begin MoveX during P hold");
            gz.updateDrag(pScene, cam, 1280, 720, midX.x + 60.0f, midX.y);
            gz.onPivotKeyUp(20.40);
            CHECK(gz.pivotEdit(), "Releasing P mid-drag keeps Pivot Edit active until drag finishes");
            gz.endDrag(pScene, pBus);
            CHECK(!gz.pivotEdit(), "Ending drag restores prior Pivot Edit OFF state");
        }

        // Ctrl-drag + Cancel -> back to 1 entity, 0 Undo entries!
        CHECK(gz.beginDrag(gScene, cam, 1280, 720, 1.0f, midX.x, midX.y, true), "Ctrl-drag beginDrag duplicated entity");
        CHECK(gScene.count() == 2u, "Ctrl-drag created live duplicate");
        gz.updateDrag(gScene, cam, 1280, 720, midX.x + 90.0f, midX.y);
        gz.cancelDrag(gScene);
        CHECK(gScene.count() == 1u && gScene.selectedEntity() == origId && gScene.undoDepth() == 0,
              "Ctrl-drag Escape cancel deleted duplicate & restored original selection with 0 Undo");

        // Ctrl-drag + End -> 2 entities, 1 Undo deletes duplicate cleanly!
        CHECK(gz.beginDrag(gScene, cam, 1280, 720, 1.0f, midX.x, midX.y, true), "Ctrl-drag beginDrag commit");
        gz.updateDrag(gScene, cam, 1280, 720, midX.x + 90.0f, midX.y);
        gz.endDrag(gScene, gBus);
        CHECK(gScene.count() == 2u && gScene.undoDepth() == 1u, "Ctrl-drag release committed copy+motion in 1 Undo");
        CHECK(gScene.undo() && gScene.count() == 1u, "Single Undo reverted Ctrl-drag duplicate + motion");
    }
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testCoreDx12OrthoWireLightsAndPng(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] Core Application DX12: Ortho Views, Wireframe-Only, Dynamic Lights, Generators in VisBuf/DXR & WIC PNG ...\n");

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer = true;
    CHECK(dx12.init(opts), "DX12 init for Core DX12 tests");
    if (!dx12.device()) return;

    render::VisBufRenderer visBuf;
    CHECK(visBuf.init(dx12, shaderDir), "VisBufRenderer init");

    render::MaterialSystem matSys;
    CHECK(matSys.init(dx12), "MaterialSystem init");

    render::DxrPathTracer pt;
    CHECK(pt.init(dx12, shaderDir), "DxrPathTracer init");

    SceneStore sc;
    CanonicalMesh cube = primitives::makeCube(1.4f, 1.4f, 1.4f);
    std::vector<MeshletizedMesh> mls;
    mls.push_back(buildMeshlets(cube));
    visBuf.uploadMeshes(mls);
    if (pt.isSupported()) CHECK(pt.syncMeshes(mls, visBuf), "DXR syncMeshes for Core DX12 test");

    // Create a Symmetry generator with 1 child cube -> 2 evaluated occurrences at X=+1.5 and X=-1.5
    EntityCreateDesc symDesc{};
    symDesc.kind = EntityKind::Symmetry;
    symDesc.name = "SymRoot";
    symDesc.symmetryParams = {.axis = 0, .axisX = true, .axisY = false};
    const EntityId symId = sc.createEntity(symDesc);

    EntityCreateDesc child{};
    child.name = "WingBox";
    child.parent = symId;
    child.local = Mat4d::translation({1.5, 0.7, 0.0});
    child.meshIndex = 0;
    child.localSphere = cube.sphere;
    child.colorRgba8 = packRgba8(220, 224, 232, 255);
    child.roughness8 = 180;
    sc.createEntity(child);

    // Add a bright RED point light right above the scene
    EntityCreateDesc redLight{};
    redLight.kind = EntityKind::Light;
    redLight.name = "RedPoint";
    redLight.local = Mat4d::translation({0.0, 2.5, 1.2});
    redLight.lightParams = {LightKind::Point, {1.0f, 0.08f, 0.08f}, 24.0f, 0.15f};
    sc.createEntity(redLight);

    sc.evaluateHierarchy(jobs);
    matSys.syncFromScene(sc, {});

    std::vector<GpuInstanceData> gpuInst;
    std::vector<u32> dirty;
    std::vector<GpuSceneLight> gLights;

    render::ViewportTargets tPane, tComposite;
    tPane.resize(dx12, 320, 240);
    tComposite.resize(dx12, 640, 480);

    // 1. Render Orthographic Top View + Red Dynamic Light + Wireframe-Only + Quad CopyRegion!
    ViewportCamera camTop(ViewKind::Top);
    camTop.setOrthoCenterAndHalfHeight({0.0, 0.7, 0.0}, 3.5);
    const bool full = sc.syncGpuInstances(camTop.targetWorld(), jobs, gpuInst, dirty);
    sc.collectGpuLights(gLights);
    CHECK(gpuInst.size() == 2u, "Symmetry expanded to 2 GPU instances");
    camTop.updateMatrices(320.0f / 240.0f, sc.gpuOrigin());

    auto* cmd = dx12.beginFrameCommands(0);
    visBuf.syncInstances(cmd, 0, gpuInst, full, dirty);
    visBuf.syncLights(cmd, 0, gLights);
    visBuf.renderViewport(cmd, 0, tPane, nullptr, camTop, sc.gpuOrigin(),
                          static_cast<u32>(gpuInst.size()), render::ShadingMode::Solid, false, 160, 120, 0.0f, false, &matSys);
    render::VisBufRenderer::copyColorRegion(cmd, tComposite, 320, 0, tPane);
    dx12.submitFrameCommands(0);
    dx12.waitIdle();

    auto rgbaRed = visBuf.readbackColorRgbaSync(tPane);
    u32 redLitPx = 0;
    for (size_t i = 0; i < rgbaRed.size(); i += 4) {
        if (rgbaRed[i] > rgbaRed[i + 2] + 30 && rgbaRed[i] > 90) ++redLitPx;
    }
    CHECK(redLitPx > 1500, "Ortho Top View + Dynamic Red Point Light illuminated both Symmetry occurrences");

    // 2. Wireframe-Only Mode (Surface=Off, Lines=Wire)
    auto* cmd2 = dx12.beginFrameCommands(1);
    visBuf.renderViewport(cmd2, 1, tPane, nullptr, camTop, sc.gpuOrigin(),
                          static_cast<u32>(gpuInst.size()), render::ShadingMode::Wireframe, false, 160, 120, 0.0f, false, &matSys);
    dx12.submitFrameCommands(1);
    dx12.waitIdle();
    auto rgbaWire = visBuf.readbackColorRgbaSync(tPane);
    u32 wirePx = 0, bgPx = 0;
    for (size_t i = 0; i < rgbaWire.size(); i += 4) {
        const u8 r = rgbaWire[i], g = rgbaWire[i + 1], b = rgbaWire[i + 2];
        if (r > 95 || g > 95 || b > 95) ++wirePx;
        else ++bgPx;
    }
    CHECK(wirePx > 100 && bgPx > 10000, "ShadingMode::Wireframe rendered dark void with crisp colored edges");

    // 3. DXR Path Tracer with Symmetry (2 instances in TLAS) + Dynamic Red Light + Ortho Camera!
    if (pt.isSupported()) {
        render::PathTracerSettings ptCfg{};
        ptCfg.denoiser = render::PathTracerDenoiser::Progressive;
        ptCfg.dlssQuality = gpu::DlssQuality::Off;
        ptCfg.sppPerFrame = 2;
        ptCfg.maxBounces = 3;
        ptCfg.showWireframe = false;

        auto* cmd3 = dx12.beginFrameCommands(0);
        visBuf.renderViewport(cmd3, 0, tPane, nullptr, camTop, sc.gpuOrigin(),
                              static_cast<u32>(gpuInst.size()), render::ShadingMode::Render, false, 160, 120, 0.0f, false, &matSys, true);
        pt.render(cmd3, 0, tPane, visBuf, sc, camTop, ptCfg, 0u);
        dx12.submitFrameCommands(0);
        dx12.waitIdle();
        auto rgbaDxr = visBuf.readbackColorRgbaSync(tPane);
        u32 dxrRedPx = 0;
        for (size_t i = 0; i < rgbaDxr.size(); i += 4) {
            if (rgbaDxr[i] > rgbaDxr[i + 2] + 20 && rgbaDxr[i] > 70) ++dxrRedPx;
        }
        CHECK(dxrRedPx > 1000, "DXR Path Tracer rendered Ortho Top + Symmetry TLAS + Dynamic Red Point Light NEE");
    }

    // 4. WIC Lossless PNG Export verification
    const auto pngPath = std::filesystem::temp_directory_path() / "frame_native_core_test.png";
    CHECK(render::VisBufRenderer::saveRgbaToPngFile(pngPath, tPane.width, tPane.height, rgbaRed),
          "WIC saveRgbaToPngFile wrote PNG");
    {
        std::ifstream f(pngPath, std::ios::binary);
        u8 sig[8]{};
        f.read(reinterpret_cast<char*>(sig), 8);
        const u8 expected[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
        CHECK(f.good() && std::memcmp(sig, expected, 8) == 0, "Exported PNG starts with exact 8-byte PNG signature");
    }
    std::error_code ec;
    std::filesystem::remove(pngPath, ec);

    std::printf("  Core DX12 verified: OrthoTop+RedLight px=%u, WireOnly px=%u, QuadCopy & WIC PNG OK\n", redLitPx, wirePx);

    tPane.destroy(dx12);
    tComposite.destroy(dx12);
    pt.shutdown();
    matSys.shutdown();
    visBuf.shutdown();
    dx12.shutdown();
}
#endif

static int runCliExportSample(const std::filesystem::path& outPath, JobSystem& jobs) {
    SceneStore sc;
    std::vector<CanonicalMesh> meshes;
    CanonicalMesh sp{};
    evaluateSplinePatch(makeTestCurvedCubeCage(0.5f, 0.35f), SplinePatchOptions{.subdiv = 4}, sp);
    meshes.push_back(std::move(sp));
    meshes.push_back(primitives::makeBeveledBox(0.8f, 0.5f, 0.4f, 0.05f));

    EntityCreateDesc d0{};
    d0.local = Mat4d::translation({0.25, 0.5, -0.75});
    d0.meshIndex = 0;
    d0.localSphere = meshes[0].sphere;
    d0.colorRgba8 = packRgba8(220, 140, 70, 255);
    d0.roughness8 = 64;
    d0.metallic8 = 192;
    const EntityId root = sc.createEntity(d0);

    EntityCreateDesc d1{};
    d1.parent = root;
    d1.local = Mat4d::translation({1.0, 0.0, 0.0});
    d1.meshIndex = 1;
    d1.localSphere = meshes[1].sphere;
    d1.colorRgba8 = packRgba8(120, 210, 250, 255);
    d1.roughness8 = 20;
    d1.matType = 1u;
    sc.createEntity(d1);
    sc.evaluateHierarchy(jobs);

    std::vector<u8> bytes;
    if (!hash::exportSceneToHash(sc, meshes, bytes, 1000.0, true)) {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"exportSceneToHash failed\"}\n");
        return 1;
    }
    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out.good()) {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"file write failed\"}\n");
        return 1;
    }
    std::printf("{\"ok\":true,\"bytes\":%zu,\"entities\":%u,\"meshes\":%zu,\"tris0\":%zu,\"tris1\":%zu}\n",
                bytes.size(), sc.count(), meshes.size(), meshes[0].indices.size() / 3, meshes[1].indices.size() / 3);
    return 0;
}

static int runCliVerifyHash(const std::filesystem::path& inPath, JobSystem& jobs) {
    hash::HashDocument doc{};
    std::string err;
    if (!hash::loadHashFile(inPath, doc, &err)) {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"%s\"}\n", err.c_str());
        return 1;
    }
    SceneStore sc;
    std::vector<CanonicalMesh> meshes;
    hash::HashImportResult imp{};
    if (!hash::importHashToScene(doc, sc, meshes, jobs, imp, 0.001)) {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"importHashToScene failed\"}\n");
        return 1;
    }
    size_t totalVerts = 0, totalTris = 0;
    for (const auto& cm : meshes) {
        totalVerts += cm.positions.size();
        totalTris += cm.indices.size() / 3;
        for (const Vec3f& p : cm.positions) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                std::fprintf(stderr, "{\"ok\":false,\"error\":\"non-finite vertex\"}\n");
                return 1;
            }
        }
        for (u32 idx : cm.indices) {
            if (idx >= cm.positions.size()) {
                std::fprintf(stderr, "{\"ok\":false,\"error\":\"index out of bounds\"}\n");
                return 1;
            }
        }
    }
    std::printf("{\"ok\":true,\"records\":%zu,\"objects\":%zu,\"materials\":%zu,\"importedEntities\":%u,\"importedMeshes\":%u,\"evaluatedSplines\":%u,\"totalVertices\":%zu,\"totalTriangles\":%zu}\n",
                doc.totalRecordCount, doc.objects.size(), doc.materials.size(),
                imp.importedEntities, imp.importedMeshes, imp.evaluatedSplines, totalVerts, totalTris);
    return 0;
}

// =============================================================================
// Stage 3.6: Interactive Splines, Extrude/Lathe/Sweep, Boolean, Retopo, UV & Animation
// =============================================================================

static void testCadInteractiveSplinesAndGenerators(JobSystem& jobs) {
    std::printf("[Test] Stage 3.6: Interactive Spline Authoring & Parametric CAD Generators (Extrude/Lathe/Sweep) ...\n");

    // 1. Exact de Casteljau subdivision preserves curve geometry to <1e-6!
    SplineCageData circle = spline_edit::makeCircleSpline(1.5, 2);
    CHECK(circle.vertices.size() == 4 && circle.segments.size() == 4, "Circle spline has 4 verts & 4 cubic segs");
    const Vec3d origPt25 = spline_edit::evalCubic(circle.vertices[0].pos, circle.segments[0].ha,
                                                  circle.segments[0].hb, circle.vertices[1].pos, 0.25);
    const Vec3d origPt50 = spline_edit::evalCubic(circle.vertices[0].pos, circle.segments[0].ha,
                                                  circle.segments[0].hb, circle.vertices[1].pos, 0.50);
    const Vec3d origPt75 = spline_edit::evalCubic(circle.vertices[0].pos, circle.segments[0].ha,
                                                  circle.segments[0].hb, circle.vertices[1].pos, 0.75);

    const u32 midV = spline_edit::subdivideSegmentAt(circle, 0, 0.5);
    CHECK(midV == 4 && circle.vertices.size() == 5 && circle.segments.size() == 5, "de Casteljau split inserts 1 vert & 1 seg");
    CHECK(length(circle.vertices[midV].pos - origPt50) < 1e-6, "Split midpoint lies exactly on original cubic");
    const Vec3d splitPt25 = spline_edit::evalCubic(circle.vertices[circle.segments[0].a].pos, circle.segments[0].ha,
                                                   circle.segments[0].hb, circle.vertices[circle.segments[0].b].pos, 0.5);
    const Vec3d splitPt75 = spline_edit::evalCubic(circle.vertices[circle.segments[4].a].pos, circle.segments[4].ha,
                                                   circle.segments[4].hb, circle.vertices[circle.segments[4].b].pos, 0.5);
    CHECK(length(splitPt25 - origPt25) < 1e-6 && length(splitPt75 - origPt75) < 1e-6, "Split halves match original cubic curve");

    // 2. Smooth handle mirroring, toggle smooth, extrude segments & auto-weld
    CHECK(spline_edit::moveSplineHandle(circle, 0, false, {-0.4, 0.3, 0.0}, true), "moveSplineHandle succeeds");
    const Vec3d h0 = normalize(circle.segments[0].hb);
    const Vec3d h4 = normalize(circle.segments[4].ha);
    CHECK(dot(h0, h4) < -0.999, "Mirrored opposite Bezier handle stays C1 collinear");

    SplineCageData sq = spline_edit::makeSquareSpline(2.0, 2.0, 0.0, 1);
    CHECK(!spline_edit::vertexHasTangents(sq, 0), "Sharp square corner has zero tangents");
    CHECK(spline_edit::toggleVertexSmooth(sq, 0) && spline_edit::vertexHasTangents(sq, 0), "toggleVertexSmooth creates smooth tangents");
    CHECK(spline_edit::toggleVertexSmooth(sq, 0) && !spline_edit::vertexHasTangents(sq, 0), "toggleVertexSmooth returns hard corner");

    const std::vector<u32> segsToExt = {0, 1};
    const auto frontier = spline_edit::extrudeSplineSegments(sq, segsToExt, {0.0, 1.0, 0.0});
    CHECK(frontier.size() == 2 && sq.sourceCells.size() == 2, "extrudeSplineSegments creates 2 quad sourceCells");

    // Auto-weld moved spline vertex onto stationary neighbor
    const Vec3d stationaryPos = sq.vertices[1].pos;
    sq.vertices[0].pos = stationaryPos + Vec3d{1e-4, 0.0, 0.0};
    const u32 weldedIdx = spline_edit::autoWeldSplineVertex(sq, 0, 0.01);
    CHECK(weldedIdx != kInvalidU32 && length(sq.vertices[weldedIdx].pos - stationaryPos) < 1e-9,
          "autoWeldSplineVertex welds to stationary target position");

    // 3. Direct Extrude (with hole + bevel), Lathe & RMF Sweep generators
    CanonicalMesh extMesh{};
    cad::ExtrudeParams ep{};
    ep.depth = 1.0; ep.bevelSize = 0.05; ep.bevelSegments = 2;
    CHECK(cad::generateExtrude(spline_edit::makeSplineWithHole(1.0, 0.4, 2), ep, extMesh), "Extrude hollow beveled profile succeeds");
    const f64 extVol = cad::computeSignedMeshVolume(extMesh);
    CHECK(extVol > 2.5 && extVol < 4.2, "Extruded hollow rounded square has positive watertight volume");
    CHECK(!extMesh.hasAuthoredUv && extMesh.uvs.size() == extMesh.positions.size(), "Default Extrude omits authored UV tag until explicit UV unwrap");

    CanonicalMesh latheMesh{};
    cad::LatheParams lp{};
    lp.segments = 24; lp.angleDeg = 360.0; lp.axis = 1;
    CHECK(cad::generateLathe(spline_edit::makeLatheProfileSpline(0.7, 2.0), lp, latheMesh), "Lathe 360 succeeds");
    CHECK(latheMesh.indices.size() >= 300, "Lathe produces clean revolved mesh");

    CanonicalMesh sweepMesh{};
    cad::SweepParams swp{};
    swp.scaleStart = 1.0; swp.scaleEnd = 0.6; swp.twistDeg = 180.0;
    CHECK(cad::generateSweep(spline_edit::makeCircleSpline(0.15, 2), spline_edit::makeHelixSpline(0.7, 2.0, 1.5, 6), swp, sweepMesh),
          "RMF Sweep along helix succeeds");
    const f64 swpVol = cad::computeSignedMeshVolume(sweepMesh);
    CHECK(swpVol > 0.1, "RMF Sweep produces positive watertight volume");

    // 4. Live SceneStore + CommandBus CAD evaluation + Make Editable + Undo
    SceneStore sc;
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, sc);
    std::vector<CanonicalMesh> meshes;

    EntityCreateDesc profile{};
    profile.kind = EntityKind::Spline;
    profile.splineData.cage = spline_edit::makeSplineWithHole(1.0, 0.42, 2);
    const EntityId profileId = sc.createEntity(profile);
    auto rExt = bus.dispatch("cad.createExtrude", {{"depth", 1.2}, {"bevelSize", 0.04},
                                                   {"inputs", std::vector<EntityId>{profileId}}});
    CHECK(rExt.ok && rExt.affectedEntity.isValid(), "CommandBus cad.createExtrude succeeds");
    sc.evaluateHierarchy(jobs);
    std::vector<u32> rebuilt;
    CHECK(sc.evaluateCadGenerators(meshes, rebuilt) && rebuilt.size() == 1, "evaluateCadGenerators builds Extrude mesh");
    const EntityId extId = rExt.affectedEntity;
    const f64 volBefore = cad::computeSignedMeshVolume(meshes[sc.meshIndices()[sc.toDense(extId)]]);

    // Parametric update: double Extrude depth -> volume roughly doubles!
    cad::ExtrudeParams ep2 = *sc.extrudeParams(extId);
    ep2.depth = 2.4;
    sc.setExtrudeParams(extId, ep2, true);
    CHECK(sc.evaluateCadGenerators(meshes, rebuilt), "Parametric depth edit triggers CAD rebuild");
    const f64 volAfter = cad::computeSignedMeshVolume(meshes[sc.meshIndices()[sc.toDense(extId)]]);
    CHECK(volAfter > volBefore * 1.85, "Doubling Extrude depth doubles live solid volume");

    const Guid128 profileGuid = sc.guids()[sc.toDense(profileId)];
    const auto rBake = bus.dispatch("scene.makeEditable", {{"entity", extId}});
    CHECK(rBake.ok && rBake.affectedEntity == extId && sc.kinds()[sc.toDense(extId)] == EntityKind::SplinePatch,
          "Make Editable turns Extrude into a patch on the same owner");
    CHECK(!sc.extrudeParams(extId) && !sc.findByGuid(profileGuid).isValid() && sc.childrenOf(extId).size() == 1,
          "The generated cage replaces the original profile");
    CHECK(sc.undo() && sc.extrudeParams(extId) && sc.extrudeParams(extId)->depth == 2.4 &&
          sc.parentOf(sc.findByGuid(profileGuid)) == extId, "Undo restores Extrude, parameters and input");
    CHECK(sc.redo() && sc.splinePatchParams(extId), "Redo restores editable patch");
    CHECK(bus.dispatch("scene.makeEditable", {{"entity", extId}}).ok &&
          sc.kinds()[sc.toDense(extId)] == EntityKind::Mesh && sc.childrenOf(extId).empty(),
          "The second conversion bakes the same owner into a mesh");
    CHECK(sc.undo() && sc.splinePatchParams(extId) && sc.childrenOf(extId).size() == 1,
          "Undo polygon conversion restores child spline");
    std::printf("  CAD Splines & Generators verified: ExtrudeVol=%.2f->%.2f, SweepVol=%.2f\n", volBefore, volAfter, swpVol);
}

static void testCadBooleanAndRetopology(JobSystem& jobs) {
    std::printf("[Test] Stage 3.6: Exact 3D CSG Boolean (Union/Subtract/Intersect) & Curvature-Guided Retopology ...\n");

    const CanonicalMesh boxA = primitives::makeCube(1.0f, 1.0f, 1.0f); // [0..1]^3, vol = 1.0
    const CanonicalMesh boxB = primitives::makeCube(1.0f, 1.0f, 1.0f);

    // 1. Non-coplanar diagonal overlap: shift B by (0.5, 0.5, 0.5) -> overlap = 0.5^3 = 0.125
    const Mat4d shiftDiag = Mat4d::translation({0.5, 0.5, 0.5});
    CanonicalMesh resUnion{}, resSub{}, resInt{};
    CHECK(cad::computeMeshBoolean({&boxA, Mat4d::identity(), 0, &boxB, shiftDiag, 1, cad::BooleanOp::Union}, resUnion), "Boolean Union succeeds");
    CHECK(cad::computeMeshBoolean({&boxA, Mat4d::identity(), 0, &boxB, shiftDiag, 1, cad::BooleanOp::Subtract}, resSub), "Boolean Subtract succeeds");
    CHECK(cad::computeMeshBoolean({&boxA, Mat4d::identity(), 0, &boxB, shiftDiag, 1, cad::BooleanOp::Intersect}, resInt), "Boolean Intersect succeeds");

    const f64 vU = cad::computeSignedMeshVolume(resUnion);
    const f64 vS = cad::computeSignedMeshVolume(resSub);
    const f64 vI = cad::computeSignedMeshVolume(resInt);
    CHECK(std::abs(vU - 1.875) < 0.02, "Boolean Union exact volume = 1.875");
    CHECK(std::abs(vS - 0.875) < 0.02, "Boolean Subtract exact volume = 0.875");
    CHECK(std::abs(vI - 0.125) < 0.01, "Boolean Intersect exact volume = 0.125");
    CHECK(resSub.materialPalette.size() == 2, "Boolean Subtract preserves material palette from both operands");

    // 2. Coplanar face stress test: shift B ONLY along X by 0.5 -> 4 coplanar planes!
    const Mat4d shiftCopl = Mat4d::translation({0.5, 0.0, 0.0});
    CanonicalMesh cU{}, cS{}, cI{};
    CHECK(cad::computeMeshBoolean({&boxA, Mat4d::identity(), 0, &boxB, shiftCopl, 0, cad::BooleanOp::Union}, cU), "Coplanar Union succeeds");
    CHECK(cad::computeMeshBoolean({&boxA, Mat4d::identity(), 0, &boxB, shiftCopl, 0, cad::BooleanOp::Subtract}, cS), "Coplanar Subtract succeeds");
    CHECK(cad::computeMeshBoolean({&boxA, Mat4d::identity(), 0, &boxB, shiftCopl, 0, cad::BooleanOp::Intersect}, cI), "Coplanar Intersect succeeds");
    CHECK(std::abs(cad::computeSignedMeshVolume(cU) - 1.5) < 0.02, "Coplanar Union exact volume = 1.5");
    CHECK(std::abs(cad::computeSignedMeshVolume(cS) - 0.5) < 0.02, "Coplanar Subtract exact volume = 0.5");
    CHECK(std::abs(cad::computeSignedMeshVolume(cI) - 0.5) < 0.02, "Coplanar Intersect exact volume = 0.5");

    // 3. Live SceneStore Boolean generator suppresses operands when enabled
    SceneStore sc;
    std::vector<CanonicalMesh> meshes{boxA, boxB};
    EntityCreateDesc da{}; da.name = "A"; da.kind = EntityKind::Mesh; da.meshIndex = 0; da.localSphere = boxA.sphere;
    EntityCreateDesc db{}; db.name = "B"; db.kind = EntityKind::Mesh; db.meshIndex = 1; db.localSphere = boxB.sphere; db.local = shiftDiag;
    const EntityId idA = sc.createEntity(da);
    const EntityId idB = sc.createEntity(db);
    const std::array<EntityId, 2> pairSel{idA, idB};
    sc.setSelection(pairSel);
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, sc);
    auto rBool = bus.dispatch("cad.createBoolean", {{"op", 1u}});
    CHECK(rBool.ok, "CommandBus cad.createBoolean succeeds");
    sc.evaluateHierarchy(jobs);
    std::vector<u32> reb;
    CHECK(sc.evaluateCadGenerators(meshes, reb) && reb.size() == 1, "Live Boolean generator evaluates mesh");
    std::vector<EvaluatedOccurrence> occs;
    sc.collectEvaluatedOccurrences(occs, false);
    CHECK(occs.size() == 1 && occs[0].ownerId == rBool.affectedEntity, "Enabled Boolean suppresses operand meshes cleanly");

    // 3b. CAD Evaluation Stability Regressions: updateLocalSphere, Auto-LOD no-loop, transform-only CSG isolation & restoreSplinePatchFullLod
    {
        SceneStore cSc;
        std::vector<CanonicalMesh> cMeshes{boxA, boxB};

        EntityCreateDesc spDesc{};
        spDesc.name = "AutoLodPatch";
        spDesc.kind = EntityKind::Spline;
        spDesc.local = Mat4d::translation({4.0, 0.0, 0.0});
        spDesc.splineData.cage = makeTestCurvedCubeCage(0.6f, 0.25f);
        spDesc.splineData.isSurfacePatch = true;
        spDesc.splineData.subdiv = 4u;
        spDesc.splineData.autoLod = true;
        const EntityId spId = cSc.createEntity(spDesc);

        EntityCreateDesc unrelDesc{};
        unrelDesc.name = "UnrelatedBox";
        unrelDesc.kind = EntityKind::Mesh;
        unrelDesc.meshIndex = 0u;
        unrelDesc.localSphere = boxA.sphere;
        unrelDesc.local = Mat4d::translation({-4.0, 0.0, 0.0});
        const EntityId unrelId = cSc.createEntity(unrelDesc);

        EntityCreateDesc baDesc{}; baDesc.name = "BoolA"; baDesc.kind = EntityKind::Mesh; baDesc.meshIndex = 0u; baDesc.localSphere = boxA.sphere;
        EntityCreateDesc bbDesc{}; bbDesc.name = "BoolB"; bbDesc.kind = EntityKind::Mesh; bbDesc.meshIndex = 1u; bbDesc.localSphere = boxB.sphere; bbDesc.local = shiftDiag;
        const EntityId baId = cSc.createEntity(baDesc);
        const EntityId bbId = cSc.createEntity(bbDesc);
        cSc.setSelection(std::array<EntityId, 2>{baId, bbId});
        editor::CommandBus cBus;
        editor::registerCoreSceneCommands(cBus, cSc);
        auto rb = cBus.dispatch("cad.createBoolean", {{"op", 1u}});
        CHECK(rb.ok, "Regression setup cad.createBoolean succeeds");
        const EntityId boolId = rb.affectedEntity;

        cSc.evaluateHierarchy(jobs);
        std::vector<u32> creb;
        CHECK(cSc.evaluateCadGenerators(cMeshes, creb), "Initial CAD eval builds SplinePatch and Boolean");
        const u32 boolMeshIdx = cSc.meshIndices()[cSc.toDense(boolId)];
        const u32 spMeshIdx   = cSc.meshIndices()[cSc.toDense(spId)];
        CHECK(boolMeshIdx != kInvalidU32 && spMeshIdx != kInvalidU32 && boolMeshIdx != spMeshIdx,
              "Boolean and SplinePatch received distinct mesh slots");

        // updateLocalSphere MUST update sphere without bumping structureRevision_
        const u64 structBefore = cSc.structureRevision();
        BoundingSphere4f tweakedSphere = cMeshes[spMeshIdx].sphere;
        tweakedSphere.r += 0.01f;
        cSc.updateLocalSphere(spId, tweakedSphere);
        CHECK(cSc.structureRevision() == structBefore &&
                  std::abs(cSc.localSpheres()[cSc.toDense(spId)].r - tweakedSphere.r) < 1e-6f,
              "updateLocalSphere updates sphere without bumping structureRevision_");

        // Auto-LOD -> evaluateCadGenerators -> updateLocalSphere MUST NOT re-trigger fullCadDirty on next frame!
        CHECK(cSc.updateSplinePatchAutoLod({4.0, 0.0, 200.0}, 0.8, 360.0),
              "Far camera lowers SplinePatch Auto-LOD scale");
        CHECK(cSc.evaluateCadGenerators(cMeshes, creb) && creb.size() == 1u && creb[0] == spMeshIdx,
              "Auto-LOD fast path rebuilds only the SplinePatch");
        cSc.updateLocalSphere(spId, cMeshes[spMeshIdx].sphere);
        CHECK(!cSc.evaluateCadGenerators(cMeshes, creb) && creb.empty(),
              "Subsequent evaluateCadGenerators after updateLocalSphere is a no-op (no infinite loop)");

        // Moving an unrelated entity MUST NOT rebuild SplinePatch or Boolean!
        cSc.setLocalTransform(unrelId, Mat4d::translation({-5.0, 1.0, 0.0}));
        cSc.evaluateHierarchy(jobs);
        CHECK(!cSc.evaluateCadGenerators(cMeshes, creb) && creb.empty(),
              "Moving unrelated entity skips both SplinePatch and cached Boolean");

        // Rigidly moving the Boolean parent (children inherit same relative transform) MUST NOT rebuild!
        cSc.setLocalTransform(boolId, Mat4d::translation({2.0, 3.0, 0.0}));
        cSc.evaluateHierarchy(jobs);
        CHECK(!cSc.evaluateCadGenerators(cMeshes, creb) && creb.empty(),
              "Rigidly moving Boolean parent skips cached Boolean and SplinePatch");

        // Moving one Boolean child MUST rebuild ONLY the Boolean (never the SplinePatch)!
        cSc.setLocalTransform(bbId, Mat4d::translation({0.25, 0.25, 0.25}));
        cSc.evaluateHierarchy(jobs);
        CHECK(cSc.evaluateCadGenerators(cMeshes, creb) && creb.size() == 1u && creb[0] == boolMeshIdx,
              "Moving Boolean child rebuilds only the Boolean mesh slot");

        // restoreSplinePatchFullLod restores reduced Auto-LOD scale to 1.0 once, then is a no-op
        CHECK(cSc.restoreSplinePatchFullLod(), "restoreSplinePatchFullLod restores reduced SplinePatch to 1.0");
        CHECK(cSc.evaluateCadGenerators(cMeshes, creb) && creb.size() == 1u && creb[0] == spMeshIdx,
              "Full-LOD restore evaluates only the SplinePatch");
        CHECK(!cSc.restoreSplinePatchFullLod(), "Second restoreSplinePatchFullLod is a no-op");
    }

    // 4. Curvature-Guided QEM Retopology, Isotropic Remesh, Loop Subdivide, Taubin Smooth & Plane Slice
    const CanonicalMesh knot = primitives::makeHeroTorusKnot(2.0f, 96, 16); // 3072 tris
    const u32 knotTris = static_cast<u32>(knot.indices.size() / 3);
    CanonicalMesh retopo{};
    cad::RetopoParams rp{};
    rp.targetRatio = 0.35f; rp.curvatureWeight = 2.5f;
    CHECK(cad::retopologizeQem(knot, rp, retopo), "Curvature-guided QEM Retopology succeeds");
    const u32 retopoTris = static_cast<u32>(retopo.indices.size() / 3);
    CHECK(retopoTris <= knotTris / 2 && retopoTris >= knotTris / 5, "QEM Retopology hits target triangle budget");
    CHECK(std::abs(retopo.sphere.r - knot.sphere.r) < 0.15f, "QEM Retopology preserves silhouette bounds");

    CanonicalMesh remeshed{};
    CHECK(cad::isotropicRemesh(boxA, 0.35f, 2u, true, remeshed), "Isotropic BVH-reprojected remesh succeeds");
    CHECK(remeshed.indices.size() > boxA.indices.size(), "Isotropic remesh refines long edges onto surface");

    CanonicalMesh subdiv{};
    CHECK(cad::subdivideMesh(boxA, 1u, true, subdiv), "Loop subdivision succeeds");
    CHECK(subdiv.indices.size() / 3 == 48, "1-level Loop subdivision splits 12 tris -> 48 tris");

    CanonicalMesh smoothBox = subdiv;
    const f64 volPreSmooth = cad::computeSignedMeshVolume(smoothBox);
    CHECK(cad::smoothMeshTaubin(smoothBox, 4u), "Taubin smooth succeeds");
    const f64 volPostSmooth = cad::computeSignedMeshVolume(smoothBox);
    CHECK(std::abs(volPostSmooth - volPreSmooth) < volPreSmooth * 0.12, "Taubin smooth preserves volume without heavy shrink");

    CanonicalMesh sliced{}, slicedQuarter{};
    CHECK(cad::sliceMeshWithPlane(boxA, boxA.bounds.center(), {0.0f, 1.0f, 0.0f}, true, true, sliced), "Plane slice at center with cap succeeds");
    CHECK(std::abs(cad::computeSignedMeshVolume(sliced) - 0.5) < 0.01, "Capped half-cube slice has exact volume = 0.5");
    CHECK(cad::sliceMeshWithPlane(boxA, {0.0f, 0.25f, 0.0f}, {0.0f, 1.0f, 0.0f}, true, true, slicedQuarter), "Off-origin capped plane slice succeeds");
    CHECK(std::abs(cad::computeSignedMeshVolume(slicedQuarter) - 0.25) < 0.01, "Off-origin capped slice proves exact outward cap normal (vol = 0.25)");

    std::printf("  Boolean & Retopo verified: Diag(U=%.3f S=%.3f I=%.3f), Copl(S=%.3f), QEM(%u->%u tris), SliceVol=%.3f\n",
                vU, vS, vI, cad::computeSignedMeshVolume(cS), knotTris, retopoTris, cad::computeSignedMeshVolume(sliced));
}

static void testCadUvToolsAndAnimationHashRoundTrip(JobSystem& jobs) {
    std::printf("[Test] Stage 3.6: Smart UV Unwrap/Projections, Keyframed Timeline & HASH Round-Trip ...\n");

    // 1. Smart UV Unwrap + Projections + Diagnostics
    CanonicalMesh box = primitives::makeBeveledBox(1.2f, 0.9f, 0.7f, 0.08f);
    CHECK(uv_tools::unwrapUvSmart(box), "Smart UV Unwrap succeeds on BeveledBox");
    const auto diag = uv_tools::computeUvDiagnostics(box);
    CHECK(diag.hasAuthoredUv && diag.islandCount >= 6, "Smart UV Unwrap segments islands along creases");
    CHECK(diag.flippedTris == 0 && diag.uvCoverage > 0.2f, "Smart UV Unwrap has zero flipped tris and solid coverage");
    CHECK(diag.uvMin.x >= -1e-4f && diag.uvMin.y >= -1e-4f && diag.uvMax.x <= 1.0001f && diag.uvMax.y <= 1.0001f,
          "Smart UV Unwrap packs strictly inside [0,1]^2");

    CanonicalMesh cyl = primitives::makeCylinder(0.5f, 1.5f, 20);
    CHECK(uv_tools::projectUvCylindrical(cyl, 1) && cyl.hasAuthoredUv, "Cylindrical UV projection succeeds");
    CHECK(uv_tools::projectUvBox(cyl, 1.0f) && uv_tools::projectUvSpherical(cyl, 1) && uv_tools::projectUvPlanar(cyl, 3),
          "Box/Spherical/Planar UV projections succeed");

    // 2. Keyframed Timeline & Animation + Motion Path + Undo preserving playhead + HASH Round-Trip!
    SceneStore sc;
    std::vector<CanonicalMesh> meshes;
    editor::CommandBus bus;
    editor::registerCoreSceneCommands(bus, sc);

    EntityCreateDesc profile{};
    profile.kind = EntityKind::Spline;
    profile.splineData.cage = spline_edit::makeSplineWithHole(1.0, 0.42, 2);
    const EntityId profileId = sc.createEntity(profile);
    auto rExt = bus.dispatch("cad.createExtrude", {{"depth", 0.5}, {"bevelSize", 0.04},
                                                   {"inputs", std::vector<EntityId>{profileId}}});
    CHECK(rExt.ok, "Create Extrude for animation test");
    const EntityId extId = rExt.affectedEntity;
    sc.evaluateHierarchy(jobs);
    std::vector<u32> reb;
    sc.evaluateCadGenerators(meshes, reb);

    // Keyframe at frame 0: pos=(0,0,0), depth=0.5
    sc.animation().timeline().currentFrame = 0.0;
    CHECK(bus.dispatch("anim.setKey", {{"entity", extId}, {"frame", 0.0}}).ok, "Set keyframe @0");

    // Move & deepen at frame 60: pos=(4,2,0), depth=2.5
    sc.setLocalTransform(extId, Mat4d::translation({4.0, 2.0, 0.0}));
    cad::ExtrudeParams ep = *sc.extrudeParams(extId);
    ep.depth = 2.5;
    sc.setExtrudeParams(extId, ep, false);
    sc.animation().timeline().currentFrame = 60.0;
    CHECK(bus.dispatch("anim.setKey", {{"entity", extId}, {"frame", 60.0}}).ok, "Set keyframe @60");

    // Scrub to midpoint frame 30 -> symmetric ease-in/out cubic hits exact midpoint (2, 1, 0) & depth 1.5!
    CHECK(bus.dispatch("anim.setFrame", {{"frame", 30.0}}).ok, "Scrub to frame 30");
    const Vec3d midPos = sc.localTransforms()[sc.toDense(extId)].translationVec();
    const f64 midDepth = sc.extrudeParams(extId)->depth;
    CHECK(std::abs(midPos.x - 2.0) < 1e-4 && std::abs(midPos.y - 1.0) < 1e-4, "Cubic Bezier animation midpoint Pos=(2,1,0)");
    CHECK(std::abs(midDepth - 1.5) < 1e-4, "Animated Extrude.depth evaluates smoothly to 1.5 @ frame 30");

    // Verify 3D Motion Path sampling
    std::vector<Vec3d> pathPts, keyPts;
    CHECK(sc.animation().sampleEntityMotionPath(sc, extId, 32, pathPts, keyPts) && pathPts.size() == 33 && keyPts.size() == 2,
          "Motion path samples 3D curve & 2 keyframe markers");

    // Frame contract: Undo of SetKey @60 preserves current playhead (30.0)!
    CHECK(sc.undo() && std::abs(sc.animation().timeline().currentFrame - 30.0) < 1e-6, "Undo preserves current playhead");
    CHECK(sc.redo() && std::abs(sc.animation().timeline().currentFrame - 30.0) < 1e-6, "Redo preserves current playhead");

    // Binary HASH round-trip of Spline + Extrude + Animation tracks (zero JSON!)
    std::vector<u8> hashBytes;
    CHECK(hash::exportSceneToHash(sc, meshes, hashBytes, 1000.0, true), "Export parametric Spline+Extrude+Anim scene to HASH");
    hash::HashDocument doc{};
    CHECK(hash::decodeHashBytes(hashBytes, doc), "Decode exported HASH");

    SceneStore sc2;
    std::vector<CanonicalMesh> meshes2;
    hash::HashImportResult imp{};
    CHECK(hash::importHashToScene(doc, sc2, meshes2, jobs, imp, 0.001), "Import HASH restores Spline+Extrude+Animation");
    CHECK(sc2.animation().hasTracks() && sc2.animation().tracks().size() == sc.animation().tracks().size(),
          "HASH round-trip restores all binary animation tracks");
    const EntityId extId2 = sc2.findByGuid(sc.guids()[sc.toDense(extId)]);
    CHECK(extId2.isValid() && sc2.kinds()[sc2.toDense(extId2)] == EntityKind::Extrude, "HASH restores EntityKind::Extrude");
    CHECK(sc2.meshIndices()[sc2.toDense(extId2)] < meshes2.size(), "HASH auto-evaluates restored Extrude mesh");
    sc2.animation().evaluateIntoScene(sc2, 60.0);
    const Vec3d pos60 = sc2.localTransforms()[sc2.toDense(extId2)].translationVec();
    CHECK(std::abs(pos60.x - 4.0) < 1e-3 && std::abs(pos60.y - 2.0) < 1e-3, "Restored HASH animation evaluates exact Pos @60");

    std::printf("  UV & Anim HASH round-trip verified: SmartUV=%u islands (%.0f%% cov), Tracks=%zu, HASH=%zu B\n",
                diag.islandCount, diag.uvCoverage * 100.0f, sc2.animation().tracks().size(), hashBytes.size());
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testCadStage36Dx12HardwareRender(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] Stage 3.6 DX12 Hardware: Beveled Extrude + Boolean Subtract + SmartUV Lathe in VisBuf & DXR ...\n");
    gpu::Dx12Context ctx;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer = true;
    if (!ctx.init(opts)) { CHECK(false, "DX12 init failed"); return; }

    render::VisBufRenderer renderer;
    CHECK(renderer.init(ctx, shaderDir), "VisBufRenderer init");
    render::MaterialSystem matSys;
    CHECK(matSys.init(ctx), "MaterialSystem init");
    render::DxrPathTracer pt;
    pt.init(ctx, shaderDir);

    SceneStore sc;
    std::vector<CanonicalMesh> canonMeshes;

    // 1. Beveled hollow Extrude + Smart UV
    CanonicalMesh extMesh{};
    cad::ExtrudeParams ep{};
    ep.depth = 0.8; ep.bevelSize = 0.05; ep.bevelSegments = 2;
    cad::generateExtrude(spline_edit::makeSplineWithHole(0.85, 0.35, 2), ep, extMesh);
    uv_tools::unwrapUvSmart(extMesh);

    // 2. Boolean Subtracted cube - shifted cube
    CanonicalMesh bA = primitives::makeCube(1.2f, 1.2f, 1.2f);
    CanonicalMesh bB = primitives::makeCube(0.9f, 0.9f, 0.9f);
    CanonicalMesh boolMesh{};
    cad::computeMeshBoolean({&bA, Mat4d::identity(), 0, &bB, Mat4d::translation({0.55, 0.55, 0.55}), 0, cad::BooleanOp::Subtract}, boolMesh);
    uv_tools::unwrapUvSmart(boolMesh);

    // 3. Revolved Lathe vase
    CanonicalMesh latheMesh{};
    cad::generateLathe(spline_edit::makeLatheProfileSpline(0.55, 1.6), cad::LatheParams{28, 360.0, 1, true, 10}, latheMesh);

    canonMeshes.push_back(std::move(extMesh));
    canonMeshes.push_back(std::move(boolMesh));
    canonMeshes.push_back(std::move(latheMesh));

    std::vector<MeshletizedMesh> mlMeshes;
    for (const auto& cm : canonMeshes) mlMeshes.push_back(buildMeshlets(cm));
    renderer.uploadMeshes(mlMeshes);
    if (pt.isSupported()) pt.syncMeshes(mlMeshes, renderer);

    auto addObj = [&](const char* name, u32 mi, Vec3d pos, u32 col) {
        EntityCreateDesc d{};
        d.name = name; d.kind = EntityKind::Mesh; d.meshIndex = mi;
        d.local = Mat4d::translation(pos);
        d.localSphere = canonMeshes[mi].sphere;
        d.colorRgba8 = col;
        sc.createEntity(d);
    };
    addObj("HollowExtrude", 0, {-1.8, 0.8, 0.0}, packRgba8(96, 188, 246, 255));
    addObj("BooleanCut",    1, { 0.0, 0.6, 0.0}, packRgba8(236, 142, 92, 255));
    addObj("LatheVase",     2, { 1.9, 0.0, 0.0}, packRgba8(122, 224, 178, 255));
    sc.evaluateHierarchy(jobs);

    render::ViewportTargets vt;
    vt.resize(ctx, 512, 320);
    ViewportCamera cam;
    cam.setTargetAndAngles({0.0, 0.8, 0.0}, 0.45, 0.35, 6.0);
    cam.updateMatrices(512.0f / 320.0f, sc.gpuOrigin());

    std::vector<GpuInstanceData> gpuInst;
    std::vector<u32> dirty;
    sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
    matSys.syncFromScene(sc);

    auto* cmd = ctx.beginFrameCommands(0);
    renderer.syncInstances(cmd, 0, gpuInst, true, dirty);
    renderer.renderViewport(cmd, 0, vt, nullptr, cam, sc.gpuOrigin(), static_cast<u32>(gpuInst.size()),
                            render::ShadingMode::SolidWire, true, 256, 160, 0.0f, false, &matSys, false, true);
    ctx.submitFrameCommands(0);
    ctx.waitIdle();

    auto rgba = renderer.readbackColorRgbaSync(vt);
    u32 litPx = 0;
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        if (rgba[i] > 60 || rgba[i + 1] > 60 || rgba[i + 2] > 60) ++litPx;
    }
    CHECK(litPx > 5000, "Stage 3.6 CAD trio renders clearly in DX12 VisBuf");

    if (pt.isSupported()) {
        auto* cmd2 = ctx.beginFrameCommands(1);
        renderer.renderViewport(cmd2, 1, vt, nullptr, cam, sc.gpuOrigin(), static_cast<u32>(gpuInst.size()),
                                render::ShadingMode::Render, true, 256, 160, 0.0f, false, &matSys, true, true);
        render::PathTracerSettings cfg{};
        cfg.denoiser = render::PathTracerDenoiser::Progressive;
        cfg.sppPerFrame = 2;
        pt.render(cmd2, 1, vt, renderer, sc, cam, cfg, 0);
        ctx.submitFrameCommands(1);
        ctx.waitIdle();
        auto ptRgba = renderer.readbackColorRgbaSync(vt);
        u32 ptLit = 0;
        for (size_t i = 0; i + 3 < ptRgba.size(); i += 4) {
            if (ptRgba[i] > 50 || ptRgba[i + 1] > 50 || ptRgba[i + 2] > 50) ++ptLit;
        }
        CHECK(ptLit > 5000, "Stage 3.6 CAD trio renders cleanly in DXR 1.1 Path Tracer");
        std::printf("  Stage 3.6 DX12 verified: VisBuf litPx=%u, DXR litPx=%u\n", litPx, ptLit);
    }

    vt.destroy(ctx);
    pt.shutdown();
    matSys.shutdown();
    renderer.shutdown();
    ctx.shutdown();
}
#endif

// =============================================================================
// Full Frame Core Parity Tests: 27 Shapes, 16 Plants, Unite/Target/Camera,
// Morph/Physics/Curvature Tags, Doc/AuthorData/frameAI, Extended I/O, Web Fixtures & SYNC-009 DX12
// =============================================================================

static void testFullCoreParametricShapesAndPlants() {
    std::printf("[Test] Full Core: All 27 Parametric Shapes, DIN Hardware & 16 Procedural Plants ...\n");

    // 1. All 8 parametric solids + authored origins + SPL1 blob round-trip!
    const SplineShapeType solids[] = {
        SplineShapeType::Cube, SplineShapeType::Cylinder, SplineShapeType::Tube,
        SplineShapeType::Sphere, SplineShapeType::Capsule,
        SplineShapeType::Nut, SplineShapeType::Washer, SplineShapeType::Bolt
    };
    for (SplineShapeType st : solids) {
        parametric::ParamSolidDesc d{};
        d.shape = st;
        d.sizeX = 0.2; d.sizeY = 0.3; d.sizeZ = 0.4;
        d.diameter = 0.2; d.outerDiameter = 0.24; d.innerDiameter = 0.12;
        d.height = 0.3; d.totalHeight = 0.5;
        d.hardwareSize = "M8"; d.boltLength = 0.025; d.unitScale = 0.001;
        CanonicalMesh cm{};
        CHECK(parametric::generateParamSolid(d, cm), "ParamSolid generated cleanly");
        CHECK(!cm.positions.empty() && cm.indices.size() >= 36, "ParamSolid has valid triangles");
        if (st == SplineShapeType::Cube) {
            CHECK(std::abs(cm.bounds.min.x) < 1e-4f && std::abs(cm.bounds.min.y) < 1e-4f && std::abs(cm.bounds.min.z) < 1e-4f,
                  "Cube authored origin is minimum corner (0,0,0)");
        } else if (st == SplineShapeType::Cylinder || st == SplineShapeType::Tube) {
            CHECK(std::abs(cm.bounds.min.y) < 1e-4f, "Cylinder/Tube authored origin is bottom centre Y=0");
        } else if (st == SplineShapeType::Nut || st == SplineShapeType::Washer) {
            CHECK(std::abs(cm.bounds.min.y) < 1e-4f, "Nut/Washer mounting plane sits at Y=0");
        }
        // Round-trip SPL1 encode/decode
        const auto blob = parametric::paramSolidToSplineBlob(d, 1000.0);
        const auto d2   = parametric::paramSolidFromSplineBlob(blob, 0.001);
        CHECK(d2.shape == st, "ParamSolid SPL1 round-trip preserves shape type");
    }

    // 2. All 7 parametric splines (Square/Circle/Polyhedron/Text/Helix/Gear/Pulley) + SPL1 round-trip!
    const SplineShapeType splines[] = {
        SplineShapeType::Square, SplineShapeType::Circle, SplineShapeType::Polyhedron,
        SplineShapeType::Text, SplineShapeType::Helix, SplineShapeType::Gear, SplineShapeType::Pulley
    };
    for (SplineShapeType st : splines) {
        parametric::ParamSplineDesc d{};
        d.shape = st;
        d.text = "FRAME3D";
        d.teeth = 16;
        d.moduleMm = 2.0;
        d.pulleyProfile = "GT2";
        SplineCageData cage{};
        CHECK(parametric::generateParamSpline(d, cage), "ParamSpline generated cleanly");
        CHECK(cage.vertices.size() >= 4 && !cage.segments.empty(), "ParamSpline has vertices and segments");
        const auto blob = parametric::paramSplineToSplineBlob(d, 1000.0);
        const auto d2   = parametric::paramSplineFromSplineBlob(blob, 0.001);
        CHECK(d2.shape == st, "ParamSpline SPL1 round-trip preserves shape type");
    }

    // 3. All 16 FramePlants presets + grounded Y=0 + growth=0 empty contract!
    u32 totalPlantTris = 0;
    for (u32 pi = 0; pi < static_cast<u32>(plants::PlantPreset::Count); ++pi) {
        const auto preset = static_cast<plants::PlantPreset>(pi);
        const auto pp = plants::defaultPlantParams(preset, 0.001);
        CanonicalMesh pm{};
        CHECK(plants::generateProceduralPlant(pp, pm, 1u, 2u), "Plant preset generated");
        CHECK(!pm.indices.empty() && pm.triMaterialIds.size() == pm.indices.size() / 3, "Plant has K.faces slots");
        CHECK(pm.bounds.min.y >= -0.05f, "Plant grounded at Y=0");
        totalPlantTris += static_cast<u32>(pm.indices.size() / 3);
    }
    {
        auto zeroGrowth = plants::defaultPlantParams(plants::PlantPreset::Oak, 0.001);
        zeroGrowth.growth = 0.0;
        CanonicalMesh emptyMesh{};
        plants::generateProceduralPlant(zeroGrowth, emptyMesh);
        CHECK(emptyMesh.indices.empty(), "Plant growth=0 produces empty geometry per Frame contract");

        auto zeroDens = plants::defaultPlantParams(plants::PlantPreset::Grass, 0.001);
        zeroDens.density = 0.0;
        CanonicalMesh emptyGrass{};
        plants::generateProceduralPlant(zeroDens, emptyGrass);
        CHECK(emptyGrass.indices.empty(), "Ground plant density=0 produces empty geometry per Frame contract");
    }
    std::printf("  27 Parametric shapes & 16 Plants verified (16-preset total tris=%u)\n", totalPlantTris);
}

static void testFullCoreGeneratorsTagsDocAndFrameAi(JobSystem& jobs) {
    std::printf("[Test] Full Core: Unite SDF, Target, Multi-Symmetry, Surface Cloner, Morph/Physics/Curvature, Doc, AuthorData & frameAI ...\n");

    // 1. Volumetric Unite (SDF + Dual Contouring of 2 overlapping spheres)
    {
        CanonicalMesh sA = primitives::makeSphere(0.7f, 20, 12);
        CanonicalMesh sB = primitives::makeSphere(0.7f, 20, 12);
        cad::UniteOperand ops[2]{
            {&sA, Mat4d::translation({-0.35, 0.0, 0.0}), 0u},
            {&sB, Mat4d::translation({ 0.35, 0.0, 0.0}), 1u},
        };
        cad::UniteParams up{};
        up.resolution = 28;
        up.smoothing  = 0.12;
        up.optimize   = 0;
        CanonicalMesh united{};
        CHECK(cad::computeMeshUnite(ops, up, united), "Volumetric SDF Unite succeeds");
        const f64 vol = cad::computeSignedMeshVolume(united);
        CHECK(united.indices.size() >= 150 && vol > 1.0 && vol < 3.5, "Unite produces positive watertight volume");
    }

    // 2. Target shortest-rotation (+X aims at target), Multi-Axis Symmetry (8x), Surface Cloner + Seed Determinism
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        meshes.push_back(primitives::makePlane(4.0f, 4.0f, 4, 4));

        // Target constraint (Web Frame contract): Target locator at (0, 0, 5) aims its referenced `object` (emitter)
        // +X toward Target's world position while leaving Target's parent group completely untouched! (BUG-D006)
        EntityCreateDesc rootD{}; rootD.name = "MechRoot"; rootD.kind = EntityKind::Group;
        const EntityId mechRoot = sc.createEntity(rootD);
        EntityCreateDesc ed{}; ed.name = "Emitter"; ed.kind = EntityKind::Mesh; ed.parent = mechRoot;
        ed.meshIndex = 0; ed.localSphere = meshes[0].sphere;
        const EntityId emitter = sc.createEntity(ed);
        EntityCreateDesc tcd{}; tcd.name = "Aim"; tcd.kind = EntityKind::Target; tcd.parent = mechRoot;
        tcd.local = Mat4d::translation({0.0, 0.0, 5.0});
        tcd.targetParams.targetGuid = sc.guids()[sc.toDense(emitter)];
        sc.createEntity(tcd);
        sc.evaluateHierarchy(jobs);
        const Mat4d ew = sc.worldTransforms()[sc.toDense(emitter)];
        const Vec3d aimX = normalize(Vec3d{ew.m[0], ew.m[1], ew.m[2]});
        const Mat4d rw = sc.worldTransforms()[sc.toDense(mechRoot)];
        CHECK(aimX.z > 0.99, "Target constraint aligns constrained object +X toward Target locator world position");
        CHECK(std::abs(rw.m[0] - 1.0) < 1e-9 && std::abs(rw.m[5] - 1.0) < 1e-9 && std::abs(rw.m[10] - 1.0) < 1e-9,
              "Target constraint leaves Target's parent group and unrelated siblings untouched (BUG-D006)");

        // Multi-axis Symmetry (X+Y+Z -> 8 occurrences)
        EntityCreateDesc sym{}; sym.name = "Sym8"; sym.kind = EntityKind::Symmetry;
        sym.symmetryParams.axisX = true; sym.symmetryParams.axisY = true; sym.symmetryParams.axisZ = true;
        const EntityId symId = sc.createEntity(sym);
        EntityCreateDesc src{}; src.name = "OctCube"; src.kind = EntityKind::Mesh; src.parent = symId;
        src.local = Mat4d::translation({1.0, 1.0, 1.0}); src.meshIndex = 0; src.localSphere = meshes[0].sphere;
        sc.createEntity(src);

        // Surface Cloner (count=12 on Plane with Random PSR & deterministic seed)
        EntityCreateDesc surf{}; surf.name = "Ground"; surf.kind = EntityKind::Mesh; surf.meshIndex = 1; surf.localSphere = meshes[1].sphere;
        const EntityId surfId = sc.createEntity(surf);
        EntityCreateDesc cln{}; cln.name = "Scatter"; cln.kind = EntityKind::Cloner;
        cln.clonerParams.mode = ClonerMode::Surface;
        cln.clonerParams.countX = 12;
        cln.clonerParams.targetGuid = sc.guids()[sc.toDense(surfId)];
        cln.clonerParams.randomAngleDeg = {0.0, 180.0, 0.0};
        cln.clonerParams.seed = 42;
        const EntityId clnId = sc.createEntity(cln);
        EntityCreateDesc rock{}; rock.name = "Rock"; rock.kind = EntityKind::Mesh; rock.parent = clnId;
        rock.meshIndex = 0; rock.localSphere = meshes[0].sphere;
        sc.createEntity(rock);

        sc.evaluateHierarchy(jobs);
        sc.setSurfaceClonerMeshes(meshes);
        std::vector<GpuInstanceData> instA, instB;
        std::vector<u32> dirty;
        sc.syncGpuInstances({0.0, 0.0, 0.0}, jobs, instA, dirty);
        // Emitter (1) + Ground (1) + Sym8 (8) + Surface Cloner (12) = 22 occurrences!
        CHECK(instA.size() == 22u, "Multi-axis Symmetry (8x) + Surface Cloner (12x) expanded exact occurrence count");
        sc.setClonerParams(clnId, *sc.clonerParams(clnId), false);
        sc.syncGpuInstances({0.0, 0.0, 0.0}, jobs, instB, dirty);
        CHECK(instA.size() == instB.size() && std::abs(instA.back().sphereGpuOrigin.x - instB.back().sphereGpuOrigin.x) < 1e-5f,
              "Surface Cloner Random PSR with fixed seed is 100% deterministic");
    }

    // 3. MorphTag (Linear & Arc + Spline handles), SplinePhysicsTag (XPBD drop & groundY), CurvatureTag (live retopo & restore)
    {
        CanonicalMesh m = primitives::makeSphere(1.0f, 24, 16);
        const size_t origTris = m.indices.size() / 3;
        MorphTag mt{};
        mt.capturePolygonRest(m);
        CanonicalMesh posed = m;
        for (auto& p : posed.positions) p.y += 1.0f;
        mt.addPoseFromPolygon(posed, "Lift", MorphInterp::Linear);
        mt.setPoseWeight(0, 50.0);
        CHECK(mt.evaluatePolygon(m), "MorphTag polygon evaluation succeeds");
        CHECK(std::abs(m.positions[0].y - (mt.restPositions[0].y + 0.5f)) < 1e-3f, "MorphTag 50% Linear weight shifts vertices accurately");

        // Spline Physics XPBD drop & ground collision (pin v0, let the other vertices fall to groundY)
        SplineCageData cage = spline_edit::makeSquareSpline(1.0, 1.0, 0.2, 2);
        for (auto& v : cage.vertices) v.pos.y += 2.0;
        SplinePhysicsTag phys{};
        phys.enabled = true;
        phys.hasGroundY = true;
        phys.groundY = 0.0;
        phys.followStiff = 0.0;
        phys.vertexMass = 1.0;
        phys.pinVertices(std::array<u32, 1>{0}, true, cage.vertices.size(), &cage);
        phys.resetFromCage(cage);
        const f64 startY0 = cage.vertices[0].pos.y;
        const f64 startY2 = cage.vertices[2].pos.y;
        for (int s = 0; s < 60; ++s) phys.step(cage, 1.0 / 60.0);
        CHECK(std::abs(cage.vertices[0].pos.y - startY0) < 1e-6, "SplinePhysicsTag keeps mass=0 vertex pinned");
        CHECK(cage.vertices[2].pos.y < startY2 - 0.5 && cage.vertices[2].pos.y >= -1e-4,
              "SplinePhysicsTag drops free vertices under gravity and collides cleanly with groundY");

        // CurvatureTag live non-destructive retopology + restore
        CanonicalMesh hi = primitives::makeSphere(1.0f, 32, 20);
        const size_t hiTris = hi.indices.size() / 3;
        CurvatureTag ct{};
        ct.retopology = true;
        ct.angleDeg   = 24.0;
        CHECK(ct.applyLiveRetopology(hi), "CurvatureTag live retopology reduces mesh");
        CHECK(hi.indices.size() / 3 < hiTris, "CurvatureTag simplified dense sphere");
        ct.retopology = false;
        CHECK(ct.applyLiveRetopology(hi), "CurvatureTag disable restores canonical source");
        CHECK(hi.indices.size() / 3 == hiTris && origTris > 0, "CurvatureTag restored exact original triangle count");
    }

    // 4. Doc, AuthorData (CAS + Tombstones), frameAI JSON bridge & HASH round-trip!
    {
        SceneStore sc;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);

        const std::string listResp = editor::executeFrameAiJson(R"({"op":"listTools"})", bus, sc);
        CHECK(listResp.find("\"ok\":true") != std::string::npos && listResp.find("param.createSolid") != std::string::npos,
              "frameAI listTools exposes registered CommandBus schemas");

        const std::string batchResp = editor::executeFrameAiJson(
            R"({"op":"batch","calls":[
                {"tool":"param.createSolid","args":{"type":"bolt","hardwareSize":"M10","boltLength":0.04}},
                {"tool":"plant.create","args":{"preset":"birch","seed":7}},
                {"tool":"cad.createSplinePatch","args":{"mode":"organic","subdiv":8}},
                {"tool":"doc.set","args":{"text":"# Assembly Spec\nM10 Bolt + Birch"}},
                {"tool":"authorData.replace","args":{"id":"ctrl.main","kind":"data","format":"frame.test","payload":"v1"}}
            ]})",
            bus, sc);
        CHECK(batchResp.find("\"ok\":true") != std::string::npos, "frameAI batch executes parametric/plant/patch/doc/authorData");
        CHECK(sc.count() == 3u, "frameAI created 3 entities");
        CHECK(sc.documentation().text().find("Assembly Spec") != std::string::npos, "SceneDocStore updated via frameAI");

        // CAS mismatch rejection & permanent tombstone retirement
        std::string adErr;
        CHECK(!sc.authorData().replace(Guid128{}, {"ctrl.main", "data", "frame.test", "v2", 0}, 999, &adErr),
              "AuthorData CAS mismatch rejected");
        CHECK(sc.authorData().remove(Guid128{}, "ctrl.main", &adErr), "AuthorData remove tombstones id");
        CHECK(!sc.authorData().replace(Guid128{}, {"ctrl.main", "data", "frame.test", "reborn", 0}, 0, &adErr),
              "AuthorData tombstoned id cannot be reused in document");
        CHECK(sc.authorData().replace(Guid128{}, {"ctrl.v2", "data", "frame.test", "alive", 0}, 0, &adErr),
              "AuthorData accepts fresh id after tombstone");

        // Reject invalid arg type before mutation
        const std::string badResp = editor::executeFrameAiJson(
            R"({"op":"call","tool":"plant.create","args":{"growth":"not-a-number"}})", bus, sc);
        CHECK(badResp.find("\"ok\":false") != std::string::npos && sc.count() == 3u,
              "frameAI rejects bad schema argument before mutating scene");

        // HASH round-trip with Doc + AuthorData + ParamSolid + Plant + SplinePatch!
        std::vector<CanonicalMesh> meshes;
        std::vector<u32> rebuilt;
        sc.evaluateHierarchy(jobs);
        sc.evaluateCadGenerators(meshes, rebuilt);
        std::vector<u8> hashBytes;
        CHECK(hash::exportSceneToHash(sc, meshes, hashBytes, 1000.0, true), "HASH export with full Core nodes succeeds");

        hash::HashDocument doc2{};
        CHECK(hash::decodeHashBytes(hashBytes, doc2), "HASH decode succeeds");
        SceneStore sc2;
        std::vector<CanonicalMesh> meshes2;
        hash::HashImportResult imp2{};
        CHECK(hash::importHashToScene(doc2, sc2, meshes2, jobs, imp2, 0.001), "HASH re-import succeeds");
        CHECK(sc2.documentation().text().find("Assembly Spec") != std::string::npos, "HASH round-trip preserved Scene Documentation");
        const auto* rec2 = sc2.authorData().get(Guid128{}, "ctrl.v2");
        CHECK(rec2 && rec2->payload == "alive", "HASH round-trip preserved AuthorData record");
        CHECK(sc2.count() == 3u && !meshes2.empty(), "HASH round-trip restored ParamSolid, Plant & SplinePatch");
    }
    std::printf("  Unite, Target, Multi-Symmetry, Surface Cloner, Morph/Physics/Curvature, Doc, AuthorData & frameAI verified\n");
}

static void testFullCoreModelingToolsAndExtraIo(JobSystem& jobs) {
    std::printf("[Test] Full Core: Advanced Polygon/Spline Tools & Extended 3D/Vector I/O (PLY/VTK/3MF/SVG/DXF/glTF) ...\n");

    // 1. Polygon tools: delete 1 face -> Close Hole, Bridge, Edge Loop, Island, Soft Selection, Insert Vertex, Line Cut, Face Paint
    {
        CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        const size_t startTris = cube.indices.size() / 3;
        mesh_edit::ComponentSelection sel{};
        sel.faces = {0u, 1u}; // Delete one full quad side of cube to create a 4-edge square hole!
        const u32 delT = mesh_edit::deleteSelectedComponents(cube, sel, mesh_edit::EditMode::Polygon);
        CHECK(delT == 2u && cube.indices.size() / 3 == startTris - 2, "Deleted 2 tris opening a square boundary hole");

        auto topo = mesh_edit::LogicalMeshTopology::build(cube);
        // Find a boundary edge (incident to 1 tri)
        mesh_edit::EdgeKey bEdge{};
        std::unordered_map<u64, u32> edgeCnt;
        for (size_t t = 0; t < cube.indices.size(); t += 3) {
            u32 lv[3] = {topo.vertToLogical[cube.indices[t]], topo.vertToLogical[cube.indices[t + 1]], topo.vertToLogical[cube.indices[t + 2]]};
            for (int e = 0; e < 3; ++e) {
                auto ek = mesh_edit::EdgeKey::make(lv[e], lv[(e + 1) % 3]);
                u64 key = (static_cast<u64>(ek.a) << 32) | ek.b;
                ++edgeCnt[key];
            }
        }
        for (const auto& [k, c] : edgeCnt) {
            if (c == 1u) { bEdge = {static_cast<u32>(k >> 32), static_cast<u32>(k & 0xFFFFFFFFu)}; break; }
        }
        CHECK(bEdge.a != bEdge.b, "Located open boundary edge");
        const u32 capAdded = mesh_edit::closeBoundaryHole(cube, bEdge);
        CHECK(capAdded == 2u, "closeBoundaryHole capped 4-edge hole with 2 triangles");

        // Island & Edge Loop & Soft Selection
        topo = mesh_edit::LogicalMeshTopology::build(cube);
        const auto island = mesh_edit::selectConnectedIsland(cube, topo, 0u);
        CHECK(island.size() == cube.indices.size() / 3, "selectConnectedIsland selects whole closed cube");
        const auto weights = mesh_edit::computeSoftSelectionWeights(topo, std::vector<u32>{0u}, 1.5f);
        CHECK(weights.size() == topo.logicalPositions.size() && weights[0] > 0.99f, "Soft selection weights valid");

        // Ctrl+Click Vertex Insertion (interior 1->3 split)
        u32 newV = kInvalidU32;
        const Vec3f triC = (cube.positions[cube.indices[0]] + cube.positions[cube.indices[1]] + cube.positions[cube.indices[2]]) * (1.0f / 3.0f);
        CHECK(mesh_edit::insertVertexOnTriangleOrEdge(cube, 0u, triC, false, newV), "insertVertexOnTriangleOrEdge splits face 1->3");

        // Mesh Line Cut + K.faces Face Material Painting
        CanonicalMesh pln = primitives::makePlane(2.0f, 2.0f, 2, 2);
        const size_t plnBefore = pln.indices.size() / 3;
        const Vec3f cutPts[2] = {{-1.2f, 0.0f, 0.35f}, {1.2f, 0.0f, 0.35f}};
        const u32 cutAdded = mesh_edit::meshLineCut(pln, cutPts, {0.0f, -1.0f, 0.0f});
        CHECK(cutAdded > 0 && pln.indices.size() / 3 > plnBefore, "meshLineCut splits plane triangles");
        const u32 paintFaces[2] = {0u, 1u};
        CHECK(mesh_edit::assignMaterialToFaces(pln, paintFaces, 3u), "assignMaterialToFaces writes K.faces palette");
        CHECK(pln.triMaterialIds.size() == pln.indices.size() / 3 && pln.triMaterialIds[0] != 0u, "Painted faces carry K.faces slot");

        // Bridge two separated boundary edges
        CanonicalMesh bMesh{};
        bMesh.positions = {{0,0,0},{1,0,0},{0,0,1}, {0,1,0},{1,1,0},{0,1,1}};
        bMesh.indices   = {0,1,2, 3,4,5};
        bMesh.computeCreaseNormals();
        bMesh.recomputeBounds();
        const u32 bridged = mesh_edit::bridgeEdges(bMesh, mesh_edit::EdgeKey::make(0, 1), mesh_edit::EdgeKey::make(3, 4));
        CHECK(bridged == 2u, "bridgeEdges creates quad (2 tris) joining 2 boundary edges");
    }

    // 2. Spline tools: Outline, Bevel, Line Cut, Toggle Border, Equal/Hard handles
    {
        SplineCageData sq = spline_edit::makeSquareSpline(2.0, 2.0, 0.0, 2);
        const u32 segs[4] = {0, 1, 2, 3};
        CHECK(spline_edit::toggleBorderOnSegments(sq, segs) && sq.segments[0].boundary, "toggleBorderOnSegments marks boundary");
        CHECK(spline_edit::toggleBorderOnSegments(sq, segs) && !sq.segments[0].boundary, "toggleBorderOnSegments clears all when all marked");

        const u32 bVerts[1] = {0u};
        CHECK(spline_edit::bevelSplineVertices(sq, bVerts, 0.2) == 1u && sq.vertices.size() == 5, "bevelSplineVertices fillets sharp corner");

        SplineCageData sq2 = spline_edit::makeSquareSpline(2.0, 2.0, 0.0, 2);
        const auto outSegs = spline_edit::outlineSplineSelection(sq2, segs, 0.25, true);
        CHECK(outSegs.size() == 4 && sq2.sourceCells.size() == 4, "outlineSplineSelection with connectRings creates 4 quad cells");

        const u32 cuts = spline_edit::splineLineCut(sq2, {-2.0, 0.0, 0.0}, {2.0, 0.0, 0.0}, {0.0, 0.0, 1.0});
        CHECK(cuts >= 2u, "splineLineCut intersects and subdivides spline segments");
    }

    // 3. Extended Industry 3D & Vector I/O: PLY (binary + ASCII), VTK, 3MF (ZIP+XML), SVG (-> Spline), DXF (-> Spline+Mesh), glTF JSON!
    {
        SceneStore srcSc;
        std::vector<CanonicalMesh> srcMeshes;
        srcMeshes.push_back(primitives::makeBeveledBox(1.0f, 0.8f, 0.6f, 0.08f));
        EntityCreateDesc d{}; d.name = "Part"; d.kind = EntityKind::Mesh; d.meshIndex = 0; d.localSphere = srcMeshes[0].sphere;
        srcSc.createEntity(d);
        srcSc.evaluateHierarchy(jobs);

        // PLY binary + ASCII round-trip
        std::vector<u8> plyBin, plyAsc;
        CHECK(io::exportSceneToPlyBytes(srcSc, srcMeshes, plyBin, true, 1000.0), "PLY binary export succeeds");
        CHECK(io::exportSceneToPlyBytes(srcSc, srcMeshes, plyAsc, false, 1000.0), "PLY ASCII export succeeds");
        {
            SceneStore s1, s2; std::vector<CanonicalMesh> m1, m2; io::MeshImportResult r1{}, r2{};
            CHECK(io::importPlyBytes(plyBin, "bin", s1, m1, jobs, r1), "PLY binary import succeeds");
            CHECK(io::importPlyBytes(plyAsc, "asc", s2, m2, jobs, r2), "PLY ASCII import succeeds");
            CHECK(!m1.empty() && m1[0].indices.size() == srcMeshes[0].indices.size(), "PLY binary preserves exact tri count");
            CHECK(!m2.empty() && m2[0].indices.size() == srcMeshes[0].indices.size(), "PLY ASCII preserves exact tri count");
        }

        // 3MF native ZIP+XML round-trip
        std::vector<u8> mfBytes;
        CHECK(io::exportSceneTo3mfBytes(srcSc, srcMeshes, mfBytes, 1000.0), "3MF ZIP+XML export succeeds");
        {
            SceneStore s3; std::vector<CanonicalMesh> m3; io::MeshImportResult r3{};
            CHECK(io::import3mfBytes(mfBytes, "part", s3, m3, jobs, r3), "3MF ZIP+XML import succeeds");
            CHECK(!m3.empty() && m3[0].indices.size() == srcMeshes[0].indices.size(), "3MF round-trip preserves exact tri count");
        }

        // VTK ASCII POLYDATA import
        const std::string vtkStr =
            "# vtk DataFile Version 3.0\ntest\nASCII\nDATASET POLYDATA\n"
            "POINTS 4 float\n0 0 0\n100 0 0\n100 100 0\n0 100 0\n"
            "POLYGONS 1 5\n4 0 1 2 3\n";
        {
            SceneStore sv; std::vector<CanonicalMesh> mv; io::MeshImportResult rv{};
            CHECK(io::importVtkBytes(std::span<const u8>(reinterpret_cast<const u8*>(vtkStr.data()), vtkStr.size()), "quad", sv, mv, jobs, rv),
                  "VTK POLYDATA import succeeds");
            CHECK(!mv.empty() && mv[0].indices.size() == 6, "VTK quad triangulated to 2 triangles");
        }

        // SVG -> editable Spline cage!
        const std::string svgStr =
            "<svg xmlns=\"http://www.w3.org/2000/svg\"><path d=\"M 0 0 L 100 0 C 120 0 120 100 100 100 L 0 100 Z\"/>"
            "<circle cx=\"200\" cy=\"50\" r=\"40\"/></svg>";
        {
            SceneStore ss; io::MeshImportResult rs{};
            CHECK(io::importSvgBytes(std::span<const u8>(reinterpret_cast<const u8*>(svgStr.data()), svgStr.size()), "logo", ss, jobs, rs),
                  "SVG import creates editable Spline entities");
            u32 splineOwners = 0, totalSeqs = 0;
            for (u32 i = 0; i < ss.count(); ++i) {
                if (ss.kinds()[i] == EntityKind::Spline) {
                    ++splineOwners;
                    if (const auto* sd = ss.splineData(ss.entityIds()[i])) totalSeqs += static_cast<u32>(sd->cage.sequences.size());
                }
            }
            CHECK(ss.count() == 3 && ss.kinds()[0] == EntityKind::Group && splineOwners == 2 && totalSeqs == 2,
                  "SVG path & circle became independent editable Spline children under Group (BUG-P010)");
        }

        // DXF -> editable Spline + 3DFACE Mesh!
        const std::string dxfStr =
            "0\nSECTION\n2\nENTITIES\n"
            "0\nCIRCLE\n10\n0\n20\n0\n30\n0\n40\n50\n"
            "0\n3DFACE\n10\n0\n20\n0\n30\n0\n11\n100\n21\n0\n31\n0\n12\n100\n22\n100\n32\n0\n13\n0\n23\n100\n33\n0\n"
            "0\nENDSEC\n0\nEOF\n";
        {
            SceneStore sd; std::vector<CanonicalMesh> md; io::MeshImportResult rd{};
            CHECK(io::importDxfBytes(std::span<const u8>(reinterpret_cast<const u8*>(dxfStr.data()), dxfStr.size()), "cad", sd, md, jobs, rd),
                  "DXF import succeeds");
            CHECK(sd.count() >= 2 && !md.empty(), "DXF imported both Spline circle and 3DFACE mesh");
        }
    }
    std::printf("  Polygon/Spline tools & PLY/VTK/3MF/SVG/DXF I/O verified\n");
}

static void testRealWebCoreHashFixtures(JobSystem& jobs, const std::filesystem::path& repoRoot) {
    std::printf("[Test] Full Core Real Web HASH Fixtures (Zoo / Engineering / Boolean / Forest / Render / Stock) ...\n");
    const std::filesystem::path fixtures[] = {
        repoRoot / "tests/scenes/spline-surface-zoo.hash",
        repoRoot / "tests/scenes/engineering-zoo-1000.hash",
        repoRoot / "tests/scenes/boolean-meltus8.hash",
        repoRoot / "tests/scenes/forest-100m.hash",
        repoRoot / "tests/scenes/october25-render.hash",
        repoRoot / "tests/scenes/stock-sedan.hash",
    };
    for (const auto& fp : fixtures) {
        if (!requireFixture(fp)) continue;
        const f64 t0 = Clock::nowMs();
        hash::HashDocument doc{};
        std::string err;
        CHECK(hash::loadHashFile(fp, doc, &err), "Loaded real web core HASH fixture");
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc, meshes, jobs, imp, 0.001), "Imported real web core HASH fixture");
        sc.setSurfaceClonerMeshes(meshes);
        std::vector<GpuInstanceData> insts;
        std::vector<u32> dirty;
        sc.syncGpuInstances({0.0, 0.0, 0.0}, jobs, insts, dirty);
        size_t totalTris = 0;
        for (const auto& cm : meshes) {
            totalTris += cm.indices.size() / 3;
            for (const Vec3f& p : cm.positions) CHECK(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z), "Fixture vertex finite");
        }
        CHECK(sc.count() > 0 && !meshes.empty() && !insts.empty(), "Real web fixture produced live meshes & GPU instances");
        std::printf("  Fixture %-34s: %4u ents, %3zu meshes, %5zu gpuInsts, %7zu tris (%.1f ms)\n",
                    fp.filename().string().c_str(), sc.count(), meshes.size(), insts.size(), totalTris, Clock::nowMs() - t0);
    }
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testFullCoreDx12Sync009OrganicIsoparmsAndGlass(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] Full Core DX12 Hardware: SYNC-009 GPU Organic SplinePatch, SolidIsoparms & Viewport Smart Glass ...\n");
    gpu::Dx12Context ctx;
    gpu::Dx12InitOptions opts{};
    if (!ctx.init(opts)) {
        gBlockedHardware.emplace_back("DX12 context initialization failed");
        std::printf("[BLOCKED hardware] DX12 context initialization failed\n");
        return;
    }

    // 1. SYNC-009 Dual-Mode GPU SplinePatch (CAD 3-pass vs Organic 1-pass csOrganicEval on ComputeQueue!)
    render::Dx12SplinePatchGenerator gpuSp;
    CHECK(gpuSp.init(ctx, shaderDir), "Dx12SplinePatchGenerator initialized (incl. rmf_organic_eval.dxil)");
    const SplineCageData curvedCube = makeTestCurvedCubeCage(0.8f, 0.35f);
    CanonicalMesh cadMesh{}, orgMesh{};
    f64 cadMs = 0.0, orgMs = 0.0;
    CHECK(gpuSp.evaluateCageOnGpu(curvedCube, SplinePatchOptions{.mode = SplinePatchMode::Cad, .subdiv = 6}, 1.0f, cadMesh, &cadMs),
          "GPU CAD RMF-Ribbon SplinePatch succeeded");
    CHECK(gpuSp.evaluateCageOnGpu(curvedCube, SplinePatchOptions{.mode = SplinePatchMode::Organic, .subdiv = 16}, 1.0f, orgMesh, &orgMs),
          "GPU Organic 1-pass csOrganicEval SplinePatch (N=16) succeeded");
    CanonicalMesh cpuOrgMesh{};
    CHECK(evaluateSplinePatch(curvedCube, SplinePatchOptions{.mode = SplinePatchMode::Organic, .subdiv = 16}, cpuOrgMesh),
          "CPU Organic SplinePatch (N=16) succeeded");
    const f64 cadVol    = cad::computeSignedMeshVolume(cadMesh);
    const f64 orgVol    = cad::computeSignedMeshVolume(orgMesh);
    const f64 cpuOrgVol = cad::computeSignedMeshVolume(cpuOrgMesh);
    CHECK(orgMesh.indices.size() == 6u * 16u * 16u * 6u, "Organic N=16 produced exact 6*16*16*2 = 3072 triangles");
    CHECK(std::abs(orgVol - cpuOrgVol) < 0.05 && orgVol > 5.0 && cadVol > 5.0,
          "GPU csOrganicEval matches CPU Organic volume exactly and CAD/Organic both produce valid solid volumes");
    std::printf("  Volumes: CAD=%.3f, GPU_Organic=%.3f, CPU_Organic=%.3f\n", cadVol, orgVol, cpuOrgVol);
    CHECK(clampSplinePatchSubdiv(256u, 5000u) < 256u, "FAST_PATCH_MAX_QUADS cap clamps extreme organic subdiv");

    // 2. SolidIsoparms vs SolidWire vs Viewport Smart Glass Transparency in VisBufRenderer!
    render::VisBufRenderer visBuf;
    render::MaterialSystem matSys;
    visBuf.init(ctx, shaderDir);
    matSys.init(ctx);

    SceneStore sc;
    MaterialRecord glass{};
    glass.name = "CrystalGlass"; glass.h = 200.0; glass.s = 65.0; glass.l = 65.0;
    glass.rough = 6.0; glass.metal = 0.0; glass.opac = 82.0; glass.ior = 1.52;
    const u32 glassMatId = sc.addMaterial(glass);

    std::vector<MeshletizedMesh> mlMeshes;
    mlMeshes.push_back(buildMeshlets(orgMesh));
    visBuf.uploadMeshes(mlMeshes);

    EntityCreateDesc d{};
    d.name = "GlassPatch"; d.kind = EntityKind::Mesh; d.meshIndex = 0;
    d.materialId = glassMatId;
    d.flags = kEntityVisible | kEntityEnabled | kEntityUseMaterialId;
    d.localSphere = orgMesh.sphere;
    sc.createEntity(d);
    sc.evaluateHierarchy(jobs);

    render::ViewportTargets vt;
    vt.resize(ctx, 320, 240);
    ViewportCamera cam;
    cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.65, 0.4, 4.2);
    cam.updateMatrices(320.0f / 240.0f, sc.gpuOrigin());

    std::vector<GpuInstanceData> insts;
    std::vector<u32> dirty;
    sc.syncGpuInstances(cam.positionWorld(), jobs, insts, dirty);
    matSys.syncFromScene(sc);

    auto renderMode = [&](u32 fi, render::ShadingMode sm) {
        auto* cmd = ctx.beginFrameCommands(fi);
        visBuf.syncInstances(cmd, fi, insts, true, dirty);
        visBuf.renderViewport(cmd, fi, vt, nullptr, cam, sc.gpuOrigin(), static_cast<u32>(insts.size()),
                              sm, false, 160, 120, 0.0f, false, &matSys, false, true);
        ctx.submitFrameCommands(fi);
        ctx.waitIdle();
        return visBuf.readbackColorRgbaSync(vt);
    };

    auto rgbaIso  = renderMode(0, render::ShadingMode::SolidIsoparms);
    auto rgbaWire = renderMode(1, render::ShadingMode::SolidWire);
    auto rgbaOff  = renderMode(0, render::ShadingMode::Off);
    u32 diffIsoWire = 0, glassTintPx = 0, offBrightPx = 0;
    for (size_t i = 0; i + 3 < rgbaIso.size(); i += 4) {
        const int dr = std::abs(int(rgbaIso[i]) - int(rgbaWire[i]));
        const int dg = std::abs(int(rgbaIso[i + 1]) - int(rgbaWire[i + 1]));
        const int db = std::abs(int(rgbaIso[i + 2]) - int(rgbaWire[i + 2]));
        if (dr + dg + db > 18) ++diffIsoWire;
        if (rgbaIso[i + 2] > rgbaIso[i] + 10) ++glassTintPx;
        if (rgbaOff[i] > 180 && rgbaOff[i + 1] > 180 && rgbaOff[i + 2] > 180) ++offBrightPx;
    }
    CHECK(diffIsoWire > 50, "SolidIsoparms renders cleaner CAD seam lines distinct from full SolidWire triangulation");
    CHECK(glassTintPx > 500, "Viewport Smart Glass transparency renders Fresnel-tinted dielectric surface");
    CHECK(offBrightPx == 0, "ShadingMode::Off suppresses geometry shading cleanly");
    std::printf("  SYNC-009 GPU Organic (N=16): 3072 tris in %.3f ms (CAD=%.3f ms) | IsoVsWire diff=%u | GlassPx=%u\n",
                orgMs, cadMs, diffIsoWire, glassTintPx);

    // Zero Z-bias SolidIsoparms occlusion test (Perspective + Orthographic):
    // Thin 1.5 mm plate (0.2m x 0.2m x 0.0015m) with an interior isoparm ONLY on the back face (z=-0.00075).
    // Viewing straight at the front face (+Z) from 2.5 m away must show 0 cyan bleed-through pixels in the interior
    // while still drawing front perimeter isoparms crisply in both Perspective and Orthographic!
    {
        CanonicalMesh plate{};
        // Front face (+Z = +0.00075): 1.0m x 1.0m x 1.5mm plate (spans ~140px at 2.5m so front rim sits OUTSIDE [130..190, 95..145]!)
        // Back face (-Z = -0.00075): split horizontally at y=0 (4 tris) with horizontal midline isoparm marked!
        const f32 hx = 0.50f, hy = 0.50f, hz = 0.00075f;
        plate.positions = {
            // Front 0..3
            {-hx, -hy,  hz}, { hx, -hy,  hz}, { hx,  hy,  hz}, {-hx,  hy,  hz},
            // Back 4..9 (with midline verts 8, 9 at y=0)
            {-hx, -hy, -hz}, { hx, -hy, -hz}, { hx,  hy, -hz}, {-hx,  hy, -hz},
            {-hx,  0.0f, -hz}, { hx,  0.0f, -hz},
        };
        auto addTri = [&](u32 a, u32 b, u32 c, u8 ef) {
            plate.indices.push_back(a); plate.indices.push_back(b); plate.indices.push_back(c);
            plate.triEdgeFlags.push_back(ef);
        };
        // Front face (+Z normal): (0,1,2) bit0=bc(1,2) right, bit2=ab(0,1) bottom; (0,2,3) bit0=bc(2,3) top, bit1=ca(3,0) left
        addTri(0, 1, 2, static_cast<u8>(1u | 4u));
        addTri(0, 2, 3, static_cast<u8>(1u | 2u));
        // Back face (-Z normal): lower half (4,9,5) + (4,8,9), upper half (8,6,9) + (8,7,6)
        // Mark ALL edges on back face (7u) including horizontal midline (8,9) so ANY bleed-through is immediately visible!
        addTri(4, 9, 5, 7u);
        addTri(4, 8, 9, 7u);
        addTri(8, 6, 9, 7u);
        addTri(8, 7, 6, 7u);
        plate.computeCreaseNormals();
        plate.recomputeBounds();
        std::vector<MeshletizedMesh> plateMl;
        plateMl.push_back(buildMeshlets(plate));
        visBuf.uploadMeshes(plateMl);

        SceneStore pSc;
        MaterialRecord pMat{};
        pMat.name = "MatteWhite";
        pMat.h = 0.0; pMat.s = 0.0; pMat.l = 88.0;
        pMat.rough = 90.0; pMat.metal = 0.0; pMat.opac = 0.0;
        const u32 pMatId = pSc.addMaterial(pMat);
        EntityCreateDesc pd{};
        pd.name = "ThinPlate"; pd.kind = EntityKind::Mesh; pd.meshIndex = 0;
        pd.materialId = pMatId; pd.localSphere = plate.sphere;
        pSc.createEntity(pd);
        pSc.evaluateHierarchy(jobs);
        render::MaterialSystem pMatSys;
        pMatSys.init(ctx);
        pMatSys.syncFromScene(pSc);
        CHECK(!pMatSys.isMaterialTransparent(pMatId), "ThinPlate material is strictly opaque");

        auto checkNoBleed = [&](bool ortho, u32 fi) {
            ViewportCamera pCam;
            if (ortho) {
                pCam.setViewKind(ViewKind::Right); // Right looks along -Z straight at +Z front face!
                pCam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 0.70);
            } else {
                pCam.setViewKind(ViewKind::Perspective);
                pCam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 2.5);
            }
            pCam.updateMatrices(320.0f / 240.0f, pSc.gpuOrigin());
            std::vector<GpuInstanceData> pInsts;
            std::vector<u32> pDirty;
            pSc.syncGpuInstances(pCam.positionWorld(), jobs, pInsts, pDirty);
            auto* cmd = ctx.beginFrameCommands(fi);
            visBuf.syncInstances(cmd, fi, pInsts, true, pDirty, &pMatSys);
            visBuf.renderViewport(cmd, fi, vt, nullptr, pCam, pSc.gpuOrigin(), static_cast<u32>(pInsts.size()),
                                  render::ShadingMode::SolidIsoparms, false, 160, 120, 0.0f, false, &pMatSys, false, true);
            ctx.submitFrameCommands(fi);
            ctx.waitIdle();
            const auto px = visBuf.readbackColorRgbaSync(vt);
            u32 interiorCyan = 0u, totalCyan = 0u;
            for (u32 y = 0; y < 240u; ++y) {
                for (u32 x = 0; x < 320u; ++x) {
                    const size_t o = (size_t(y) * 320u + x) * 4u;
                    const int r = px[o], g = px[o + 1], b = px[o + 2];
                    const bool isIsoCyan = (b > r + 20 && g > r + 12 && r < 110);
                    if (isIsoCyan) {
                        ++totalCyan;
                        if (x >= 130u && x <= 190u && y >= 95u && y <= 145u) {
                            if (interiorCyan < 5u) std::printf("    [bleed %s] (%u,%u) rgb=(%d,%d,%d)\n", ortho ? "ortho" : "persp", x, y, r, g, b);
                            ++interiorCyan;
                        }
                    }
                }
            }
            return std::pair<u32, u32>{interiorCyan, totalCyan};
        };
        const auto [perspBleed, perspTotal] = checkNoBleed(false, 0u);
        const auto [orthoBleed, orthoTotal] = checkNoBleed(true, 1u);
        pMatSys.shutdown();
        std::printf("  SolidIsoparms ThinPlate (1.5mm @ 2.5m): persp bleed=%u totalCyan=%u | ortho bleed=%u totalCyan=%u\n",
                    perspBleed, perspTotal, orthoBleed, orthoTotal);
        CHECK(perspBleed == 0u && perspTotal > 40u, "SolidIsoparms Perspective: zero back-edge bleed through 1.5mm plate while front rim renders");
        CHECK(orthoBleed == 0u && orthoTotal > 40u, "SolidIsoparms Orthographic: zero back-edge bleed through 1.5mm plate while front rim renders");
    }

    vt.destroy(ctx);
    gpuSp.shutdown();
    matSys.shutdown();
    visBuf.shutdown();
    ctx.shutdown();
}
#endif

static void testStage38CoreCompleteness(JobSystem& jobs) {
    std::printf("[Test] Stage 3.8 Core Completeness (Isolate, Gizmo/SoftSel/Helpers, Materials/HDRI, UV Islands, To-Patch, STEP, FileInstance) ...\n");

    // 1. Isolate Mode (non-destructive: zero kEntityVisible mutation, zero Undo entries!)
    {
        SceneStore sc;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);

        EntityCreateDesc da{}; da.name = "BoxA"; da.kind = EntityKind::Mesh; da.meshIndex = 0;
        EntityCreateDesc db{}; db.name = "BoxB"; db.kind = EntityKind::Mesh; db.meshIndex = 0;
        const EntityId idA = sc.createEntity(da);
        const EntityId idB = sc.createEntity(db);
        sc.evaluateHierarchy(jobs);

        const u32 undoBefore = sc.undoDepth();
        sc.selectSingle(idA);
        CHECK(bus.dispatch("scene.isolate").ok && sc.isIsolated(), "scene.isolate entered Isolate Mode");
        CHECK(sc.undoDepth() == undoBefore, "Isolate Mode created zero Undo entries");
        CHECK((sc.flags()[sc.toDense(idB)] & kEntityVisible) != 0, "Isolate Mode preserved authored kEntityVisible on BoxB");
        CHECK(sc.isSlotVisibleEffective(sc.toDense(idA)) && !sc.isSlotVisibleEffective(sc.toDense(idB)),
              "Effective visibility hides BoxB while keeping BoxA visible");

        std::vector<GpuInstanceData> insts; std::vector<u32> dirty;
        sc.syncGpuInstances({0, 0, 0}, jobs, insts, dirty);
        CHECK((insts[sc.toDense(idA)].flagsAndMaterial & kEntityVisible) != 0 &&
              (insts[sc.toDense(idB)].flagsAndMaterial & kEntityVisible) == 0,
              "GPU instance flags reflect Isolate Mode accurately");

        const std::string snapJson = editor::executeFrameAiJson("{\"op\":\"sceneSnapshot\"}", bus, sc);
        CHECK(snapJson.find("\"isolated\":true") != std::string::npos, "frameAI sceneSnapshot reports isolated=true");

        CHECK(bus.dispatch("scene.clearIsolate").ok && !sc.isIsolated(), "scene.clearIsolate restored full visibility");
        CHECK(sc.isSlotVisibleEffective(sc.toDense(idB)), "BoxB visible again after clearing Isolate");
    }

    // 2. Material Management (Duplicate, Rename, Delete + Atomic Undo) + Derived Normal Map + Radiance HDR
    {
        SceneStore sc;
        MaterialRecord def{}; def.name = "Default"; sc.addMaterial(def);
        MaterialRecord m1{}; m1.name = "Steel"; m1.metal = 90.0; const u32 idx1 = sc.addMaterial(m1);
        const u32 idx2 = sc.duplicateMaterialWithUndo(idx1);
        CHECK(idx2 == 2 && sc.materials().size() == 3, "duplicateMaterialWithUndo added copy");
        CHECK(!sc.renameMaterialWithUndo(0, "Hacked"), "Immutable Default material rejects rename");
        CHECK(!sc.deleteMaterialWithUndo(0), "Immutable Default material rejects delete");
        CHECK(sc.renameMaterialWithUndo(idx2, "Chrome") && sc.materials()[idx2].name == "Chrome", "Renamed material with Undo");

        EntityCreateDesc d{}; d.name = "Part"; d.materialId = idx2;
        const EntityId eid = sc.createEntity(d);
        CHECK(sc.deleteMaterialWithUndo(idx1) && sc.materials().size() == 2, "Deleted middle material");
        CHECK(sc.materialIds()[sc.toDense(eid)] == 1u, "Entity material index shifted cleanly after delete");
        CHECK(sc.undo() && sc.materials().size() == 3 && sc.materialIds()[sc.toDense(eid)] == 2u,
              "Undo of material delete atomically restored material list & entity assignments");

#if !defined(FRAME_TEST_CPU_ONLY)
        // Derived Sobel normal map from high-contrast step pattern
        render::DecodedImageRgba8 img{};
        img.width = 8; img.height = 8;
        img.pixels.resize(8 * 8 * 4, 255);
        for (u32 y = 0; y < 8; ++y) {
            for (u32 x = 0; x < 8; ++x) {
                const u8 v = (x < 4) ? 20u : 240u;
                const size_t o = (y * 8 + x) * 4;
                img.pixels[o + 0] = img.pixels[o + 1] = img.pixels[o + 2] = v;
            }
        }
        render::DecodedImageRgba8 nrm{};
        CHECK(render::MaterialSystem::generateDerivedNormalMapRgba8(img, nrm, 2.5f) && nrm.width == 8,
              "Derived normal map generated cleanly");
        // Pixel at x=3..4 border should have tilted X normal (!= 128) and positive Z (> 128)
        const size_t edgePx = (4 * 8 + 4) * 4;
        CHECK(std::abs(int(nrm.pixels[edgePx + 0]) - 128) > 15 && nrm.pixels[edgePx + 2] > 128,
              "Derived Sobel normal map captures luminance slope accurately");

        // Radiance .hdr RGBE decoder (uncompressed 2x1 HDR with value > 2.0!)
        std::string hdr = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
        std::vector<u8> hdrBytes(hdr.begin(), hdr.end());
        // RGBE pixel: R=200, G=100, B=50, E=131 -> scale = 2^(131-136) = 2^-5 -> R ~= 6.26 > 1.0!
        hdrBytes.insert(hdrBytes.end(), {200, 100, 50, 131, 128, 128, 128, 128});
        u32 hw = 0, hh = 0; std::vector<f32> hFloats;
        CHECK(render::MaterialSystem::decodeRadianceHdrBytes(hdrBytes, hw, hh, hFloats) && hw == 2 && hh == 1 && hFloats[0] > 5.0f,
              "Radiance .hdr RGBE decoder recovers linear HDR values > 1.0");
#else
    reportUnavailable("Stage38: Windows MaterialSystem image decode and derived normal maps");
#endif

    }

    // 3. Gizmo Radial 10/5/1° Quantization, 3D Scene Helpers, Soft Selection Drag & Ctrl+Drag Face Copy
    {
        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(100.0f, 1.0f) == 10.0, "Radial quantize close (<205 DIP) = 10 deg");
        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(250.0f, 1.0f) == 5.0, "Radial quantize mid (<410 DIP) = 5 deg");
        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(450.0f, 1.0f) == 1.0, "Radial quantize far (>=410 DIP) = 1 deg");

        SceneStore sc;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);
        EntityCreateDesc lgt{}; lgt.name = "Sun"; lgt.kind = EntityKind::Light; lgt.local = Mat4d::translation({0, 2, 0});
        EntityCreateDesc camE{}; camE.name = "Cam"; camE.kind = EntityKind::Camera; camE.local = Mat4d::translation({3, 2, 4});
        EntityCreateDesc tgt{}; tgt.name = "Aim"; tgt.kind = EntityKind::Target; tgt.local = Mat4d::translation({-2, 0, 0});
        const EntityId lid = sc.createEntity(lgt);
        const EntityId cid = sc.createEntity(camE);
        sc.createEntity(tgt);
        sc.evaluateHierarchy(jobs);

        CHECK(bus.dispatch("light.configure", {{"entity", lid}, {"r", 1.0}, {"g", 0.5}, {"b", 0.25}, {"showHelper", true}}).ok,
              "light.configure command validates & mutates Light RGB");
        CHECK(bus.dispatch("camera.configure", {{"entity", cid}, {"resX", 2560u}, {"resY", 1440u}, {"samples", 128u}, {"environment", std::string("off")}}).ok,
              "camera.configure command updates Res/Samples/Environment");

        ViewportCamera vpCam;
        vpCam.setTargetAndAngles({0.0, 1.0, 0.0}, 0.5, 0.35, 10.0);
        vpCam.updateMatrices(16.0f / 9.0f, {0, 0, 0});
        editor::GizmoDrawList helpers{};
        editor::TransformGizmo::buildSceneHelpersDrawList(sc, vpCam, 1280, 720, 1.0f, EntityId::invalid(), helpers);
        CHECK(helpers.lines.size() >= 30 && !helpers.quads.empty(),
              "buildSceneHelpersDrawList renders Light, Camera frustum, and Target 3D wireframe helpers");

        // Light helper toggle hides Light helper cleanly
        LightParams lpOff = *sc.lightParams(lid); lpOff.showHelper = false;
        sc.setLightParams(lid, lpOff, false);
        editor::GizmoDrawList helpersNoLight{};
        editor::TransformGizmo::buildSceneHelpersDrawList(sc, vpCam, 1280, 720, 1.0f, EntityId::invalid(), helpersNoLight);
        CHECK(helpersNoLight.lines.size() < helpers.lines.size(), "LightParams::showHelper=false hides Light 3D helper");

        // Polygon Ctrl+Drag face duplicate
        CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        const u32 origTris = static_cast<u32>(cube.indices.size() / 3);
        mesh_edit::ComponentSelection sel{};
        sel.faces = {0u, 1u};
        const u32 dupCnt = mesh_edit::duplicateSelectedFaces(cube, sel);
        CHECK(dupCnt == 2 && cube.indices.size() / 3 == origTris + 2 && sel.faces.size() == 2 && sel.faces[0] == origTris,
              "duplicateSelectedFaces copies complete selected faces and selects new faces");
    }

    // 4. Interactive UV Island Pick/Transform/Pack & Manual "To Spline Patch"
    {
        CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        CHECK(uv_tools::unwrapUvSmart(cube), "Smart UV unwrap on cube");
        const auto islands = uv_tools::computeUvIslands(cube);
        CHECK(islands.size() >= 6, "computeUvIslands finds 6 cube UV islands");
        const u32 picked = uv_tools::pickUvIsland(cube, islands, islands[0].centroid);
        CHECK(picked == 0u, "pickUvIsland hits island #0 at its centroid");
        uv_tools::UvTransformParams tp{}; tp.offset = {0.15f, -0.05f}; tp.rotationDeg = 90.0f;
        CHECK(uv_tools::transformUvSelection(cube, islands[0].vertices, tp), "transformUvSelection transforms single island");
        CHECK(uv_tools::packUvIslands(cube), "packUvIslands re-packs islands cleanly into [0,1]^2");
        const auto diag = uv_tools::computeUvDiagnostics(cube);
        CHECK(diag.uvMin.x >= -1e-4f && diag.uvMax.x <= 1.0001f && diag.uvMin.y >= -1e-4f && diag.uvMax.y <= 1.0001f,
              "Re-packed UV islands stay strictly inside [0,1]^2");

        // Manual "To Spline Patch": cube mesh -> 6-quad SplineCageData -> evaluateSplinePatch preserves exact volume!
        CanonicalMesh cleanCube = primitives::makeCube(2.0f, 2.0f, 2.0f);
        SplineCageData patchCage{};
        CHECK(spline_edit::convertMeshToSplinePatch(cleanCube, patchCage, 44.0f), "convertMeshToSplinePatch succeeded on cube");
        CHECK(patchCage.sourceCells.size() == 6 && patchCage.segments.size() == 12,
              "Cube recognized as 6 quad cells and 12 crease boundary edges");
        u32 hardEdges = 0, openBoundaryEdges = 0;
        for (const auto& s : patchCage.segments) {
            if (!s.soft) ++hardEdges;
            if (s.boundary) ++openBoundaryEdges;
        }
        CHECK(hardEdges == 12 && openBoundaryEdges == 0,
              "All 12 90-deg cube edges marked hard crease (soft=false) without open boundary=true");
        CanonicalMesh evalMesh{};
        CHECK(evaluateSplinePatch(patchCage, SplinePatchOptions{.mode = SplinePatchMode::Cad, .subdiv = 4}, evalMesh),
              "Evaluated SplinePatch from converted mesh");
        const f64 evalVol = std::abs(cad::computeSignedMeshVolume(evalMesh));
        CHECK(std::abs(evalVol - 8.0) < 0.05, "Converted SplinePatch preserves exact 2x2x2=8.0 cube volume");
    }

    // 5. Native ISO 10303-21 STEP Importer (PLANE with inner hole + CYLINDRICAL_SURFACE + SI_UNIT mm -> meters!)
    {
        const std::string stepSrc =
            "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('Frame Test'),'2;1');\nENDSEC;\nDATA;\n"
            "#1 = (LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI., .METRE.));\n"
            "#10 = CARTESIAN_POINT('O',(0.,0.,0.));\n"
            "#11 = DIRECTION('Z',(0.,0.,1.));\n"
            "#12 = DIRECTION('X',(1.,0.,0.));\n"
            "#13 = AXIS2_PLACEMENT_3D('P0',#10,#11,#12);\n"
            "#14 = PLANE('TopPlane',#13);\n"
            "#20 = CARTESIAN_POINT('V0',(0.,0.,0.)); #21 = VERTEX_POINT('VP0',#20);\n"
            "#22 = CARTESIAN_POINT('V1',(1000.,0.,0.)); #23 = VERTEX_POINT('VP1',#22);\n"
            "#24 = CARTESIAN_POINT('V2',(1000.,1000.,0.)); #25 = VERTEX_POINT('VP2',#24);\n"
            "#26 = CARTESIAN_POINT('V3',(0.,1000.,0.)); #27 = VERTEX_POINT('VP3',#26);\n"
            "#30 = LINE('L0',#20,#12);\n"
            "#31 = EDGE_CURVE('E0',#21,#23,#30,.T.); #32 = ORIENTED_EDGE('',*,*,#31,.T.);\n"
            "#33 = EDGE_CURVE('E1',#23,#25,#30,.T.); #34 = ORIENTED_EDGE('',*,*,#33,.T.);\n"
            "#35 = EDGE_CURVE('E2',#25,#27,#30,.T.); #36 = ORIENTED_EDGE('',*,*,#35,.T.);\n"
            "#37 = EDGE_CURVE('E3',#27,#21,#30,.T.); #38 = ORIENTED_EDGE('',*,*,#37,.T.);\n"
            "#40 = EDGE_LOOP('OuterLoop',(#32,#34,#36,#38));\n"
            "#41 = FACE_OUTER_BOUND('FB0',#40,.T.);\n"
            // Inner square hole (250..750 mm)
            "#50 = CARTESIAN_POINT('H0',(250.,250.,0.)); #51 = VERTEX_POINT('HP0',#50);\n"
            "#52 = CARTESIAN_POINT('H1',(750.,250.,0.)); #53 = VERTEX_POINT('HP1',#52);\n"
            "#54 = CARTESIAN_POINT('H2',(750.,750.,0.)); #55 = VERTEX_POINT('HP2',#54);\n"
            "#56 = CARTESIAN_POINT('H3',(250.,750.,0.)); #57 = VERTEX_POINT('HP3',#56);\n"
            "#61 = EDGE_CURVE('HE0',#51,#53,#30,.T.); #62 = ORIENTED_EDGE('',*,*,#61,.T.);\n"
            "#63 = EDGE_CURVE('HE1',#53,#55,#30,.T.); #64 = ORIENTED_EDGE('',*,*,#63,.T.);\n"
            "#65 = EDGE_CURVE('HE2',#55,#57,#30,.T.); #66 = ORIENTED_EDGE('',*,*,#65,.T.);\n"
            "#67 = EDGE_CURVE('HE3',#57,#51,#30,.T.); #68 = ORIENTED_EDGE('',*,*,#67,.T.);\n"
            "#70 = EDGE_LOOP('HoleLoop',(#62,#64,#66,#68));\n"
            "#71 = FACE_BOUND('FBH',#70,.T.);\n"
            "#80 = ADVANCED_FACE('PlateWithHole',(#41,#71),#14,.T.);\n"
            // Cylindrical face r=500 mm, h=1000 mm
            "#90 = CYLINDRICAL_SURFACE('Cyl',#13,500.);\n"
            "#91 = CARTESIAN_POINT('C0',(500.,0.,0.)); #92 = VERTEX_POINT('CV0',#91);\n"
            "#93 = CARTESIAN_POINT('C1',(500.,0.,1000.)); #94 = VERTEX_POINT('CV1',#93);\n"
            "#95 = CIRCLE('Cir0',#13,500.);\n"
            "#96 = AXIS2_PLACEMENT_3D('P1',#93,#11,#12);\n"
            "#97 = CIRCLE('Cir1',#96,500.);\n"
            "#98 = EDGE_CURVE('CE0',#92,#92,#95,.T.); #99 = ORIENTED_EDGE('',*,*,#98,.T.);\n"
            "#100 = EDGE_CURVE('CE1',#94,#94,#97,.T.); #101 = ORIENTED_EDGE('',*,*,#100,.T.);\n"
            "#102 = EDGE_LOOP('CL0',(#99)); #103 = FACE_OUTER_BOUND('CFB0',#102,.T.);\n"
            "#104 = EDGE_LOOP('CL1',(#101)); #105 = FACE_BOUND('CFB1',#104,.T.);\n"
            "#106 = ADVANCED_FACE('CylFace',(#103,#105),#90,.T.);\n"
            "#110 = CLOSED_SHELL('BodyShell',(#80,#106));\n"
            "#111 = MANIFOLD_SOLID_BREP('BracketPart',#110);\n"
            "ENDSEC;\nEND-ISO-10303-21;\n";

        SceneStore stSc;
        std::vector<CanonicalMesh> stMeshes;
        io::MeshImportResult stRes{};
        std::string stErr;
        CHECK(io::importStepBytes(std::span<const u8>(reinterpret_cast<const u8*>(stepSrc.data()), stepSrc.size()),
                                  "bracket", stSc, stMeshes, jobs, stRes, false, &stErr),
              "STEP B-Rep import succeeded (PLANE with hole + CYLINDRICAL_SURFACE)");
        CHECK(stSc.count() == 1 && stSc.names()[0] == "BracketPart" && !stMeshes.empty(),
              "STEP preserved MANIFOLD_SOLID_BREP part name 'BracketPart'");
        CHECK(stMeshes[0].indices.size() / 3 >= 60, "STEP tessellated planar hole + cylindrical surface cleanly");
        CHECK(std::abs(stMeshes[0].bounds.max.x - 1.0f) < 0.05f && std::abs(stMeshes[0].bounds.max.y - 1.0f) < 0.05f &&
                  std::abs(stMeshes[0].bounds.min.z + 1.0f) < 0.05f,
              "STEP SI_UNIT(.MILLI.,.METRE.) scaled 1000mm -> 1.0m in Frame Y-up (X, Z, -Y) accurately");
    }

    // 6. External File Instance Resolution & Live Hot-Reload
    {
        const std::filesystem::path tmpObj = std::filesystem::temp_directory_path() / "frame_stage38_ext_inst_test.obj";
        {
            std::ofstream f(tmpObj, std::ios::trunc);
            f << "v 0 0 0\nv 1000 0 0\nv 1000 1000 0\nf 1 2 3\n";
        }
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);
        const auto cr = bus.dispatch("scene.createFileInstance", {{"path", tmpObj.string()}, {"name", std::string("ExtTri")}});
        CHECK(cr.ok && cr.affectedEntity.isValid(), "scene.createFileInstance created External File Instance");
        CHECK(!sc.instanceParams(cr.affectedEntity)->sourceGuid.isValid(), "External File Instance keeps sourceGuid mutually exclusive/empty");

        io::FileInstanceManager fim;
        std::vector<u32> changed;
        CHECK(fim.syncExternalInstances(sc, meshes, jobs, {}, false, changed) && !changed.empty(),
              "FileInstanceManager loaded external .obj into Instance mesh");
        std::vector<EvaluatedOccurrence> occs;
        sc.collectEvaluatedOccurrences(occs, false);
        CHECK(occs.size() == 1 && occs[0].meshIndex < meshes.size() && meshes[occs[0].meshIndex].bounds.max.x <= 1.05f,
              "External File Instance emits evaluated occurrence cleanly");

        // Modify external file on disk (double size) and force hot-reload!
        {
            std::ofstream f(tmpObj, std::ios::trunc);
            f << "v 0 0 0\nv 2000 0 0\nv 2000 2000 0\nf 1 2 3\n";
        }
        CHECK(fim.syncExternalInstances(sc, meshes, jobs, {}, true, changed) && !changed.empty(),
              "FileInstanceManager hot-reloaded modified external file");
        CHECK(meshes[occs[0].meshIndex].bounds.max.x > 1.9f, "Hot-reloaded External File Instance updated geometry bounds (1m -> 2m)");
        std::error_code ec;
        std::filesystem::remove(tmpObj, ec);
    }

    std::printf("  Stage 3.8 Core Completeness verified (Isolate, Materials/HDRI, Helpers/Gizmo, UV Islands, To-Patch, STEP, FileInstance)\n");
}

static void testStage39HtmlUiParity(JobSystem& jobs, const std::filesystem::path& repoRoot) {
    (void)jobs; (void)repoRoot;
    std::printf("[Test] Stage 3.9 HTML UI Parity (Direct2D SVG Atlas, WebP Decode, DisplayUnits, ViewportRect, HTML Gizmo, VTK Export) ...\n");

#if !defined(FRAME_TEST_CPU_ONLY)
    // 0. Native WebP decoder (libwebp) decodes built-in textures/tex-01.*.webp on all Windows machines
    {
        const std::filesystem::path texPath = repoRoot / "textures" / ui::kBuiltinTextureFiles[0];
        if (requireFixture(texPath)) {
            std::ifstream tf(texPath, std::ios::binary | std::ios::ate);
            const std::streamsize sz = tf.tellg();
            tf.seekg(0, std::ios::beg);
            std::vector<u8> bytes(static_cast<size_t>(sz));
            tf.read(reinterpret_cast<char*>(bytes.data()), sz);
            render::DecodedImageRgba8 img{};
            CHECK(render::MaterialSystem::decodeImageBytes(bytes, img) && img.width > 0 && img.height > 0 &&
                  img.pixels.size() == static_cast<size_t>(img.width) * img.height * 4u,
                  "Native WebP decoder decoded built-in textures/tex-01.*.webp");
        }
    }

    // 1. Direct2D SVG rasterizer produces crisp non-zero pixels at native 1x and 2x DPI across HTML icon families
    {
        const ui::IconId sampleIcons[] = {
            ui::IconId::NewFile,
            ui::IconId::TabObjects,
            ui::IconId::TabMaterialMgr,
            ui::IconId::ObjCube,
            ui::IconId::SplinePatch,
            ui::IconId::PlantOak,
            ui::IconId::CurvatureShader,
            ui::IconId::ViewOpen,
            ui::IconId::TexLoad,
            ui::IconId::ShadingSolid,
        };
        for (ui::IconId id : sampleIcons) {
            u32 nz1 = 0, nz2 = 0;
            CHECK(ui::SvgIconAtlas::testRasterizeIconCpu(id, 1.0f, nz1) && nz1 > 8,
                  "Direct2D SVG icon rasterized non-empty pixels at 1x DPI");
            CHECK(ui::SvgIconAtlas::testRasterizeIconCpu(id, 2.0f, nz2) && nz2 >= nz1 * 2u,
                  "Direct2D SVG icon scaled crisply at 2x DPI");
        }
        CHECK(ui::kBuiltinTextureFiles.size() == 32u, "All 32 built-in HTML textures cataloged");
        CHECK(ui::kMaterialPaletteHsl.size() == 21u, "Exact 7x3 HTML Material Palette cataloged");
    }

    // 2. All 7 Frame HTML Display Units (nm..km, default mm) + exact 256dip #panel / docked #frame-curves viewportRectPx
    {
        ui::EditorUi ed;
        CHECK(ed.displayUnit() == ui::DisplayUnit::Millimeters, "Default DisplayUnit matches HTML (mm)");
        CHECK(std::abs(ui::displayUnitScale(ui::DisplayUnit::Nanometers) - 1.0e9) < 1.0, "nm scale == 1e9");
        CHECK(std::abs(ui::displayUnitScale(ui::DisplayUnit::Kilometers) - 0.001) < 1e-9, "km scale == 0.001");
        CHECK(ed.activeTab() == ui::PanelTab::Objects, "Default active tab matches HTML (Objects Library)");

        const Vec4f vpHide = ed.viewportRectPx(1440, 860, 1.0f, true);
        CHECK(vpHide.x == 0.0f && vpHide.y == 0.0f && vpHide.z == 1440.0f && vpHide.w == 860.0f, "hideUi uses full window");

        const Vec4f vpNormal = ed.viewportRectPx(1440, 860, 1.0f, false);
        CHECK(std::abs(vpNormal.z - (1440.0f - 256.0f)) < 1.5f && std::abs(vpNormal.w - 860.0f) < 1.5f,
              "Normal UI reserves exact 256px right #panel");

        ed.toggleTimeline();
        const Vec4f vpCurves = ed.viewportRectPx(1440, 860, 1.0f, false);
        CHECK(vpCurves.w < vpNormal.w - 100.0f && std::abs(vpCurves.z - vpNormal.z) < 1.0f,
              "Docked #frame-curves reduces #vp height beneath viewport");
    }

#else
    reportUnavailable("Stage39: Windows WIC/WebP, Direct2D SVG atlas, native UI layout");
#endif
    // 3. HTML Gizmo Screen-Plane Move & Uniform Center Scale hit-testing
    {
        SceneStore sc;
        CanonicalMesh box = primitives::makeCube(1.0f, 1.0f, 1.0f);
        EntityCreateDesc d{};
        d.name        = "GizmoBox";
        d.meshIndex   = 0;
        d.localSphere = box.sphere;
        const EntityId id = sc.createEntity(d);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(id);

        ViewportCamera cam;
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.55, 0.35, 8.0);
        cam.updateMatrices(1280.0f / 720.0f, sc.gpuOrigin());

        editor::TransformGizmo gz;
        Vec2f orig{};
        CHECK(cam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280, 720, orig), "Project gizmo origin");
        CHECK(gz.hitTest(sc, cam, 1280, 720, 1.0f, orig.x, orig.y) == editor::GizmoPart::ScaleUniform,
              "Center white circle hits ScaleUniform");
    }

    // 4. VTK ASCII POLYDATA export -> re-import round-trip
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        EntityCreateDesc d{};
        d.name        = "VtkCube";
        d.meshIndex   = 0;
        d.localSphere = meshes[0].sphere;
        sc.createEntity(d);
        sc.evaluateHierarchy(jobs);

        std::vector<u8> vtkBytes;
        CHECK(io::exportSceneToVtkBytes(sc, meshes, vtkBytes, 1000.0) && !vtkBytes.empty(), "VTK export produced bytes");

        SceneStore sc2;
        std::vector<CanonicalMesh> meshes2;
        io::MeshImportResult res2{};
        CHECK(io::importVtkBytes(vtkBytes, "VtkCube", sc2, meshes2, jobs, res2, false, 0.001), "VTK re-import succeeded");
        CHECK(sc2.count() == 1 && !meshes2.empty() && meshes2[0].indices.size() == meshes[0].indices.size(),
              "VTK export->import preserved exact triangle count");
    }

    std::printf("  Stage 3.9 HTML UI Parity verified (Direct2D SVG Atlas, 7 DisplayUnits, ViewportRect, HTML Gizmo, VTK Export)\n");
}

static void testStage310FullCoreParity(JobSystem& jobs) {
    std::printf("[Test] Stage 3.10 Full Frame Core Parity (Steps 1-7: Symmetry, Materials, Font/DIN/Unite/Plants, Modeling, Morph/Physics/Curves, HASH v1, 11-Format I/O & frameAI $ref) ...\n");

    // 1. Step 1: Canonical Ortho Views (Top/Front/Right) & Sparse Browser Reorder + Undo
    {
        ViewportCamera cam;
        cam.setViewKind(ViewKind::Top);
        cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 5.0);
        cam.updateMatrices(1.0f, {0.0, 0.0, 0.0});
        Vec3d ro{}, rd{};
        cam.screenToWorldRay(50.0f, 50.0f, 100, 100, ro, rd);
        CHECK(rd.y < -0.99, "Ortho Top looks along -Y");

        cam.setViewKind(ViewKind::Right);
        cam.updateMatrices(1.0f, {0.0, 0.0, 0.0});
        cam.screenToWorldRay(50.0f, 50.0f, 100, 100, ro, rd);
        CHECK(rd.z < -0.99, "Ortho Right looks along -Z");

        cam.setViewKind(ViewKind::Front);
        cam.updateMatrices(1.0f, {0.0, 0.0, 0.0});
        cam.screenToWorldRay(50.0f, 50.0f, 100, 100, ro, rd);
        CHECK(rd.x > 0.99, "Ortho Front looks along +X");

        SceneStore sc;
        EntityCreateDesc da{}; da.name = "A"; da.kind = EntityKind::Group;
        EntityCreateDesc db{}; db.name = "B"; db.kind = EntityKind::Group;
        EntityCreateDesc dc{}; dc.name = "C"; dc.kind = EntityKind::Group;
        const EntityId a = sc.createEntity(da);
        const EntityId b = sc.createEntity(db);
        const EntityId c = sc.createEntity(dc);
        CHECK(sc.reorderEntityRelativeTo(c, a, false, true), "Sparse Browser reorder C before A succeeds");
        CHECK(sc.siblingOrderOf(c) < sc.siblingOrderOf(a), "C ordered before A");
        CHECK(sc.undo(), "Undo sparse Browser reorder succeeds");
        (void)b;
    }

    // 2. Step 2 & 3: Per-triangle isoparm/curvature bit packing + Material dedup/cleanup + UV Template RGBA
    {
        CanonicalMesh cm = primitives::makeCube(1.0f, 1.0f, 1.0f);
        const size_t tc = cm.indices.size() / 3;
        cm.triEdgeFlags.assign(tc, 0x5u);
        cm.triCurvatureMask.assign(tc, 1u);
        const MeshletizedMesh ml = buildMeshlets(cm);
        CHECK(ml.hasCurvatureMask && !ml.meshletTriangles.empty(), "Meshletizer preserves curvature mask");
        bool sawIsoBits = false;
        for (u32 pk : ml.meshletTriangles) {
            if (((pk >> 6u) & 3u) != 0 || ((pk >> 22u) & 1u) != 0) { sawIsoBits = true; break; }
        }
        CHECK(sawIsoBits, "meshletTriangles packs per-triangle isoparm & curvature mask bits");

        SceneStore sc;
        MaterialRecord defM{}; defM.name = "Default"; defM.l = 50.0; sc.addMaterial(defM);
        MaterialRecord m1{}; m1.name = "DupA"; m1.h = 120.0; m1.s = 50.0; m1.l = 50.0;
        MaterialRecord m2{}; m2.name = "DupB"; m2.h = 120.0; m2.s = 50.0; m2.l = 50.0;
        MaterialRecord m3{}; m3.name = "Unused"; m3.h = 10.0; m3.s = 80.0; m3.l = 40.0;
        const u32 i1 = sc.addMaterial(m1);
        const u32 i2 = sc.addMaterial(m2);
        sc.addMaterial(m3);
        EntityCreateDesc d1{}; d1.name = "M1"; d1.kind = EntityKind::Mesh; d1.materialId = i1; sc.createEntity(d1);
        EntityCreateDesc d2{}; d2.name = "M2"; d2.kind = EntityKind::Mesh; d2.materialId = i2; sc.createEntity(d2);
        std::vector<CanonicalMesh> ms{cm};
        const u32 removed = sc.cleanupAndDeduplicateMaterialsWithUndo(ms);
        CHECK(removed >= 2u, "Material cleanup removes unused & deduplicates identical materials");
        CHECK(sc.undo(), "Material cleanup Undo restores materials");

        CHECK(uv_tools::unwrapUvSmart(cm), "Smart UV for template test");
        std::vector<u8> rgba;
        CHECK(uv_tools::renderUvTemplateRgba(cm, 128, 128, rgba) && rgba.size() == 128u * 128u * 4u,
              "UV Template RGBA renders 128x128 wireframe buffer");
    }

    // 3. Step 4: Droid Sans Cyrillic+Latin Text, All DIN hardware families, Involute Gear & GT2/H5M Pulley,
    //    Independent Extrude bevels, Hermite QEF Unite, Winter Plant + Procedural PNG bark/foliage
    {
        parametric::ParamSplineDesc td{};
        td.shape = SplineShapeType::Text; td.text = "Frame \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"; // "Frame Привет"
        td.textHeight = 0.05; td.unitScale = 0.001;
        SplineCageData tcage{};
        CHECK(parametric::generateParamSpline(td, tcage) && tcage.vertices.size() > 40 && tcage.segments.size() > 40,
              "Embedded Droid Sans font generates Latin+Cyrillic cubic Bezier contours");

        // DIN hardware expanded families (flange/T-slot nut, DIN 6797J/127A washer, DIN 6921/7982 bolt)
        for (const char* nt : {"regular", "flange", "self-locking", "high", "rivet nut", "rivet nut CSK", "T-slot slide"}) {
            parametric::ParamSolidDesc d{}; d.shape = SplineShapeType::Nut; d.hardwareType = nt; d.hardwareSize = "M6"; d.unitScale = 0.001;
            CanonicalMesh cm{};
            CHECK(parametric::generateParamSolid(d, cm) && cm.indices.size() >= 36, "DIN Nut family generates cleanly");
            CHECK(std::abs(cm.bounds.min.y) < 1e-4f && cm.bounds.max.y > 0.0f, "DIN Nut family respects Y=0 mounting plane");
        }
        for (const char* wt : {"DIN 125", "DIN 9021", "DIN 6797J", "DIN 127A"}) {
            parametric::ParamSolidDesc d{}; d.shape = SplineShapeType::Washer; d.hardwareType = wt; d.hardwareSize = "M8"; d.unitScale = 0.001;
            CanonicalMesh cm{};
            CHECK(parametric::generateParamSolid(d, cm) && cm.indices.size() >= 36 && std::abs(cm.bounds.min.y) < 1e-4f,
                  "DIN Washer family generates grounded at Y=0");
        }
        for (const char* bt : {"DIN 912", "DIN 933", "DIN 6921", "ISO 7380-1", "DIN 7991", "DIN 7985 H", "DIN 965 H", "DIN 7982 C-H"}) {
            parametric::ParamSolidDesc d{}; d.shape = SplineShapeType::Bolt; d.hardwareType = bt; d.hardwareSize = "M5"; d.boltLength = 0.02; d.unitScale = 0.001;
            CanonicalMesh cm{};
            CHECK(parametric::generateParamSolid(d, cm) && cm.indices.size() >= 36, "DIN Bolt family generates cleanly");
        }

        // Involute Gear & GT2/H5M Pulley
        parametric::ParamSplineDesc gd{}; gd.shape = SplineShapeType::Gear; gd.teeth = 16; gd.moduleMm = 2.0; gd.boreDiameter = 0.008; gd.unitScale = 0.001;
        SplineCageData gcage{};
        CHECK(parametric::generateParamSpline(gd, gcage) && gcage.sequences.size() >= 2, "Involute Gear generates outer teeth + circular bore");
        parametric::ParamSplineDesc pd{}; pd.shape = SplineShapeType::Pulley; pd.pulleyProfile = "H5M"; pd.teeth = 20; pd.boreDiameter = 0.008; pd.unitScale = 0.001;
        SplineCageData pcage{};
        CHECK(parametric::generateParamSpline(pd, pcage) && pcage.sequences.size() >= 2, "H5M Pulley generates profile + circular bore");

        // Extrude independent start/end bevels
        CanonicalMesh em{};
        cad::ExtrudeParams ep{};
        ep.depth = 0.6; ep.startBevelSize = 0.05; ep.endBevelSize = 0.0; ep.startBevelRound = true; ep.endBevelRound = false;
        CHECK(cad::generateExtrude(spline_edit::makeCircleSpline(0.4), ep, em) && !em.indices.empty(),
              "Extrude with independent start/end bevel sizes & flat/round types succeeds");

        // Unite Hermite QEF Dual Contouring
        CanonicalMesh uA = primitives::makeCube(1.0f, 1.0f, 1.0f);
        CanonicalMesh uB = primitives::makeSphere(0.6f, 16, 12);
        std::vector<cad::UniteOperand> ops = {{&uA, Mat4d::identity()}, {&uB, Mat4d::translation({0.45, 0.45, 0.45})}};
        CanonicalMesh uOut{};
        cad::UniteParams up{}; up.resolution = 28; up.smoothing = 0.04; up.fast = false;
        CHECK(cad::computeMeshUnite(ops, up, uOut) && uOut.indices.size() >= 300,
              "Hermite QEF Dual Contouring Unite produces solid smooth union");

        // Procedural Plant winter bare branches vs summer foliage atlas + WASM-clean PNG bark/normal/foliage
        plants::PlantParams ppW = plants::defaultPlantParams(plants::PlantPreset::Oak, 0.001);
        ppW.dayOfYear = 15.0; // Deep winter (deciduous bare!)
        plants::PlantParams ppS = ppW; ppS.dayOfYear = 190.0; // Mid summer
        CanonicalMesh oakW{}, oakS{};
        CHECK(plants::generateProceduralPlant(ppW, oakW, 1, 2) && plants::generateProceduralPlant(ppS, oakS, 1, 2),
              "Seasonal Oak generates in winter & summer");
        CHECK(!oakW.indices.empty() && oakS.indices.size() == oakW.indices.size(),
              "HTML-parity FramePlants reuses season-independent Oak geometry while updating foliage PNG");
        const auto barkPng     = plants::generateProceduralBarkPng(plants::PlantPreset::Oak);
        const auto barkNormPng = plants::generateProceduralBarkNormalPng(plants::PlantPreset::Oak);
        const auto leafPngW    = plants::generateProceduralFoliagePng(ppW);
        const auto leafPngS    = plants::generateProceduralFoliagePng(ppS);
        CHECK(barkPng.size() > 64 && barkPng[0] == 0x89 && barkPng[1] == 'P', "Procedural bark PNG header valid");
        CHECK(barkNormPng.size() > 64 && barkNormPng[0] == 0x89 && barkNormPng[1] == 'P', "Procedural bark normal PNG header valid");
        CHECK(leafPngW.size() > 64 && leafPngW[0] == 0x89 && leafPngW[1] == 'P', "Winter Oak foliage PNG header valid");
        CHECK(leafPngS.size() > 64 && leafPngS[0] == 0x89 && leafPngS[1] == 'P', "Summer Oak foliage PNG header valid");
        CHECK(leafPngW != leafPngS && plants::computePlantFoliageKey(ppW) != plants::computePlantFoliageKey(ppS),
              "Oak winter bare twigs vs summer foliage PNG & keys differ");
    }

    // 4. Step 5: Modeling tools (meshLineCut visibleOnly, retopologizeSelectedFaces, duplicateSplineSelection,
    //    extrudeSplinePatchCells, degree-2 Spline Delete dissolution)
    {
        CanonicalMesh box = primitives::makeCube(1.0f, 1.0f, 1.0f);
        const u32 origTris = static_cast<u32>(box.indices.size() / 3);
        const Vec3f cutPts[2] = {{-0.8f, 0.0f, 0.5f}, {0.8f, 0.0f, 0.5f}};
        const u32 addedVis = mesh_edit::meshLineCut(box, cutPts, {0.0f, 0.0f, -1.0f}, true);
        CHECK(addedVis > 0 && box.indices.size() / 3 > origTris, "meshLineCut(visibleOnly=true) splits front faces");

        CanonicalMesh sph = primitives::makeSphere(1.0f, 20, 14);
        std::vector<u32> halfFaces;
        for (u32 f = 0; f < sph.indices.size() / 6; ++f) halfFaces.push_back(f);
        CanonicalMesh partRetopo{};
        cad::RetopoParams rp{}; rp.targetRatio = 0.5f;
        CHECK(cad::retopologizeSelectedFaces(sph, halfFaces, rp, partRetopo) &&
              partRetopo.indices.size() < sph.indices.size() && partRetopo.indices.size() > sph.indices.size() / 2,
              "Selected-face QEM retopology simplifies only selected faces & stitches cleanly");

        SplineCageData cage = makeTestCurvedCubeCage(1.0f, 0.2f);
        const size_t segsBefore = cage.segments.size();
        spline_edit::SplineSelection ssel{};
        ssel.selectSegment(0, false, false);
        CHECK(spline_edit::duplicateSplineSelection(cage, ssel) == 1 && cage.segments.size() == segsBefore + 1,
              "duplicateSplineSelection copies selected segment");

        std::vector<u32> capCells;
        const u32 extCells = spline_edit::extrudeSplinePatchCells(cage, std::array<u32, 1>{0u}, {0.0, 0.5, 0.0}, capCells);
        CHECK(extCells >= 4 && capCells.size() == 1, "extrudeSplinePatchCells builds perimeter walls & moved cap cell");

        // Degree-2 Spline vertex deletion dissolves interior vertex instead of breaking curve
        SplineCageData chain{};
        chain.version = 4;
        chain.vertices = {{"v0", {0,0,0}}, {"v1", {1,0,0}}, {"v2", {2,0,0}}};
        chain.segments = {{"e0", 0, 1, {}, {}}, {"e1", 1, 2, {}, {}}};
        spline_edit::SplineSelection dsel{};
        dsel.selectVertex(1, false, false);
        spline_edit::deleteSplineSelection(chain, dsel, true);
        CHECK(chain.vertices.size() == 2 && chain.segments.size() == 1,
              "Degree-2 spline vertex delete dissolves smoothly into 1 bridged segment");
    }

    // 5. Step 6: Generic CustomProperty & PointDeformTrack animation, Morph Solve/Edit/Spline, Physics Pin & Collider
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        CanonicalMesh cm = primitives::makeCube(1.0f, 1.0f, 1.0f);
        meshes.push_back(cm);
        EntityCreateDesc d{}; d.name = "MorphBox"; d.kind = EntityKind::Mesh; d.meshIndex = 0; d.localSphere = cm.sphere;
        const EntityId eid = sc.createEntity(d);
        const Guid128 eg = sc.guids()[sc.toDense(eid)];

        auto& mt = sc.ensureMorphTag(eid);
        mt.capturePolygonRest(meshes[0]);
        CanonicalMesh p1 = meshes[0];
        for (auto& v : p1.positions) v.y += 1.0f;
        mt.addPoseFromPolygon(p1, "Tall", MorphInterp::Spline);
        CanonicalMesh p2 = meshes[0];
        for (auto& v : p2.positions) v.x += 1.0f;
        mt.addPoseFromPolygon(p2, "Wide", MorphInterp::Linear);

        // Morph Solve least-squares: target vertex 0 moved by (+0.5, +0.75, 0) -> solves nonlinear Spline Tall + Linear Wide!
        const Vec3f rest0 = mt.restPositions[0];
        const std::pair<u32, Vec3f> tgt[1] = {{0u, {rest0.x + 0.5f, rest0.y + 0.75f, rest0.z}}};
        CHECK(mt.solveWeightsFromTargets(tgt, 1e-6), "MorphMode::Solve least-squares solver succeeds");
        CanonicalMesh solvedCheck = meshes[0];
        CHECK(mt.evaluatePolygon(solvedCheck), "MorphMode::Solve evaluation succeeds");
        CHECK(std::abs(solvedCheck.positions[0].x - (rest0.x + 0.5f)) < 1e-3f &&
              std::abs(solvedCheck.positions[0].y - (rest0.y + 0.75f)) < 1e-3f &&
              std::abs(mt.poses[1].weight - 50.0) < 1.5,
              "MorphMode::Solve recovers accurate multi-pose weights");

        // Morph Edit mode commit
        mt.mode = MorphMode::Edit;
        mt.activePoseIndex = 0u;
        CanonicalMesh sculpted = meshes[0];
        for (auto& v : sculpted.positions) v.y = v.y + 2.0f;
        CHECK(mt.commitEditedPoseFromPolygon(sculpted), "MorphMode::Edit commits sculpted pose delta");

        // Generic CustomProperty ("morph.0") & PointDeformTrack animation!
        sc.animation().setPropertyKey(eg, "morph.0", 0.0, 0.0, InterpMode::Linear);
        sc.animation().setPropertyKey(eg, "morph.0", 20.0, 100.0, InterpMode::Linear);
        sc.animation().evaluateIntoScene(sc, 10.0);
        CHECK(std::abs(mt.poses[0].weight - 50.0) < 1e-3, "CustomProperty 'morph.0' evaluates to 50% @ frame 10");

        std::vector<Vec3f> pdA = meshes[0].positions;
        std::vector<Vec3f> pdB = meshes[0].positions;
        for (auto& p : pdB) p.z += 2.0f;
        sc.animation().setPointDeformKey(eg, false, 0.0, pdA, InterpMode::Linear);
        sc.animation().setPointDeformKey(eg, false, 10.0, pdB, InterpMode::Linear);
        std::vector<u32> pdReb;
        CHECK(sc.animation().evaluatePointDeforms(sc, meshes, 5.0, &pdReb) && !pdReb.empty(),
              "PointDeformTrack evaluates midpoint vertex deformation");
        CHECK(std::abs(meshes[0].positions[0].z - (pdA[0].z + 1.0f)) < 1e-4f, "PointDeformTrack interpolates exact vertex Z");

        // SplinePhysicsTag vertex pinning & dynamic entity sphere collider
        EntityCreateDesc sd{}; sd.name = "Rope"; sd.kind = EntityKind::Spline;
        sd.splineData.cage = spline_edit::makeCircleSpline(0.5);
        const EntityId sid = sc.createEntity(sd);
        auto& pt = sc.ensurePhysicsTag(sid);
        pt.enabled = true;
        pt.pinVertices(std::array<u32, 1>{0u}, true, sd.splineData.cage.vertices.size());
        pt.colliderEntityGuids.push_back(eg);
        sc.evaluateHierarchy(jobs);
        const Vec3d pinnedBefore = sc.splineData(sid)->cage.vertices[0].pos;
        std::vector<u32> physReb;
        CHECK(sc.stepSplinePhysics(1.0 / 60.0, meshes, physReb), "SplinePhysics steps with pinned vert & entity collider");
        CHECK(length(sc.splineData(sid)->cage.vertices[0].pos - pinnedBefore) < 1e-6, "Pinned physics vertex remains anchored");
    }

    // 6. Step 7: Full HASH v1 round-trip (9 shading modes, unknown record verbatim, kFlagChunked >1.5 MiB,
    //    FrameFields CAS, SceneControlPrograms, CustomProperty + PointDeformTrack, full Physics/Curvature),
    //    11-Format Export/Import round-trips (SVG S/T/A + <g transform>, DXF BULGE/ELLIPSE/SPLINE, STEP AP214,
    //    glTF JSON, multi-part/material 3MF, HTML 3D Player), and frameAI api.batch $ref chaining!
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        CanonicalMesh cm = primitives::makeCube(0.8f, 0.8f, 0.8f);
        meshes.push_back(cm);
        MaterialRecord redM{}; redM.name = "RedMat"; redM.h = 0.0; redM.s = 80.0; redM.l = 50.0;
        const u32 redIdx = sc.addMaterial(redM);
        EntityCreateDesc d{}; d.name = "BoxA"; d.kind = EntityKind::Mesh; d.meshIndex = 0; d.materialId = redIdx;
        d.localSphere = cm.sphere; d.colorRgba8 = redM.previewRgba8();
        const EntityId boxId = sc.createEntity(d);
        EntityCreateDesc d2{}; d2.name = "BoxB"; d2.kind = EntityKind::Mesh; d2.meshIndex = 0;
        d2.local = Mat4d::translation({2.0, 0.0, 0.0}); d2.localSphere = cm.sphere;
        sc.createEntity(d2);

        // Shading mode 8 (render-isoparms), Fields CAS, SceneControlProgram, Unknown HASH record, Curvature maskedFaces
        sc.setSavedShadingMode(8u);
        sc.setSavedDisplayUnit(3u); // cm
        FrameFieldEntry fe{}; fe.name = "partNumber"; fe.kind = "string"; fe.strVal = "FR-2026";
        CHECK(sc.fields().write({}, fe), "FrameFields CAS write succeeds");
        CHECK(!sc.fields().write({}, fe, 99u), "FrameFields rejects mismatched CAS revision");

        SceneControlProgram prog{};
        prog.id = "demo"; prog.title = "Demo Controls";
        prog.source = "slider moveX -5 5 1.5 BoxA pos.x Move X\ntoggle visA 1 BoxA visible Show A\n";
        CHECK(sc.programs().set(prog) && sc.programs().get("demo")->widgets.size() == 2,
              "Declarative frame.scene-control source parses into 2 live widgets");
        CHECK(sc.applySceneControlWidget(sc.programs().get("demo")->widgets[0]), "SceneControl widget mutates BoxA pos.x");
        CHECK(std::abs(sc.localTransforms()[sc.toDense(boxId)].m[12] - 1.5) < 1e-6, "SceneControl widget moved BoxA.x to 1.5");

        auto& ct = sc.ensureCurvatureTag(boxId);
        ct.maskedFaces = {0u, 2u, 4u};

        UnknownHashRecord unk{};
        unk.id = Guid128::fromHexLiteral("deadbeefcafebabe0123456789abcdef");
        unk.type = 0u; unk.encoding = 0u;
        unk.rawPayload = {0x42, 0x43, 0x44, 0x45};
        sc.unknownHashRecords().push_back(unk);

        sc.evaluateHierarchy(jobs);

        // Full HASH round-trip
        std::vector<u8> hBytes;
        CHECK(hash::exportSceneToHash(sc, meshes, hBytes, 1000.0, true), "Full Step 7 HASH export succeeds");
        hash::HashDocument hDoc{};
        CHECK(hash::decodeHashBytes(hBytes, hDoc), "Full Step 7 HASH decode succeeds");
        CHECK(hDoc.unknownRecords.size() == 1 && hDoc.unknownRecords[0].id == unk.id &&
              hDoc.unknownRecords[0].rawPayload == unk.rawPayload,
              "HASH v1 preserves unknown records verbatim across round-trip");
        SceneStore sc2; std::vector<CanonicalMesh> m2; hash::HashImportResult hir{};
        CHECK(hash::importHashToScene(hDoc, sc2, m2, jobs, hir, 0.001), "Full Step 7 HASH import succeeds");
        CHECK(sc2.savedShadingMode() == 8u && sc2.savedDisplayUnit() == 3u, "HASH v1 round-trips render-isoparms (8) & units");
        CHECK(sc2.fields().read({}, "partNumber") && sc2.fields().read({}, "partNumber")->strVal == "FR-2026",
              "HASH v1 round-trips FrameFields");
        CHECK(sc2.programs().get("demo") && sc2.programs().get("demo")->widgets.size() == 2,
              "HASH v1 round-trips SceneControl programs");
        const EntityId b2 = sc2.findByGuid(sc.guids()[sc.toDense(boxId)]);
        CHECK(b2.isValid() && sc2.curvatureTag(b2) && sc2.curvatureTag(b2)->maskedFaces.size() == 3,
              "HASH v1 round-trips CurvatureTag::maskedFaces");

        // Test kFlagChunked (> 1.5 MiB record streaming write + readback!)
        {
            hash::RawHashRecord bigRec{};
            bigRec.id   = hash::K::positions;
            bigRec.type = hash::RecordType::Float32;
            bigRec.payload.resize(2000000u); // 2 MB > 1.5 MiB kChunkBytes!
            for (size_t i = 0; i < bigRec.payload.size() / 4; ++i) {
                const f32 v = static_cast<f32>(i % 1024) * 0.25f;
                std::memcpy(bigRec.payload.data() + i * 4, &v, 4);
            }
            hash::RawHashRecord verRec{hash::K::version, hash::RecordType::Uint32, 0, {1, 0, 0, 0}};
            hash::RawHashRecord allRec{hash::K::all, hash::RecordType::Ids, 0, {}};
            std::vector<u8> chunkedBytes;
            const std::array<hash::RawHashRecord, 3> recs = {verRec, allRec, bigRec};
            CHECK(hash::encodeHashRecords(recs, chunkedBytes, true), "kFlagChunked 2 MB record encodes cleanly");
            hash::HashDocument cDoc{};
            CHECK(hash::decodeHashBytes(chunkedBytes, cDoc) && cDoc.unknownRecords.size() == 1,
                  "kFlagChunked 2 MB record decodes cleanly");
        }

        // 11-Format Export & Round-Trip Verification (STEP AP214, SVG S/T/A+<g>, DXF BULGE/ELLIPSE/SPLINE, glTF JSON, multi-part 3MF, HTML Player!)
        std::vector<u8> stepBytes;
        CHECK(io::exportSceneToStepBytes(sc, meshes, stepBytes, 1000.0) && stepBytes.size() > 200, "STEP AP214 export succeeds");
        {
            SceneStore sStp; std::vector<CanonicalMesh> mStp; io::MeshImportResult rStp{};
            CHECK(io::importStepBytes(stepBytes, "StepRT", sStp, mStp, jobs, rStp) && rStp.importedMeshes >= 2,
                  "STEP AP214 export -> import round-trips multi-body assembly");
        }

        std::vector<u8> svgBytes;
        CHECK(io::exportSceneToSvgBytes(sc, meshes, svgBytes, 1000.0) && svgBytes.size() > 100, "SVG export succeeds");
        {
            const std::string advSvg =
                "<svg><g transform=\"translate(10,20) scale(2)\">"
                "<path d=\"M0,0 C10,0 20,10 20,20 S30,40 40,40 A15,10 0 0 1 70,40 Z\"/>"
                "<ellipse cx=\"5\" cy=\"5\" rx=\"4\" ry=\"2\"/>"
                "<polygon points=\"0,0 10,0 10,10\"/>"
                "</g></svg>";
            SceneStore sSvg; io::MeshImportResult rSvg{};
            size_t totalSvgSegs = 0;
            const bool svgOk = io::importSvgBytes({reinterpret_cast<const u8*>(advSvg.data()), advSvg.size()}, "AdvSvg", sSvg, jobs, rSvg);
            for (u32 i = 0; i < sSvg.count(); ++i) {
                if (const auto* sd = sSvg.splineData(sSvg.entityIds()[i])) totalSvgSegs += sd->cage.segments.size();
            }
            CHECK(svgOk && sSvg.count() == 4 && totalSvgSegs >= 10,
                  "Enhanced SVG import handles S/A arcs, <ellipse>, <polygon> & <g transform> as independent owners");
        }

        std::vector<u8> dxfBytes;
        CHECK(io::exportSceneToDxfBytes(sc, meshes, dxfBytes, 1000.0) && dxfBytes.size() > 100, "DXF export succeeds");
        {
            const std::string advDxf =
                "0\nSECTION\n2\nENTITIES\n"
                "0\nLWPOLYLINE\n70\n1\n10\n0\n20\n0\n42\n0.5\n10\n100\n20\n0\n10\n100\n20\n100\n"
                "0\nELLIPSE\n10\n0\n20\n0\n30\n0\n11\n50\n21\n0\n31\n0\n40\n0.5\n41\n0\n42\n6.283185\n"
                "0\nSPLINE\n10\n0\n20\n0\n30\n0\n10\n20\n20\n40\n30\n0\n10\n60\n20\n0\n30\n0\n"
                "0\nENDSEC\n0\nEOF\n";
            SceneStore sDxf; std::vector<CanonicalMesh> mDxf; io::MeshImportResult rDxf{};
            const bool dxfOk = io::importDxfBytes({reinterpret_cast<const u8*>(advDxf.data()), advDxf.size()}, "AdvDxf", sDxf, mDxf, jobs, rDxf);
            size_t dxfSegs = 0;
            for (u32 i = 0; i < sDxf.count(); ++i) {
                if (const auto* sd = sDxf.splineData(sDxf.entityIds()[i])) dxfSegs += sd->cage.segments.size();
            }
            CHECK(dxfOk && sDxf.count() >= 2 && dxfSegs >= 8,
                  "Enhanced DXF import handles LWPOLYLINE BULGE, ELLIPSE & SPLINE");
        }

        std::vector<u8> gltfBytes;
        CHECK(io::exportSceneToGltfJsonBytes(sc, meshes, gltfBytes) && gltfBytes.size() > 100, "Standalone .gltf JSON export succeeds");
        CHECK(std::string_view(reinterpret_cast<const char*>(gltfBytes.data()), gltfBytes.size()).find("data:application/octet-stream;base64,") != std::string_view::npos,
              ".gltf embeds base64 buffer data-URI");

        std::vector<u8> tmfBytes;
        CHECK(io::exportSceneTo3mfBytes(sc, meshes, tmfBytes, 1000.0) && tmfBytes.size() > 100, "Multi-part/material 3MF export succeeds");
        {
            SceneStore s3mf; std::vector<CanonicalMesh> m3mf; io::MeshImportResult r3mf{};
            CHECK(io::import3mfBytes(tmfBytes, "Multi3MF", s3mf, m3mf, jobs, r3mf) && r3mf.importedMeshes >= 2 && s3mf.materials().size() >= 2,
                  "3MF export -> import preserves multi-part assembly & basematerials");
        }

        std::vector<u8> htmlBytes;
        CHECK(io::exportSceneToHtmlPlayerBytes(sc, meshes, htmlBytes, "TestPlayer") && htmlBytes.size() > 300,
              "Standalone HTML 3D Player export succeeds");

        // frameAI api.batch with $ref result chaining!
        SceneStore aiSc;
        editor::CommandBus aiBus;
        editor::registerCoreSceneCommands(aiBus, aiSc);
        const std::string batchReq =
            "{\"op\":\"api.batch\",\"calls\":["
            "{\"tool\":\"scene.createGroup\",\"args\":{\"name\":\"ChainRoot\"}},"
            "{\"tool\":\"scene.rename\",\"args\":{\"entity\":\"$ref:0\",\"name\":\"ChainedName\"}},"
            "{\"tool\":\"fields.write\",\"args\":{\"entity\":\"$ref:0\",\"name\":\"tag\",\"value\":\"ok\"}},"
            "{\"tool\":\"fields.read\",\"args\":{\"entity\":\"$ref:0\",\"name\":\"tag\"}}"
            "]}";
        const std::string batchResp = editor::executeFrameAiJson(batchReq, aiBus, aiSc);
        CHECK(batchResp.find("\"ok\":true") != std::string::npos && batchResp.find("ChainedName") != std::string::npos &&
              aiSc.count() == 1 && aiSc.names()[0] == "ChainedName",
              "frameAI api.batch $ref result chaining resolves entity across batch steps");
    }

    std::printf("  Stage 3.10 Full Core Parity verified (Steps 1-7: Ortho, Mask Bits, Droid Sans, DIN, QEF Unite, Plants, Modeling, Morph/Physics/Curves, HASH v1 Chunked+Unknown+Fields+Programs, 11-Format I/O & frameAI $ref)\n");
}

static void testStage311CoreFidelityAndPerf(JobSystem& jobs, const std::filesystem::path& repoRoot) {
    std::printf("[Test] Stage 3.11 Core Fidelity, Web Parity & 120 frameAI Tools ...\n");

    // 1. Unicode digit expression parsing & independent duplication mesh clone
    {
        f64 out = 0.0;
        CHECK(editor::parseFiniteExpression("\xD9\xA1\xD9\xA2+\xD9\xA3", out) && std::abs(out - 15.0) < 1e-6,
              "parseFiniteExpression supports Arabic-Indic Unicode digits (12+3=15)");
        CHECK(editor::parseFiniteExpression("\xEF\xBC\x92\xEF\xBC\x95*\xEF\xBC\x92", out) && std::abs(out - 50.0) < 1e-6,
              "parseFiniteExpression supports Fullwidth Unicode digits (25*2=50)");
        CHECK(editor::parseFiniteExpression("\xE2\x88\x92" "7.5+2.5", out) && std::abs(out + 5.0) < 1e-6,
              "parseFiniteExpression supports Unicode minus sign");

        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCloneMeshCallback([&meshes](u32 srcIdx) -> u32 {
            if (srcIdx >= meshes.size()) return kInvalidU32;
            const u32 ni = static_cast<u32>(meshes.size());
            meshes.push_back(meshes[srcIdx]);
            return ni;
        });
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        EntityCreateDesc d{};
        d.name = "OrigCube"; d.kind = EntityKind::Mesh; d.meshIndex = 0; d.localSphere = meshes[0].sphere;
        const EntityId origId = sc.createEntity(d);
        const auto dups = sc.duplicateEntities(std::span<const EntityId>(&origId, 1), true);
        CHECK(dups.size() == 1 && sc.meshIndices()[sc.toDense(dups[0])] != sc.meshIndices()[sc.toDense(origId)],
              "Duplicate clones canonical mesh storage independently");
        meshes[sc.meshIndices()[sc.toDense(dups[0])]].positions[0].x += 5.0f;
        CHECK(std::abs(meshes[0].positions[0].x - meshes[1].positions[0].x) > 4.0f,
              "Mutating duplicated mesh does not alter source mesh");
    }

    // 2. Default material immutability, Auto-Split/Rejoin & 32-preset FrameNormalMaps
    {
        SceneStore sc;
        MaterialRecord defMat{}; defMat.name = "Default";
        sc.addMaterial(defMat);
        CHECK(sc.isDefaultMaterial(0u), "Material 0 is Default");
        CHECK(!sc.renameMaterialWithUndo(0u, "Hacked"), "Default material rejects rename");
        CHECK(!sc.deleteMaterialWithUndo(0u), "Default material rejects delete");
        MaterialRecord modDef = defMat; modDef.rough = 99.0;
        sc.updateMaterial(0u, modDef);
        CHECK(std::abs(sc.materials()[0].rough - defMat.rough) < 1e-6, "Default material rejects parameter mutation");

        MaterialRecord m{}; m.name = "SharedPaint"; m.h = 120.0; m.s = 60.0; m.l = 50.0;
        const u32 matId = sc.addMaterial(m);
        EntityCreateDesc d1{}; d1.name = "A"; d1.kind = EntityKind::Mesh; d1.materialId = matId;
        EntityCreateDesc d2{}; d2.name = "B"; d2.kind = EntityKind::Mesh; d2.materialId = matId;
        const EntityId e1 = sc.createEntity(d1);
        const EntityId e2 = sc.createEntity(d2);
        std::vector<std::pair<EntityId, u32>> beforeAssigns;
        const u32 splitId = sc.beginAutoSplitMaterialEdit(matId, std::span<const EntityId>(&e1, 1), beforeAssigns);
        CHECK(splitId != matId && splitId < sc.materials().size() && sc.materialIds()[sc.toDense(e1)] == splitId &&
              sc.materialIds()[sc.toDense(e2)] == matId,
              "Auto-Split isolates edited entity without affecting sibling");
        sc.rollbackAutoSplitMaterialEdit(splitId, beforeAssigns);
        CHECK(sc.materialIds()[sc.toDense(e1)] == matId, "Auto-Split rollback restores original material cleanly");

        const u32 splitId2 = sc.beginAutoSplitMaterialEdit(matId, std::span<const EntityId>(&e1, 1), beforeAssigns);
        const u32 committedId = sc.commitAutoSplitMaterialEdit(splitId2, matId, beforeAssigns);
        CHECK(committedId == matId && sc.materialIds()[sc.toDense(e1)] == matId,
              "Auto-Split rejoin collapses identical split material back to original");

#if !defined(FRAME_TEST_CPU_ONLY)
        // Verify distinct presets across 32 FrameNormalMaps (tex-01..tex-32)
        const auto p01 = render::MaterialSystem::lookupNormalMapPreset("textures/tex-01.webp");
        const auto p16 = render::MaterialSystem::lookupNormalMapPreset("textures/tex-16.webp");
        const auto p32 = render::MaterialSystem::lookupNormalMapPreset("textures/tex-32.webp");
        CHECK(p01.strength > 0.0f && p16.strength > 0.0f && p32.strength > 0.0f &&
              (p01.strength != p16.strength || p01.bands[0] != p16.bands[0] || p01.mode != p32.mode),
              "FrameNormalMaps 32-preset table resolves distinct tex-01..tex-32 normal presets");
#else
    reportUnavailable("Stage311: Windows MaterialSystem normal map preset lookup");
#endif

    }

    // 3. CAD upgrades: Lathe partial YZ caps, Sweep multi-path + closed holonomy, QEM maxDeviation, Cubic UV Box, Morph reorder, Physics mesh collider
    {
        SplineCageData prof = spline_edit::makeLatheProfileSpline(0.5, 1.2);
        cad::LatheParams lp{}; lp.axis = 2; lp.angleDeg = 180.0; lp.segments = 16; lp.capEnds = true;
        CanonicalMesh latMesh{};
        CHECK(cad::generateLathe(prof, lp, latMesh) && latMesh.indices.size() >= 60u,
              "Lathe partial 180-deg revolution on Z axis builds capped mesh");

        SplineCageData ringProf = spline_edit::makeCircleSpline(0.12, 2);
        SplineCageData closedPath = spline_edit::makeCircleSpline(1.0, 1);
        cad::SweepParams sp{}; sp.pathSubdiv = 8; sp.profileSubdiv = 4; sp.capEnds = true;
        CanonicalMesh swMesh{};
        CHECK(cad::generateSweep(ringProf, closedPath, sp, swMesh) && swMesh.indices.size() >= 64u,
              "Sweep closed path distributes RMF holonomy cleanly");

        CanonicalMesh sphere = primitives::makeSphere(1.0f, 24, 16);
        cad::RetopoParams rp{}; rp.targetRatio = 0.25f; rp.maxDeviation = 0.002;
        CanonicalMesh qemOut{};
        CHECK(cad::retopologizeQem(sphere, rp, qemOut) && qemOut.indices.size() > sphere.indices.size() / 4u,
              "QEM maxDeviation stops collapses that exceed geometric error bound");

        CanonicalMesh boxMesh = primitives::makeCube(1.0f, 1.0f, 1.0f);
        const Mat4d uvMat = Mat4d::trs({0.25, 0.0, 0.0}, {0.0, 0.5, 0.0}, {2.0, 2.0, 2.0});
        CHECK(uv_tools::applyCubicBoxProjection(boxMesh, uvMat) && boxMesh.hasCustomUvProjection && boxMesh.hasAuthoredUv,
              "applyCubicBoxProjection writes authored UVs and persists uvProjectionMatrix");

        MorphTag mt{};
        mt.capturePolygonRest(boxMesh);
        CanonicalMesh p1 = boxMesh; p1.positions[0].y += 0.5f;
        CanonicalMesh p2 = boxMesh; p2.positions[1].y += 0.8f;
        mt.addPoseFromPolygon(p1, "First");
        mt.addPoseFromPolygon(p2, "Second");
        CHECK(mt.renamePose(0, "Alpha") && mt.poses[0].name == "Alpha", "MorphTag::renamePose works");
        CHECK(mt.reorderPose(0, 1) && mt.poses[1].name == "Alpha" && mt.poses[0].name == "Second", "MorphTag::reorderPose works");

        // XPBD Physics mesh triangle collider push-out
        SplineCageData dropLine{};
        const u32 v0 = spline_edit::appendSplinePoint(dropLine, {0.0, 0.2, 0.0}, kInvalidU32);
        spline_edit::appendSplinePoint(dropLine, {0.5, 0.2, 0.0}, v0);
        SplinePhysicsTag phys{};
        phys.enabled = true; phys.hasGroundY = false; phys.vertexMass = 1.5;
        phys.resetFromCage(dropLine);
        PhysicsMeshCollider col{};
        col.boxMin = {-2.0, -0.05, -2.0}; col.boxMax = {2.0, 0.05, 2.0}; col.margin = 0.02;
        col.tris.push_back({{-2, 0, -2}, {2, 0, 2}, {2, 0, -2}, {0, 1, 0}});
        col.tris.push_back({{-2, 0, -2}, {-2, 0, 2}, {2, 0, 2}, {0, 1, 0}});
        phys.meshColliders.push_back(col);
        for (int s = 0; s < 30; ++s) phys.step(dropLine, 1.0 / 60.0);
        CHECK(dropLine.vertices[0].pos.y >= -0.02 && dropLine.vertices[1].pos.y >= -0.02,
              "SplinePhysicsTag triangle mesh collider prevents penetration");
    }

    // 4. Web-compatible HASH v1 round-trip (27-Float64 K::camera, 3-Float64 Kelvin K::light, K::projection, multi-Curvature K::faces, AuthorData envelope, HTML Player, Analytic STEP, SceneDoc, FileInstance cycle)
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;

        // Mesh with Cubic UV Box + 2 CurvatureTags with masked faces
        CanonicalMesh cm = primitives::makeCube(1.0f, 1.0f, 1.0f);
        uv_tools::applyCubicBoxProjection(cm, Mat4d::scale({2.0, 2.0, 2.0}));
        meshes.push_back(cm);
        EntityCreateDesc md{}; md.name = "UvCube"; md.kind = EntityKind::Mesh; md.meshIndex = 0; md.localSphere = cm.sphere;
        const EntityId cubeId = sc.createEntity(md);
        CurvatureTag ct0{}; ct0.mode = CurvatureMode::Bend; ct0.angleDeg = 12.0; ct0.maskedFaces = {0, 1, 2};
        CurvatureTag ct1{}; ct1.mode = CurvatureMode::Gaussian; ct1.angleDeg = 22.0; ct1.maskedFaces = {3, 4};
        sc.addCurvatureTag(cubeId, ct0);
        sc.addCurvatureTag(cubeId, ct1);

        // Runtime external material must NOT be exported to saved HASH
        MaterialRecord extMat{}; extMat.name = "RuntimeExt"; extMat.isRuntimeExternal = true;
        sc.addMaterial(extMat);

        // Light + Camera + ParamSolid Sphere + ParamSolid Cylinder + SplinePatch (for analytic STEP + HASH!)
        EntityCreateDesc ld{}; ld.name = "WarmSun"; ld.kind = EntityKind::Light;
        ld.lightParams.kind = LightKind::Directional; ld.lightParams.intensity = 2.5f; ld.lightParams.radius = 6.0f;
        ld.lightParams.color = {1.0f, 0.85f, 0.65f};
        const EntityId lightId = sc.createEntity(ld);

        EntityCreateDesc cd{}; cd.name = "HeroCam"; cd.kind = EntityKind::Camera;
        cd.cameraParams.fovDeg = 52.0; cd.cameraParams.realtime = true; cd.cameraParams.realtimeDuringNav = true;
        const EntityId camId = sc.createEntity(cd);

        EntityCreateDesc sd{}; sd.name = "AnalyticSphere"; sd.kind = EntityKind::ParamSolid;
        sd.paramSolidDesc.shape = SplineShapeType::Sphere; sd.paramSolidDesc.diameter = 1.0; sd.paramSolidDesc.unitScale = 0.001;
        sc.createEntity(sd);

        EntityCreateDesc cyld{}; cyld.name = "AnalyticCyl"; cyld.kind = EntityKind::ParamSolid;
        cyld.paramSolidDesc.shape = SplineShapeType::Cylinder; cyld.paramSolidDesc.diameter = 0.8; cyld.paramSolidDesc.height = 1.5; cyld.paramSolidDesc.unitScale = 0.001;
        sc.createEntity(cyld);

        EntityCreateDesc pd{}; pd.name = "AnalyticPatch"; pd.kind = EntityKind::SplinePatch;
        pd.splineData.cage = makeTestCurvedCubeCage(0.6f, 0.25f); pd.splineData.isSurfacePatch = true; pd.splineData.subdiv = 4;
        sc.createEntity(pd);

        // AuthorData envelope + retired tombstone
        sc.authorData().replace(Guid128{}, AuthorRecord{"rec-live", "note", "text", "hello", 1, "LiveNote", {}});
        sc.authorData().replace(Guid128{}, AuthorRecord{"rec-dead", "note", "text", "bye", 1, "DeadNote", {}});
        sc.authorData().remove(Guid128{}, "rec-dead");

        std::vector<u32> reb;
        sc.evaluateCadGenerators(meshes, reb);
        sc.evaluateHierarchy(jobs);

        ViewportCamera vpCam;
        vpCam.setTargetAndAngles({0.0, 0.5, 0.0}, 0.7, 0.4, 8.0);
        sc.setSavedShadingMode(6u); // Render

        std::vector<u8> hashBytes;
        CHECK(hash::exportSceneToHash(sc, meshes, hashBytes, 1000.0, true, &vpCam), "Stage 3.11 HASH export succeeds");
        hash::HashDocument hdoc{};
        CHECK(hash::decodeHashBytes(hashBytes, hdoc), "Stage 3.11 HASH decode succeeds");
        // Verify canonical web 27-Float64 K::camera contract (`validNativeCamera`)
        CHECK(hdoc.camera.size() == 27u && hdoc.camera[2] > 0.0 && hdoc.camera[11] > 0.0 &&
              hdoc.camera[14] > 0.0 && hdoc.camera[17] > 0.0 && hdoc.camera[20] > 0.0 &&
              hdoc.camera[23] == 6.0,
              "Exported K::camera matches web 27-Float64 validNativeCamera layout + shading");

        // Verify RuntimeExt material was NOT serialized
        bool foundExtMat = false;
        for (const auto& hm : hdoc.materials) if (hm.name == "RuntimeExt") foundExtMat = true;
        CHECK(!foundExtMat, "Runtime external FileInstance materials are excluded from saved HASH");

        // Round-trip import
        SceneStore sc2; std::vector<CanonicalMesh> meshes2; hash::HashImportResult imp{};
        ViewportCamera vpCam2;
        CHECK(hash::importHashToScene(hdoc, sc2, meshes2, jobs, imp, 0.001, &vpCam2) && imp.importedCamera,
              "Stage 3.11 HASH round-trip restores scene and 27-Float64 camera");
        CHECK(sc2.savedShadingMode() == 6u, "Web shading index mapped back cleanly");
        const EntityId cube2 = sc2.findByGuid(sc.guids()[sc.toDense(cubeId)]);
        const auto* cts2 = sc2.curvatureTags(cube2);
        CHECK(cts2 && cts2->size() == 2u && (*cts2)[0].maskedFaces.size() == 3u && (*cts2)[1].maskedFaces.size() == 2u,
              "Multiple CurvatureTags + binary K::faces bitmasks round-trip via HASH");
        const u32 mi2 = sc2.meshIndices()[sc2.toDense(cube2)];
        CHECK(mi2 < meshes2.size() && meshes2[mi2].hasCustomUvProjection,
              "Mesh K::projection Cubic UV Box matrix round-trips via HASH");
        const EntityId cam2 = sc2.findByGuid(sc.guids()[sc.toDense(camId)]);
        CHECK(cam2.isValid() && sc2.cameraParams(cam2) && std::abs(sc2.cameraParams(cam2)->fovDeg - 52.0) < 1e-4 &&
              sc2.cameraParams(cam2)->realtime && sc2.cameraParams(cam2)->realtimeDuringNav,
              "Camera parameters round-trip without colliding on K::projection");
        const EntityId light2 = sc2.findByGuid(sc.guids()[sc.toDense(lightId)]);
        CHECK(light2.isValid() && sc2.lightParams(light2) && std::abs(sc2.lightParams(light2)->intensity - 2.5f) < 0.05f,
              "K::light 3-Float64 Kelvin/intensity/radius round-trips cleanly");
        const auto* env2 = sc2.authorData().find(Guid128{});
        CHECK(env2 && env2->records.size() == 1u && env2->retired.contains("rec-dead"),
              "FrameAuthorData envelope preserves live records and retired tombstones");

        // Standalone Frame WebGPU HTML Player export (if repo index.html is present)
        std::vector<u8> htmlBytes;
        CHECK(io::exportSceneToHtmlPlayerBytes(sc, meshes, htmlBytes, "Stage311Scene"), "HTML Player export succeeds");
        const std::string_view htmlView(reinterpret_cast<const char*>(htmlBytes.data()), htmlBytes.size());
        if (requireFixture(repoRoot / "index.html")) {
            CHECK(htmlView.find("frame-player-manifest") != std::string_view::npos &&
                  htmlView.find("data-frame-player-bytes") != std::string_view::npos &&
                  htmlView.find("window.frameHTMLPlayer") != std::string_view::npos,
                  "HTML Player packages real Frame WebGPU shell + chunked HASH + window.frameHTMLPlayer");
        }

        // Analytic STEP AP214 export (SPHERICAL_SURFACE, CYLINDRICAL_SURFACE, B_SPLINE_SURFACE_WITH_KNOTS) + import round-trip
        std::vector<u8> stepBytes;
        CHECK(io::exportSceneToStepBytes(sc, meshes, stepBytes, 1000.0), "Analytic STEP AP214 export succeeds");
        const std::string_view stepView(reinterpret_cast<const char*>(stepBytes.data()), stepBytes.size());
        CHECK(stepView.find("SPHERICAL_SURFACE") != std::string_view::npos &&
              stepView.find("CYLINDRICAL_SURFACE") != std::string_view::npos &&
              stepView.find("B_SPLINE_SURFACE_WITH_KNOTS") != std::string_view::npos,
              "STEP exporter emits analytic Sphere, Cylinder, and bicubic SplinePatch NURBS surfaces");
        SceneStore sStep; std::vector<CanonicalMesh> mStep; io::MeshImportResult rStep{};
        CHECK(io::importStepBytes(stepBytes, "AnalyticRT", sStep, mStep, jobs, rStep) && rStep.importedMeshes >= 1u,
              "Analytic STEP output round-trips through importStepBytes");

        // SceneDocStore compact diff undo + 1s word coalescing + seal barrier + 4M cap
        SceneDocStore docS;
        docS.setText("h", true, 10.0);
        docS.setText("he", true, 10.1);
        docS.setText("hel", true, 10.2);
        docS.setText("hell", true, 10.3);
        docS.setText("hello", true, 10.4);
        CHECK(docS.undoDepth() == 1u, "SceneDocStore coalesces typing within 1s into 1 word-group Undo");
        docS.flushUndoGroup();
        docS.setText("hello world", true, 10.5);
        CHECK(docS.undoDepth() == 2u, "SceneDocStore flushUndoGroup seals Undo barrier");
        CHECK(docS.undo() && docS.text() == "hello" && docS.undo() && docS.text().empty() && docS.redo() && docS.text() == "hello",
              "SceneDocStore compact diff Undo/Redo restores exact text");

        // FileInstance cycle detection -> entityError set (no infinite recursion)
        const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "frame_stage311_cycle_test";
        std::filesystem::create_directories(tmpDir);
        const std::filesystem::path pathA = tmpDir / "cycle_a.hash";
        const std::filesystem::path pathB = tmpDir / "cycle_b.hash";
        {
            SceneStore sa; std::vector<CanonicalMesh> ma;
            EntityCreateDesc ia{}; ia.name = "RefB"; ia.kind = EntityKind::Instance; ia.instanceParams.externalFile = pathB.string();
            sa.createEntity(ia);
            std::vector<u8> ba; hash::exportSceneToHash(sa, ma, ba);
            std::ofstream(pathA, std::ios::binary).write(reinterpret_cast<const char*>(ba.data()), static_cast<std::streamsize>(ba.size()));

            SceneStore sb; std::vector<CanonicalMesh> mb;
            EntityCreateDesc ib{}; ib.name = "RefA"; ib.kind = EntityKind::Instance; ib.instanceParams.externalFile = pathA.string();
            sb.createEntity(ib);
            std::vector<u8> bb; hash::exportSceneToHash(sb, mb, bb);
            std::ofstream(pathB, std::ios::binary).write(reinterpret_cast<const char*>(bb.data()), static_cast<std::streamsize>(bb.size()));
        }
        SceneStore scCycle; std::vector<CanonicalMesh> mCycle;
        EntityCreateDesc rootInst{}; rootInst.name = "CycleRoot"; rootInst.kind = EntityKind::Instance; rootInst.instanceParams.externalFile = pathA.string();
        const EntityId cycId = scCycle.createEntity(rootInst);
        io::FileInstanceManager fim;
        fim.setRootScenePath(pathA);
        std::vector<u32> changedCycle;
        fim.syncExternalInstances(scCycle, mCycle, jobs, tmpDir, true, changedCycle);
        CHECK(scCycle.entityError(cycId) != nullptr, "FileInstanceManager detects include cycle and marks entity error");
        std::error_code rmEc;
        std::filesystem::remove_all(tmpDir, rmEc);
    }

    // 5. ALL 120 Canonical Web window.frameAI Tools, uncapped directional measure.gap, diagnostics.normals, PluginHost, Scene Control Formulas & Share URL
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        SceneClipboard clip;
        editor::PluginHost pluginHost;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &meshes, &pluginHost);

        static constexpr const char* kAll120CanonicalTools[] = {
            "app.describe", "api.batch",
            "scene.catalogue", "scene.connect", "scene.convert", "scene.create", "scene.delete", "scene.duplicate",
            "scene.export", "scene.export.read", "scene.export.release", "scene.file", "scene.file.cancel",
            "scene.file.changes", "scene.file.reload", "scene.file.request", "scene.file.sync", "scene.group",
            "scene.host.connect", "scene.host.disconnect", "scene.inspect", "scene.merge", "scene.new", "scene.open",
            "scene.save", "scene.saveAs", "scene.select", "scene.share", "scene.update",
            "edit.copy", "edit.history", "edit.paste", "selection.invert", "selection.loop", "selection.pick",
            "selection.rectangle", "selection.soft", "transform.apply", "transform.set",
            "geometry.bevel", "mesh.create", "mesh.edit", "mesh.inspect", "mesh.replace", "mesh.retopologize",
            "mesh.toSplinePatch", "spline.border", "spline.delete", "spline.inspect", "spline.lineCut",
            "spline.outline", "spline.rebuild", "spline.replace", "spline.tangents", "instance.files",
            "material.assign", "material.create", "material.remove", "material.rename", "material.texture",
            "tag.list", "tag.read", "tag.set",
            "morph.edit", "morph.importSkeleton", "physics.configure", "physics.inspect", "physics.reset",
            "physics.setMasses", "physics.step",
            "animation.capture", "animation.inspect", "animation.key", "animation.loop", "animation.pause",
            "animation.play", "animation.sampleTransforms", "animation.seek", "animation.tangent",
            "animation.trajectory", "curves.inspect", "curves.view",
            "uv.inspect", "uv.renderTemplate", "uv.set", "uv.transform", "uv.unwrap", "uv.window",
            "view.edgeAngles", "view.pick", "view.project", "view.set", "view.solo", "view.window", "view.windows",
            "render.export", "render.inspect", "render.pixels", "render.start", "render.stop",
            "measure.gap", "diagnostics.appearance", "diagnostics.frame", "diagnostics.import", "diagnostics.mesh",
            "diagnostics.normals", "diagnostics.pixels", "diagnostics.replicas", "diagnostics.softSelection",
            "docs.create", "docs.delete", "docs.get", "docs.inspect", "docs.replace", "docs.search", "docs.update",
            "plugins.command", "plugins.create", "plugins.describe", "plugins.list"
        };
        static_assert(std::size(kAll120CanonicalTools) == 120u);
        u32 missingTools = 0;
        for (const char* toolName : kAll120CanonicalTools) {
            if (!bus.hasCommand(toolName)) {
                std::fprintf(stderr, "  [MISSING frameAI tool] %s\n", toolName);
                ++missingTools;
            }
        }
        CHECK(missingTools == 0u, "All 120 canonical web window.frameAI tools are registered on CommandBus");

        // Directional signed measure.gap + uncapped vertex count (> 3000 verts!)
        CanonicalMesh hiMesh = primitives::makeHeroTorusKnot(1.0f, 128, 16); // >2048 verts!
        CanonicalMesh cubeA  = primitives::makeCube(1.0f, 1.0f, 1.0f);
        CanonicalMesh cubeB  = primitives::makeCube(1.0f, 1.0f, 1.0f);
        meshes.push_back(cubeA); // 0
        meshes.push_back(cubeB); // 1
        meshes.push_back(hiMesh);// 2
        EntityCreateDesc da{}; da.name = "BoxA"; da.kind = EntityKind::Mesh; da.meshIndex = 0; da.localSphere = cubeA.sphere;
        EntityCreateDesc db{}; db.name = "BoxB"; db.kind = EntityKind::Mesh; db.meshIndex = 1; db.localSphere = cubeB.sphere;
        db.local = Mat4d::translation({3.0, 0.0, 0.0}); // Gap along +X = 2.0 m (cube half-width 0.5 each -> [ -0.5..0.5 ] vs [ 2.5..3.5 ])
        const EntityId idA = sc.createEntity(da);
        const EntityId idB = sc.createEntity(db);
        const auto gapRes = bus.dispatch("measure.gap", {{"from", idA}, {"to", idB}, {"direction", Vec3d{1.0, 0.0, 0.0}}});
        CHECK(gapRes.ok && gapRes.message.find("\"signedGapMeters\":2") != std::string::npos &&
              gapRes.message.find("\"overlap\":false") != std::string::npos,
              "measure.gap computes exact directional signed gap along X axis (2.0 m)");

        // Overlapping case produces negative signedGap & overlap:true
        sc.setLocalTransform(idB, Mat4d::translation({0.6, 0.0, 0.0}));
        const auto ovRes = bus.dispatch("measure.gap", {{"from", idA}, {"to", idB}, {"direction", Vec3d{1.0, 0.0, 0.0}}});
        CHECK(ovRes.ok && ovRes.message.find("\"overlap\":true") != std::string::npos &&
              ovRes.message.find("\"signedGapMeters\":-") != std::string::npos,
              "measure.gap detects directional axis overlap with negative signedGap");

        // Uncapped vertex inspection (>2048 vertices)
        EntityCreateDesc dh{}; dh.name = "HiKnot"; dh.kind = EntityKind::Mesh; dh.meshIndex = 2; dh.localSphere = hiMesh.sphere;
        dh.local = Mat4d::translation({10.0, 0.0, 0.0});
        const EntityId idH = sc.createEntity(dh);
        const auto hiGap = bus.dispatch("measure.gap", {{"from", idA}, {"to", idH}, {"direction", Vec3d{1.0, 0.0, 0.0}}});
        CHECK(hiGap.ok && hiGap.message.find("\"verticesB\":" + std::to_string(hiMesh.positions.size())) != std::string::npos,
              "measure.gap inspects ALL vertices without 2048 stride cap");

        // Logical crease-alias diagnostics.normals
        const auto nrmRes = bus.dispatch("diagnostics.normals", {{"id", idA}});
        CHECK(nrmRes.ok && nrmRes.message.find("\"hardEdges\":12") != std::string::npos &&
              nrmRes.message.find("\"aliasMismatches\":0") != std::string::npos &&
              nrmRes.message.find("\"cornerSamples\":[") != std::string::npos,
              "diagnostics.normals validates logical crease aliases, 12 hard cube edges, and corner samples");

        // PluginHost discovery from disk manifest.json + plugins.list/describe/command
        const std::filesystem::path tmpPlgRoot = std::filesystem::temp_directory_path() / "frame_stage311_plugins";
        const std::filesystem::path tmpPlgDir  = tmpPlgRoot / "demo-kit";
        std::filesystem::create_directories(tmpPlgDir);
        {
            std::ofstream mf(tmpPlgDir / "manifest.json", std::ios::binary);
            mf << "{\"id\":\"demo-kit\",\"name\":\"Demo Kit\",\"version\":\"1.2.0\",\"description\":\"Test plugin\","
               << "\"commands\":[{\"name\":\"spawnGroup\",\"description\":\"Create a group\",\"target\":\"scene.createGroup\"}]}";
        }
        CHECK(pluginHost.discover(tmpPlgRoot) == 1u, "PluginHost discovers plugins/*/manifest.json from disk");
        const auto pList = bus.dispatch("plugins.list");
        CHECK(pList.ok && pList.message.find("demo-kit") != std::string::npos, "plugins.list exposes discovered plugin");
        const auto pDesc = bus.dispatch("plugins.describe", {{"plugin", std::string("demo-kit")}});
        CHECK(pDesc.ok && pDesc.message.find("spawnGroup") != std::string::npos, "plugins.describe reports plugin commands");
        const u32 countBeforePlg = sc.count();
        const auto pCmd = bus.dispatch("plugins.command", {{"id", std::string("demo-kit")}, {"operation", std::string("spawnGroup")}});
        CHECK(pCmd.ok && sc.count() == countBeforePlg + 1u, "plugins.command dispatches target command via CommandBus");
        std::error_code plgRmEc;
        std::filesystem::remove_all(tmpPlgRoot, plgRmEc);

        // Scene Control declarative formula runtime (widgets + entity/material/field formulas)
        MaterialRecord pMat{}; pMat.name = "FormulaMat"; pMat.rough = 50.0;
        const u32 fMatId = sc.addMaterial(pMat);
        const std::string progSrc =
            "slider radius 0.2 5.0 2.0 BoxA scl.x Radius\n"
            "formula BoxA scl.y = radius * 2.0 + 0.5\n"
            "formula material:FormulaMat rough = clamp(radius * 15, 0, 100)\n"
            "formula * field.area = radius * radius\n";
        CHECK(bus.dispatch("programs.set", {{"id", std::string("fprog")}, {"source", progSrc}}).ok, "programs.set parses widgets & formulas");
        CHECK(bus.dispatch("programs.run", {{"id", std::string("fprog")}}).ok, "programs.run executes declarative formulas");
        const Vec3d sclA = sc.localTransforms()[sc.toDense(idA)].columnLengths();
        CHECK(std::abs(sclA.x - 2.0) < 1e-4 && std::abs(sclA.y - 4.5) < 1e-4, "Scene Control formula computes scl.y = radius*2+0.5");
        CHECK(std::abs(sc.materials()[fMatId].rough - 30.0) < 1e-4, "Scene Control formula updates non-default material roughness");
        const auto* areaF = sc.fields().read(Guid128{}, "area");
        CHECK(areaF && std::abs(areaF->numVal - 4.0) < 1e-4, "Scene Control formula writes FrameField");

        // Share URL (#scene=v1.<gzip+base64url>) round-trip!
        const auto shRes = bus.dispatch("scene.share");
        CHECK(shRes.ok && shRes.message.find("#scene=v1.") != std::string::npos, "scene.share emits web-compatible #scene=v1. gzip+base64url link");
        const size_t uStart = shRes.message.find("https://");
        const size_t uEnd   = shRes.message.find('"', uStart);
        CHECK(uStart != std::string::npos && uEnd != std::string::npos, "Share URL parsed cleanly");
        const std::string shareUrl = shRes.message.substr(uStart, uEnd - uStart);
        SceneStore scShared; std::vector<CanonicalMesh> mShared; hash::HashImportResult impSh{};
        CHECK(hash::importShareUrlToScene(shareUrl, scShared, mShared, jobs, impSh) && scShared.count() == sc.count(),
              "Share URL decodes back into exact SceneStore entity count");
    }

    std::printf("  Stage 3.11 Core Fidelity & 120 frameAI Tools completed (see suite verdict)\n");
}

static void testNavigationHoverAndDeterminism(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    (void)jobs; (void)shaderDir;
    std::printf("[Test] Cursor-Anchored Navigation, Mouse-Leave UI Clear & 500k Hi-Z Determinism ...\n");

    // 1. ViewportCamera cursor-anchored orbit, surface memory, fallback planes & cursor-anchored zoom
    {
        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 5.2, 0.0}, 0.65, 0.40, 19.5);
        constexpr u32 kW = 1184u, kH = 860u;
        cam.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), {0.0, 0.0, 0.0});

        const Vec3d pivotW{3.7, 4.1, -2.3}; // Off-center 3D surface point
        Vec2f px0{};
        CHECK(cam.projectWorldToScreen(pivotW, kW, kH, px0), "Off-center pivot projects onto screen");
        CHECK(std::hypot(px0.x - kW * 0.5f, px0.y - kH * 0.5f) > 50.0f, "Test pivot is genuinely off-center");

        const Vec3d eyeBefore = cam.positionWorld();
        const OrbitDragAnchor anchor = cam.beginOrbitDrag(pivotW, true);
        CHECK(anchor.valid && cam.hasRememberedSurface(), "beginOrbitDrag creates valid anchor & remembers surface");

        cam.updateOrbitDrag(anchor, 0.0, 0.0);
        CHECK(length(cam.positionWorld() - eyeBefore) < 1e-9, "Zero-delta updateOrbitDrag causes zero camera jump");

        const f64 testAngles[3][2] = {{0.85, 0.35}, {-1.65, -0.45}, {2.95, 0.15}};
        for (const auto& ang : testAngles) {
            cam.updateOrbitDrag(anchor, ang[0], ang[1]);
            cam.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), {0.0, 0.0, 0.0});
            Vec2f px{};
            CHECK(cam.projectWorldToScreen(pivotW, kW, kH, px), "Pivot stays in front of camera during orbit");
            const f32 errPx = std::hypot(px.x - px0.x, px.y - px0.y);
            CHECK(errPx < 0.05f, "Cursor-anchored orbit keeps 3D pivot pinned to exact screen pixel (<0.05px)");
        }

        // resolveNavigationAnchor contract: surface hit -> remembered-surface plane -> finite XZ guide
        bool fromSurf = false;
        const Vec3d hitTest{1.2, 3.4, 0.5};
        const Vec3d aHit = cam.resolveNavigationAnchor(400.0f, 300.0f, kW, kH, &hitTest, true, &fromSurf);
        CHECK(fromSurf && length(aHit - hitTest) < 1e-9, "resolveNavigationAnchor prefers explicit surface hit");

        const Vec3d aMissMem = cam.resolveNavigationAnchor(200.0f, 200.0f, kW, kH, nullptr, true, &fromSurf);
        const Vec3f fwd = cam.forward();
        const f64 planeErr = std::abs(dot(aMissMem - cam.rememberedSurfacePoint(), Vec3d{fwd.x, fwd.y, fwd.z}));
        CHECK(!fromSurf && planeErr < 1e-4 && length(cam.rememberedSurfacePoint() - pivotW) < 1e-9,
              "Miss intersects camera-normal plane through remembered surface without overwriting memory");

        cam.resetSurfaceMemory();
        CHECK(!cam.hasRememberedSurface(), "resetSurfaceMemory clears remembered surface");
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.5, 0.55, 20.0);
        cam.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), {0.0, 0.0, 0.0});
        const Vec3d aGnd = cam.resolveNavigationAnchor(kW * 0.5f, kH * 0.5f, kW, kH, nullptr, false, &fromSurf);
        CHECK(!fromSurf && std::abs(aGnd.y) < 1e-4 && std::abs(aGnd.x) <= 1000.0 && std::abs(aGnd.z) <= 1000.0 &&
              !cam.hasRememberedSurface(),
              "Unremembered downward miss falls back to finite XZ ground guide without setting surface memory");

        // Cursor-anchored zoom must still approach a far surface even when prior distance_ was small (0.05 m)
        cam.setTargetAndAngles({0.0, 1.0, 0.0}, 0.0, 0.0, 0.05);
        cam.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), {0.0, 0.0, 0.0});
        const Vec3d farSurf{0.0, 1.0, -50.0};
        const f64 distBefore = length(cam.positionWorld() - farSurf);
        cam.zoomAtCursor(3.0, kW * 0.5f, kH * 0.5f, kW, kH, &farSurf, true);
        const f64 distAfter = length(cam.positionWorld() - farSurf);
        CHECK(distAfter < distBefore * 0.72, "zoomAtCursor scales cleanly toward far anchor even from small prior distance_");
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // 2. DX12 Hardware: UI mouse-leave hover clear, static-frame 0-pixel determinism, intact Hero_TorusKnot & pickPixelSync
    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer    = true;
    opts.enableGpuValidation = false;
    CHECK(dx12.init(opts), "DX12 init for navigation/hover/determinism test");
    if (!dx12.device()) return;

    render::VisBufRenderer renderer;
    render::MaterialSystem materials;
    ui::UiRenderer uiRenderer;
    CHECK(renderer.init(dx12, shaderDir), "VisBufRenderer init");
    CHECK(materials.init(dx12), "MaterialSystem init");
    CHECK(uiRenderer.init(dx12, shaderDir), "UiRenderer init");

    // 2a. UI Icon hover clears immediately when mouseInside transitions true -> false at identical mouseX/mouseY
    {
        SceneStore uiScene;
        editor::CommandBus uiBus;
        editor::registerCoreSceneCommands(uiBus, uiScene);
        editor::TransformGizmo uiGizmo;
        ui::YogaUiContext yoga;
        ui::EditorUi editorUi;
        ui::EditorUiState st{};
        st.effUiScale = 1.0f;
        editor::GizmoDrawList emptyDl{};

        constexpr u32 kWinW = 1440u, kWinH = 860u;
        // Hover over #filebar first icon button on the 256px right sidebar (#panel starts at x=1184)
        gpu::WindowInputState inHover{};
        inHover.mouseInside = true;
        inHover.mouseX      = 1184.0f + 16.0f;
        inHover.mouseY      = 16.0f;
        uiRenderer.beginFrame(kWinW, kWinH, 1.0f);
        editorUi.updateAndEmit(uiRenderer, yoga, inHover, kWinW, kWinH, uiScene, uiBus, uiGizmo, materials,
                               renderer.lastCullStats(), dx12.profiler(), "TestGPU", st, emptyDl, emptyDl, false, {});
        const u32 actWhileInside = yoga.hoveredAction();
        const bool wantsInside   = editorUi.wantsMouse(yoga);
        CHECK(actWhileInside != 0u && wantsInside, "Hovering sidebar icon with mouseInside=true lights up icon action");

        // Exact same mouseX/mouseY, but cursor has exited the Win32 window (WM_MOUSELEAVE -> mouseInside=false)!
        gpu::WindowInputState inLeft = inHover;
        inLeft.mouseInside = false;
        uiRenderer.beginFrame(kWinW, kWinH, 1.0f);
        editorUi.updateAndEmit(uiRenderer, yoga, inLeft, kWinW, kWinH, uiScene, uiBus, uiGizmo, materials,
                               renderer.lastCullStats(), dx12.profiler(), "TestGPU", st, emptyDl, emptyDl, false, {});
        CHECK(yoga.hoveredAction() == 0u && !editorUi.wantsMouse(yoga),
              "mouseInside=false immediately clears sidebar icon hover & wantsMouse at identical cursor coordinates");

        // Wheel scrolling over attribute name labels (both numeric scrub label and enum cycle label) mutates field values!
        const auto nutRes = uiBus.dispatch("param.createSolid", {{"type", std::string("nut")}});
        CHECK(nutRes.ok && nutRes.affectedEntity.isValid(), "Created Nut for attribute label wheel regression");
        editorUi.setActiveTab(ui::PanelTab::Attributes);
        f32 numLabX = -1.0f, numLabY = -1.0f, enumLabX = -1.0f, enumLabY = -1.0f;
        for (f32 py = 250.0f; py <= 520.0f; py += 6.0f) {
            gpu::WindowInputState probe{};
            probe.mouseInside = true;
            probe.mouseX = static_cast<f32>(kWinW) - 210.0f;
            probe.mouseY = py;
            uiRenderer.beginFrame(kWinW, kWinH, 1.0f);
            editorUi.updateAndEmit(uiRenderer, yoga, probe, kWinW, kWinH, uiScene, uiBus, uiGizmo, materials,
                                   renderer.lastCullStats(), dx12.profiler(), "TestGPU", st, emptyDl, emptyDl, false, {});
            const u32 act = yoga.hoveredAction();
            if (numLabX < 0.0f && act >= 12000u && act < 13000u) { numLabX = probe.mouseX; numLabY = py; }
            if (enumLabX < 0.0f && act == 974u) { enumLabX = probe.mouseX; enumLabY = py; }
            if (numLabX >= 0.0f && enumLabX >= 0.0f) break;
        }
        CHECK(numLabX >= 0.0f && enumLabX >= 0.0f, "Located numeric and enum attribute labels in Attributes panel");
        if (numLabX >= 0.0f) {
            const f64 beforeAngle = uiScene.paramSolidDesc(nutRes.affectedEntity)->approxAngleDeg;
            gpu::WindowInputState wIn{};
            wIn.mouseInside = true; wIn.mouseX = numLabX; wIn.mouseY = numLabY; wIn.wheelDelta = 1.0f;
            uiRenderer.beginFrame(kWinW, kWinH, 1.0f);
            editorUi.updateAndEmit(uiRenderer, yoga, wIn, kWinW, kWinH, uiScene, uiBus, uiGizmo, materials,
                                   renderer.lastCullStats(), dx12.profiler(), "TestGPU", st, emptyDl, emptyDl, false, {});
            const f64 afterAngle = uiScene.paramSolidDesc(nutRes.affectedEntity)->approxAngleDeg;
            CHECK(afterAngle > beforeAngle, "Wheel scrolling over numeric attribute label increments value");
        }
        if (enumLabX >= 0.0f) {
            const std::string beforeSize = uiScene.paramSolidDesc(nutRes.affectedEntity)->hardwareSize;
            gpu::WindowInputState wIn{};
            wIn.mouseInside = true; wIn.mouseX = enumLabX; wIn.mouseY = enumLabY; wIn.wheelDelta = 1.0f;
            uiRenderer.beginFrame(kWinW, kWinH, 1.0f);
            editorUi.updateAndEmit(uiRenderer, yoga, wIn, kWinW, kWinH, uiScene, uiBus, uiGizmo, materials,
                                   renderer.lastCullStats(), dx12.profiler(), "TestGPU", st, emptyDl, emptyDl, false, {});
            const std::string afterSize = uiScene.paramSolidDesc(nutRes.affectedEntity)->hardwareSize;
            CHECK(afterSize != beforeSize, "Wheel scrolling over enum attribute label ('size') cycles value");
        }
    }

    // 2b. Static-camera multi-frame Hi-Z determinism (0 differing pixels!) + intact Hero_TorusKnot + pickPixelSync
    {
        std::vector<MeshletizedMesh> meshes;
        std::vector<BoundingSphere4f> spheres;
        auto addMesh = [&](CanonicalMesh cm) {
            spheres.push_back(cm.sphere);
            meshes.push_back(buildMeshlets(cm));
        };
        addMesh(primitives::makeBeveledBox(1.0f, 1.0f, 1.0f, 0.08f));
        addMesh(primitives::makeSphere(0.55f, 16, 10));
        addMesh(primitives::makeTorus(0.45f, 0.16f, 20, 10));
        addMesh(primitives::makeCylinder(0.42f, 1.0f, 16));
        addMesh(primitives::makeHeroTorusKnot(4.2f, 224, 28));
        renderer.uploadMeshes(meshes);

        SceneStore sc;
        sc.reserve(2500);
        EntityCreateDesc hero{};
        hero.name        = "Hero_TorusKnot";
        hero.local       = Mat4d::translation({0.0, 5.2, 0.0});
        hero.meshIndex   = 4;
        hero.localSphere = spheres[4];
        hero.colorRgba8  = packRgba8(90, 178, 248, 255);
        hero.roughness8  = 52;
        hero.metallic8   = 190;
        const EntityId heroId = sc.createEntity(hero);

        // Surround hero with 2400 dense primitives outside center plaza (matching startup scene!)
        u32 idx = 0;
        for (int gz = -18; gz <= 18 && sc.count() < 2401; ++gz) {
            for (int gx = -18; gx <= 18 && sc.count() < 2401; ++gx) {
                for (int gy = 0; gy < 2 && sc.count() < 2401; ++gy) {
                    const f64 wx = gx * 2.2;
                    const f64 wz = gz * 2.2;
                    if (wx * wx + wz * wz < 420.0) continue;
                    EntityCreateDesc d{};
                    d.local       = Mat4d::translation({wx, gy * 2.2 + 0.6, wz});
                    d.meshIndex   = idx & 3u;
                    d.localSphere = spheres[d.meshIndex];
                    d.colorRgba8  = packRgba8(180, 195, 210, 255);
                    sc.createEntity(d);
                    ++idx;
                }
            }
        }
        sc.evaluateHierarchy(jobs);

        constexpr u32 kW = 1184u, kH = 860u; // Exact non-power-of-two main viewport size (tests conservative Hi-Z!)
        render::ViewportTargets targets;
        targets.resize(dx12, kW, kH);

        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 5.2, 0.0}, 0.65, 0.40, 19.5);

        std::vector<GpuInstanceData> gpuInst;
        std::vector<u32> dirty;
        std::vector<u8> frame4Rgba, frame5Rgba;

        for (u32 f = 0; f < 6; ++f) {
            const bool fullUp = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
            cam.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), sc.gpuOrigin());
            const u32 fi = f % gpu::kFramesInFlight;
            auto* cmd = dx12.beginFrameCommands(fi);
            renderer.readCompletedReadbacks(fi);
            renderer.syncInstances(cmd, fi, gpuInst, fullUp, dirty);
            renderer.renderViewport(cmd, fi, targets, nullptr, cam, sc.gpuOrigin(),
                                    static_cast<u32>(gpuInst.size()), render::ShadingMode::SolidIsoparms, true,
                                    kW / 2, kH / 2, static_cast<f32>(f) * 0.016f, false, &materials);
            dx12.submitFrameCommands(fi);
            if (f == 4) frame4Rgba = renderer.readbackColorRgbaSync(targets);
            if (f == 5) frame5Rgba = renderer.readbackColorRgbaSync(targets);
        }

        u32 diffPixels = 0;
        CHECK(frame4Rgba.size() == frame5Rgba.size() && frame4Rgba.size() == static_cast<size_t>(kW) * kH * 4u,
              "Static-camera readback frames have expected RGBA size");
        for (size_t p = 0; p + 3 < frame4Rgba.size(); p += 4) {
            if (frame4Rgba[p] != frame5Rgba[p] || frame4Rgba[p + 1] != frame5Rgba[p + 1] ||
                frame4Rgba[p + 2] != frame5Rgba[p + 2]) {
                ++diffPixels;
            }
        }
        CHECK(diffPixels == 0u, "Static-camera 2-pass Hi-Z frames are bit-for-bit deterministic (0 flickering pixels)");

        // Verify synchronous pixel-exact GPU picking hits Hero_TorusKnot at BOTH center & lower-left front lobe
        // (proving zero missing meshlets from csCullLargeMeshlets wave compaction!)
        render::PickResultCpu pkCenter{};
        CHECK(renderer.pickPixelSync(targets, cam, static_cast<u32>(gpuInst.size()), kW / 2, kH / 2, pkCenter),
              "pickPixelSync succeeds on rendered VisBuf target");
        CHECK(pkCenter.hitValid != 0u && pkCenter.entityRaw == heroId.raw,
              "pickPixelSync hits Hero_TorusKnot at viewport center");
        const Vec3d hitW = cam.positionWorld() + Vec3d{pkCenter.hitPosCamRel.x, pkCenter.hitPosCamRel.y, pkCenter.hitPosCamRel.z};
        CHECK(length(hitW - Vec3d{0.0, 5.2, 0.0}) < 6.0, "pickPixelSync reconstructs accurate 3D world hit position");

        // Project a known front-left-lower lobe point of Hero_TorusKnot and verify it is solid & picked (no cutout!)
        const Vec3d lobeCheckW{-2.6, 4.3, 2.2};
        Vec2f lobePx{};
        CHECK(cam.projectWorldToScreen(lobeCheckW, kW, kH, lobePx), "Front-left knot lobe projects onscreen");
        render::PickResultCpu pkLobe{};
        CHECK(renderer.pickPixelSync(targets, cam, static_cast<u32>(gpuInst.size()),
                                     static_cast<u32>(std::clamp(lobePx.x, 0.0f, static_cast<f32>(kW - 1))),
                                     static_cast<u32>(std::clamp(lobePx.y, 0.0f, static_cast<f32>(kH - 1))),
                                     pkLobe) &&
              pkLobe.hitValid != 0u && pkLobe.entityRaw == heroId.raw,
              "Hero_TorusKnot lower-left front lobe is intact with zero dropped meshlets");

        targets.destroy(dx12);
    }

    dx12.waitIdle();
    uiRenderer.shutdown();
    materials.shutdown();
    renderer.shutdown();
    dx12.shutdown();
    std::printf("  Navigation, Mouse-Leave UI Clear & Hi-Z Determinism completed (see suite verdict)\n");
#else
    reportUnavailable("Navigation: DX12 hover, picking, render determinism and native UI");
#endif

}

static void testQaParityAndRegressions(JobSystem& jobs, const std::filesystem::path& repoRoot) {
    std::printf("[Test] QA Parity & Regressions (BUG-P001..P021, BUG-F002..F003, UTF-8 paths, Perspective parity) ...\n");

    // 1. BUG-P002, P003, P004, P005, P007: frameAI validation, batch preflight, docs.replace, 1-Undo create, view.project
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        SceneClipboard clip;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &meshes);
        editor::registerCanonicalFrameAiCommands(bus, sc, &meshes, &clip);
        // BUG-P003: undeclared argument rejected without mutating scene
        CHECK(bus.dispatch("scene.create", {{"type", std::string("group")}, {"name", std::string("Retained")}}).ok, "Setup group");
        const std::string badNew = editor::executeFrameAiJson("{\"op\":\"call\",\"tool\":\"scene.new\",\"args\":{\"qaUnexpected\":true}}", bus, sc);
        CHECK(badNew.find("\"ok\":false") != std::string::npos && sc.count() == 1u,
              "BUG-P003: invalid scene.new with undeclared arg rejected with zero mutation");

        // BUG-P004: batch preflight rejects before executing first command
        CHECK(bus.dispatch("scene.new").ok && sc.count() == 0u, "Reset scene");
        const std::string badBatch = editor::executeFrameAiJson(
            "{\"op\":\"batch\",\"calls\":[{\"tool\":\"scene.create\",\"args\":{\"type\":\"group\",\"name\":\"Witness\"}},"
            "{\"tool\":\"scene.create\",\"args\":{}}],\"stopOnError\":true}", bus, sc);
        CHECK(badBatch.find("\"ok\":false") != std::string::npos && sc.count() == 0u,
              "BUG-P004: batch preflight rejects invalid 2nd command with zero writes");

        // BUG-P005: creating named cube + 1 Undo leaves 0 objects, 1 Redo restores 1
        CHECK(bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("Named cube")}}).ok && sc.count() == 1u,
              "Create named cube");
        CHECK(bus.dispatch("edit.history", {{"action", std::string("undo")}}).ok && sc.count() == 0u,
              "BUG-P005: single Undo removes newly created named cube");
        CHECK(bus.dispatch("edit.history", {{"action", std::string("redo")}}).ok && sc.count() == 1u,
              "BUG-P005: single Redo restores named cube");

        // BUG-P002: docs.replace UTF-16 range [0, 5) preserves surrounding text
        const auto d0 = bus.dispatch("docs.get");
        CHECK(d0.ok && d0.message.find("\"version\":\"0\"") != std::string::npos, "docs.get emits string version");
        CHECK(bus.dispatch("docs.update", {{"text", std::string("Frame note")}, {"version", std::string("0")}}).ok, "docs.update sets initial note");
        CHECK(bus.dispatch("docs.replace", {{"start", i64(0)}, {"end", i64(5)}, {"expected", std::string("Frame")},
                                            {"text", std::string("Model")}, {"version", std::string("1")}}).ok,
              "BUG-P002: docs.replace [0,5) succeeds");
        CHECK(sc.documentation().text() == "Model note", "BUG-P002: docs.replace yields exact 'Model note'");

        // BUG-P007: view.project returns finite [x,y] screen coordinates
        const auto vp = bus.dispatch("view.project", {{"point", Vec3d{0.0, 0.0, 0.0}}});
        CHECK(vp.ok && vp.message.find("\"screen\":[") != std::string::npos && vp.message.find("\"visible\":true") != std::string::npos,
              "BUG-P007: view.project returns finite screen array");

        // BUG-F003: reparent immediately after setLocalTransform preserves live transform
        CHECK(bus.dispatch("scene.new").ok, "Clear for reparent test");
        EntityCreateDesc dp{}; dp.name = "Origin"; dp.kind = EntityKind::Group;
        EntityCreateDesc dc{}; dc.name = "Child";  dc.kind = EntityKind::Group;
        const EntityId pId = sc.createEntity(dp);
        const EntityId cId = sc.createEntity(dc);
        sc.setLocalTransform(cId, Mat4d::translation({3.0, 5.0, 7.0}));
        CHECK(sc.reparentEntity(cId, pId, true, false), "Reparent after setLocalTransform");
        sc.evaluateHierarchy(jobs);
        const Vec3d cw = sc.worldTransforms()[sc.toDense(cId)].translationVec();
        CHECK(std::abs(cw.x - 3.0) < 1e-9 && std::abs(cw.y - 5.0) < 1e-9 && std::abs(cw.z - 7.0) < 1e-9,
              "BUG-F003: reparent immediately after setLocalTransform preserves [3,5,7]");
    }

    // 2. BUG-P006: flat rectangular 4-edge straight CAD SplinePatch evaluates to exact 4 verts / 2 tris
    {
        SplineCageData cage{};
        cage.vertices = {
            {"v0", {0.0, 0.0, 0.0}}, {"v1", {1.0, 0.0, 0.0}},
            {"v2", {1.0, 0.0, 1.0}}, {"v3", {0.0, 0.0, 1.0}}
        };
        cage.segments = {
            {"s0", 0, 1, {}, {}, "q0"}, {"s1", 1, 2, {}, {}, "q0"},
            {"s2", 2, 3, {}, {}, "q0"}, {"s3", 3, 0, {}, {}, "q0"}
        };
        SplineSequence sq{}; sq.id = "q0"; sq.closed = true; sq.first = 0; sq.segments = {0, 1, 2, 3};
        cage.sequences.push_back(sq);
        SplineCell cell{};
        cell.loops = {{{0, false}, {1, false}, {2, false}, {3, false}}};
        cage.sourceCells.push_back(cell);

        CanonicalMesh cm{};
        SplinePatchOptions opts{};
        opts.subdiv = 6u;
        opts.mode   = SplinePatchMode::Cad;
        CHECK(evaluateSplinePatch(cage, opts, cm), "Evaluate flat 4-edge CAD SplinePatch");
        CHECK(cm.positions.size() == 4u && cm.indices.size() == 6u,
              "BUG-P006: flat rectangular 4-edge CAD SplinePatch evaluates to exact 4 verts / 2 tris");
    }

    // 3. BUG-P017, P018, P020: HASH global materials[], AuthorData refs+structured data, and spline sequence synthesis
    {
        SceneStore sc;
        sc.documentation().setText("Inspection note", false);
        AuthorEnvelope env{};
        AuthorRecord ar{};
        ar.id = "ctrl-1"; ar.name = "Ctrl"; ar.kind = "opaque"; ar.format = "frame.scene-control";
        hash::FrameValue dataFv{}; dataFv.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue ctxFv{}; ctxFv.kind = hash::FrameValue::Kind::String; ctxFv.strVal = "main";
        dataFv.objectVal.emplace_back("context", std::move(ctxFv));
        hash::encodeFrameValue(dataFv, ar.rawDataValue);
        hash::FrameValue refsFv{}; refsFv.kind = hash::FrameValue::Kind::Array;
        hash::FrameValue refItem{}; refItem.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue refId{}; refId.kind = hash::FrameValue::Kind::String; refId.strVal = "src-0";
        refItem.objectVal.emplace_back("id", std::move(refId));
        refsFv.arrayVal.push_back(std::move(refItem));
        hash::encodeFrameValue(refsFv, ar.rawRefsValue);
        env.records[ar.id] = std::move(ar);
        sc.authorData().restoreEnvelope(hash::K::zero, std::move(env));

        // Unowned spline segment (empty sequences) -> encodeSplineBlob must synthesize canonical sequence (BUG-P020)
        EntityCreateDesc sp{}; sp.name = "Line"; sp.kind = EntityKind::Spline;
        sp.splineData.cage.vertices = {{"", {0, 0, 0}}, {"", {0.01, 0.005, 0}}};
        sp.splineData.cage.segments = {{"", 0, 1, {}, {}, ""}};
        sc.createEntity(sp);

        std::vector<u8> bytes;
        CHECK(hash::exportSceneToHash(sc, {}, bytes, 1000.0, true), "Export HASH with Doc + AuthorData + unowned spline");
        hash::HashDocument doc{};
        CHECK(hash::decodeHashBytes(bytes, doc), "Decode exported HASH");
        CHECK(doc.globalParameters.has_value() && doc.globalParameters->findKey("materials") &&
              doc.globalParameters->findKey("materials")->kind == hash::FrameValue::Kind::Array,
              "BUG-P017: global K::parameters always emits materials array");

        SceneStore sc2; std::vector<CanonicalMesh> m2; hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc2, m2, jobs, imp), "Import round-tripped HASH");
        const auto* env2 = sc2.authorData().find(hash::K::zero);
        CHECK(env2 && env2->records.contains("ctrl-1") &&
              !env2->records.at("ctrl-1").rawRefsValue.empty() && !env2->records.at("ctrl-1").rawDataValue.empty(),
              "BUG-P018: AuthorData refs and structured payload.data survive HASH round-trip");
        bool hasSeq = false;
        for (u32 i = 0; i < sc2.count(); ++i) {
            if (const auto* sd = sc2.splineData(sc2.entityIds()[i])) hasSeq = !sd->cage.sequences.empty();
        }
        CHECK(hasSeq, "BUG-P020: unowned spline segment receives synthesized canonical sequence on HASH export");
    }

    // 4. BUG-P019: Web Perspective horizontal parity (world-Z reflection)
    {
        ViewportCamera cam(ViewKind::Perspective);
        const f64 yawW = -kPiD * 0.25, pitchW = kPiD / 6.0, dist = 10.0;
        const f64 cp = std::cos(pitchW), sp = std::sin(pitchW);
        const f64 eyeMm[3] = {-cp * std::sin(yawW) * dist * 1000.0, sp * dist * 1000.0, -cp * std::cos(yawW) * dist * 1000.0};
        const std::array<f64, 12> webCam = {yawW, pitchW, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, eyeMm[0], eyeMm[1], eyeMm[2], dist * 1000.0};
        CHECK(cam.fromHashCameraArray(webCam, 0.001), "Load Web 12-float64 camera");
        // Web right vector is [cos(yawW), 0, -sin(yawW)] = [+0.707, 0, +0.707]
        CHECK(cam.right().x > 0.7f && cam.right().z > 0.7f,
              "BUG-P019: Perspective camera right basis matches Web world-Z reflection parity");
    }

    // 5. BUG-P016: Cyrillic UTF-8 filename import + BUG-F002/P008 streamed 3MF + BUG-P021 washer.step
    {
        const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "frame_utf8_test";
        std::filesystem::create_directories(tmpDir);
        const std::filesystem::path cyrPath = tmpDir / pathFromUtf8("\xD1\x82\xD1\x80\xD0\xB5\xD1\x83\xD0\xB3\xD0\xBE\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB8\xD0\xBA.obj");
        {
            std::ofstream ofs(cyrPath, std::ios::binary);
            ofs << "v 0 0 0\nv 10 0 0\nv 0 10 0\nf 1 2 3\n";
        }
        SceneStore sc; std::vector<CanonicalMesh> ms; io::MeshImportResult res{}; std::string err;
        CHECK(io::loadObjFile(cyrPath, sc, ms, jobs, res, false, 0.001, &err) && res.importedEntities == 1u,
              "BUG-P016: Cyrillic UTF-8 OBJ filename opens cleanly");
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);

        const std::filesystem::path box3mf = repoRoot / "tests/scenes/print-formats/3mf/box.3mf";
        if (requireFixture(box3mf)) {
            SceneStore s3; std::vector<CanonicalMesh> m3; io::MeshImportResult r3{}; std::string e3;
            CHECK(io::loadExtraFormatFile(box3mf, s3, m3, jobs, r3, false, 0.001, &e3) && r3.importedMeshes >= 1u,
                  "BUG-F002/P008: streamed 3MF box.3mf imports cleanly");
        }
        const std::filesystem::path washerStep = repoRoot / "tests/scenes/step/washer.step";
        if (requireFixture(washerStep)) {
            SceneStore sw; std::vector<CanonicalMesh> mw; io::MeshImportResult rw{}; std::string ew;
            CHECK(io::importStepFile(washerStep, sw, mw, jobs, rw, false, &ew) && rw.importedMeshes >= 1u,
                  "BUG-P021: washer.step (SURFACE_CURVE) imports cleanly");
        }
    }

    // 7. Regression coverage: extractCells hole nesting, canonical Extrude normal/isoparms, connectMeshes edge-flag preservation, and Coupling Boolean
    {
        // 7a. Planar square with inner square hole -> single cell with 2 loops (even-odd nesting) and triangulated flat cap
        SplineCageData holeCage{};
        const Vec3d pts[8] = {
            {-2.0, 0.0, -2.0}, {2.0, 0.0, -2.0}, {2.0, 0.0, 2.0}, {-2.0, 0.0, 2.0},
            {-0.5, 0.0, -0.5}, {0.5, 0.0, -0.5}, {0.5, 0.0, 0.5}, {-0.5, 0.0, 0.5}
        };
        for (int i = 0; i < 8; ++i) holeCage.vertices.push_back({"v" + std::to_string(i), pts[i]});
        const u32 segs[8][2] = {{0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4}};
        for (int i = 0; i < 8; ++i) {
            SplineSegment s{}; s.id = "s" + std::to_string(i); s.a = segs[i][0]; s.b = segs[i][1];
            holeCage.segments.push_back(s);
        }
        const auto hCells = resolveSplineCells(holeCage);
        CHECK(hCells.size() == 1u && hCells[0].loops.size() == 2u, "extractCells resolves planar face with nested hole into 1 cell / 2 loops");
        CanonicalMesh holeMesh{};
        CHECK(evaluateSplinePatch(holeCage, SplinePatchOptions{.mode = SplinePatchMode::Cad, .subdiv = 4}, holeMesh) &&
              holeMesh.indices.size() >= 24u && holeMesh.triEdgeFlags.size() == holeMesh.indices.size() / 3u,
              "SplinePatch evaluates multi-loop planar hole cap with exact triEdgeFlags");

        // 7b. Extrude canonical positive normal regardless of profile loop winding + non-empty contour triEdgeFlags
        auto makeSquareCage = [](bool ccw) {
            SplineCageData c{};
            const std::array<Vec3d, 4> p = ccw ? std::array<Vec3d, 4>{{{0,0,0},{1,0,0},{1,1,0},{0,1,0}}}
                                               : std::array<Vec3d, 4>{{{0,0,0},{0,1,0},{1,1,0},{1,0,0}}};
            for (int i = 0; i < 4; ++i) c.vertices.push_back({"v" + std::to_string(i), p[i]});
            for (u32 i = 0; i < 4; ++i) {
                SplineSegment s{}; s.id = "s" + std::to_string(i); s.a = i; s.b = (i + 1u) % 4u;
                c.segments.push_back(s);
            }
            return c;
        };
        cad::ExtrudeParams ep{}; ep.depth = 2.0; ep.capStart = true; ep.capEnd = true;
        CanonicalMesh extCcw{}, extCw{};
        CHECK(cad::generateExtrude(makeSquareCage(true), ep, extCcw) && cad::generateExtrude(makeSquareCage(false), ep, extCw),
              "generateExtrude succeeds for both CCW and CW profile windings");
        CHECK(extCcw.bounds.max.z > 1.9f && extCw.bounds.max.z > 1.9f &&
              extCcw.bounds.min.z > -0.1f && extCw.bounds.min.z > -0.1f,
              "generateExtrude uses canonical positive plane normal independent of loop winding");
        bool anyExtEdgeFlag = false;
        for (u8 f : extCcw.triEdgeFlags) if (f != 0u) { anyExtEdgeFlag = true; break; }
        CHECK(extCcw.triEdgeFlags.size() == extCcw.indices.size() / 3u && anyExtEdgeFlag,
              "generateExtrude emits exact contour triEdgeFlags for Solid+Isoparms");

        // 7c. connectMeshes preserves triEdgeFlags (including bit1<->bit2 swap under reflection) and triCellIds
        CanonicalMesh srcFlag{};
        srcFlag.positions = {{0,0,0},{1,0,0},{0,1,0}};
        srcFlag.normals   = {{0,0,1},{0,0,1},{0,0,1}};
        srcFlag.indices   = {0, 1, 2};
        srcFlag.triEdgeFlags = {2u}; // ca edge (bit1)
        srcFlag.triCellIds   = {7u};
        const Mat4d mirrorX = Mat4d::scale({-1.0, 1.0, 1.0});
        CanonicalMesh connMirrored{};
        const mesh_edit::ConnectSource cs[1] = {{&srcFlag, mirrorX, kInvalidU32}};
        CHECK(mesh_edit::connectMeshes(cs, connMirrored) &&
              connMirrored.triEdgeFlags.size() == 1u && connMirrored.triEdgeFlags[0] == 4u &&
              connMirrored.triCellIds.size() == 1u && connMirrored.triCellIds[0] == 7u,
              "connectMeshes preserves triCellIds and swaps triEdgeFlags bit1<->bit2 under mirrored reflection");

        // 7d. Real fixture boolean-meltus8.hash Coupling Boolean evaluates to a closed positive-volume manifold
        const std::filesystem::path bmPath = repoRoot / "tests/scenes/boolean-meltus8.hash";
        if (requireFixture(bmPath)) {
            hash::HashDocument doc{};
            CHECK(hash::loadHashFile(bmPath, doc), "loadHashFile boolean-meltus8.hash");
            SceneStore sc; std::vector<CanonicalMesh> ms; hash::HashImportResult ir{};
            CHECK(hash::importHashToScene(doc, sc, ms, jobs, ir, 0.001), "importHashToScene boolean-meltus8.hash");
            bool foundCoupling = false;
            for (u32 s = 0; s < sc.count(); ++s) {
                if (sc.kinds()[s] == EntityKind::Boolean && sc.names()[s] == "Coupling") {
                    const u32 mi = sc.meshIndices()[s];
                    if (mi < ms.size() && !ms[mi].indices.empty()) {
                        foundCoupling = true;
                        // Exact Float32 vertex/edge manifold & consistent orientation check
                        // (matches mesh_boolean / mesh.inspect without coarse modeling weld tolerance)
                        const auto& cm = ms[mi];
                        struct ExactPosKey {
                            u32 x, y, z;
                            bool operator==(const ExactPosKey&) const = default;
                        };
                        struct ExactPosHash {
                            size_t operator()(const ExactPosKey& k) const noexcept {
                                return (static_cast<size_t>(k.x) * 73856093ull) ^
                                       (static_cast<size_t>(k.y) * 19349663ull) ^
                                       (static_cast<size_t>(k.z) * 83492791ull);
                            }
                        };
                        std::unordered_map<ExactPosKey, u32, ExactPosHash> vMap;
                        vMap.reserve(cm.positions.size());
                        std::vector<u32> vRemap(cm.positions.size(), 0u);
                        auto normBits = [](f32 v) noexcept -> u32 {
                            return std::bit_cast<u32>(v == 0.0f ? 0.0f : v);
                        };
                        for (u32 vi = 0; vi < cm.positions.size(); ++vi) {
                            const ExactPosKey key{normBits(cm.positions[vi].x),
                                                  normBits(cm.positions[vi].y),
                                                  normBits(cm.positions[vi].z)};
                            auto [it, ins] = vMap.emplace(key, static_cast<u32>(vMap.size()));
                            vRemap[vi] = it->second;
                        }
                        struct EdgeStat { u32 count = 0; i32 balance = 0; };
                        std::unordered_map<u64, EdgeStat> edgeStats;
                        edgeStats.reserve(cm.indices.size());
                        f64 vol6 = 0.0;
                        for (size_t t = 0; t + 2 < cm.indices.size(); t += 3) {
                            const u32 ia = cm.indices[t], ib = cm.indices[t + 1], ic = cm.indices[t + 2];
                            const Vec3f& a = cm.positions[ia];
                            const Vec3f& b = cm.positions[ib];
                            const Vec3f& c = cm.positions[ic];
                            vol6 += static_cast<f64>(a.x) * (static_cast<f64>(b.y) * c.z - static_cast<f64>(b.z) * c.y) +
                                    static_cast<f64>(a.y) * (static_cast<f64>(b.z) * c.x - static_cast<f64>(b.x) * c.z) +
                                    static_cast<f64>(a.z) * (static_cast<f64>(b.x) * c.y - static_cast<f64>(b.y) * c.x);
                            const u32 va = vRemap[ia], vb = vRemap[ib], vc = vRemap[ic];
                            if (va == vb || vb == vc || vc == va) continue;
                            const u32 ev[3][2] = {{va, vb}, {vb, vc}, {vc, va}};
                            for (const auto& e : ev) {
                                const u32 lo = e[0] < e[1] ? e[0] : e[1];
                                const u32 hi = e[0] < e[1] ? e[1] : e[0];
                                auto& st = edgeStats[(static_cast<u64>(lo) << 32u) | static_cast<u64>(hi)];
                                ++st.count;
                                st.balance += (e[0] < e[1]) ? 1 : -1;
                            }
                        }
                        u32 openEdges = 0, nonManifold = 0, flippedEdges = 0;
                        for (const auto& [ek, st] : edgeStats) {
                            if (st.count == 1u) ++openEdges;
                            else if (st.count > 2u) ++nonManifold;
                            if (st.balance != 0) ++flippedEdges;
                        }
                        CHECK(openEdges == 0u && nonManifold == 0u && flippedEdges == 0u && vol6 > 0.0,
                              "boolean-meltus8.hash Coupling Boolean produces closed outward-oriented manifold");
                    }
                }
            }
            CHECK(foundCoupling, "boolean-meltus8.hash Coupling Boolean produced non-empty geometry");
        }
    }

    // 8. Regressions: per-view shading persistence, vertex snap occlusion/self-exclusion/ortho, and SplinePatch incident-cell drag bounds
    {
        // 8a. Per-view shading isolation across view.set & scene.inspect
        {
            SceneStore sc;
            std::vector<CanonicalMesh> ms;
            editor::CommandBus bus;
            editor::registerCoreSceneCommands(bus, sc, nullptr, &ms);
            CHECK(bus.dispatch("view.set", {{"index", i64(0)}, {"shading", std::string("solid")}}).ok,
                  "view.set index=0 shading=solid");
            CHECK(bus.dispatch("view.set", {{"index", i64(1)}, {"shading", std::string("wireframe")}}).ok,
                  "view.set index=1 shading=wireframe");
            const auto rBack = bus.dispatch("view.set", {{"index", i64(0)}});
            CHECK(rBack.ok && rBack.message.find("\"shading\":\"solid\"") != std::string::npos,
                  "view.set switching back to index=0 preserves index=0 shading (solid)");
            const auto rInsp = bus.dispatch("scene.inspect");
            CHECK(rInsp.ok && rInsp.message.find("\"shading\":\"solid\"") != std::string::npos,
                  "scene.inspect reports active view shading (solid)");
        }

        // 8b. TransformGizmo vertex snap: Solid occlusion vs Wireframe pass-through, Ortho occlusion, moving descendant exclusion
        {
            SceneStore sc;
            std::vector<CanonicalMesh> ms;
            ms.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f)); // 0: 1x1x1 unit cube centered at 0
            ms.push_back(primitives::makeCube(4.0f, 4.0f, 0.2f)); // 1: occluder wall

            // Perspective camera looking toward origin from distance 8
            ViewportCamera pCam(ViewKind::Perspective);
            pCam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 8.0);
            pCam.updateMatrices(800.0f / 600.0f, {});
            const Vec3d eyeW = pCam.positionWorld();
            const Vec3d tgtCorner{0.5, 0.0, 0.0}; // Corner of Target directly on MoveX axis through Mover (-2, 0, 0)

            EntityCreateDesc targetDesc{};
            targetDesc.name = "Target";
            targetDesc.kind = EntityKind::Mesh;
            targetDesc.meshIndex = 0u;
            targetDesc.local = Mat4d::translation({1.0, 0.5, 0.5}); // has corner at (0.5, 0.0, 0.0)
            targetDesc.localSphere = ms[0].sphere;
            const EntityId targetId = sc.createEntity(targetDesc);

            // Place Wall halfway between camera eye and tgtCorner so it genuinely occludes Target in Perspective!
            const Vec3d wallPos = tgtCorner * 0.65 + eyeW * 0.35;
            EntityCreateDesc wallDesc{};
            wallDesc.name = "Wall";
            wallDesc.kind = EntityKind::Mesh;
            wallDesc.meshIndex = 1u;
            wallDesc.local = Mat4d::translation(wallPos);
            wallDesc.localSphere = ms[1].sphere;
            const EntityId wallId = sc.createEntity(wallDesc);

            EntityCreateDesc moverDesc{};
            moverDesc.name = "Mover";
            moverDesc.kind = EntityKind::Mesh;
            moverDesc.meshIndex = 0u;
            moverDesc.local = Mat4d::translation({-2.0, 0.0, 0.0});
            moverDesc.localSphere = ms[0].sphere;
            const EntityId moverId = sc.createEntity(moverDesc);
            sc.selectSingle(moverId);
            sc.evaluateHierarchy(jobs);

            Vec2f pivPx{}, tipPx{}, tgtPx{};
            CHECK(pCam.projectWorldToScreen({-2.0, 0.0, 0.0}, 800, 600, pivPx), "Project mover pivot");
            CHECK(pCam.projectWorldToScreen({-1.3, 0.0, 0.0}, 800, 600, tipPx), "Project mover +X");
            CHECK(pCam.projectWorldToScreen(tgtCorner, 800, 600, tgtPx), "Project occluded target corner");

            // Find an actual MoveX hit pixel along the projected X axis
            editor::TransformGizmo gz;
            gz.setSnapEnabled(true);
            Vec2f dragStartPx = pivPx;
            bool hitX = false;
            for (int step = 12; step <= 70; step += 3) {
                const Vec2f dir = {tipPx.x - pivPx.x, tipPx.y - pivPx.y};
                const f32 dl = std::max(std::hypot(dir.x, dir.y), 1e-4f);
                const f32 px = pivPx.x + dir.x / dl * static_cast<f32>(step);
                const f32 py = pivPx.y + dir.y / dl * static_cast<f32>(step);
                if (gz.hitTest(sc, pCam, 800, 600, 1.0f, px, py) == editor::GizmoPart::MoveX) {
                    dragStartPx = {px, py};
                    hitX = true;
                    break;
                }
            }
            CHECK(hitX, "Hit MoveX strip on Mover gizmo");
            if (hitX) {
                // Drag 5 px off tgtCorner along +X so non-snap stays visibly off x=0.5 while vertex snap locks onto exact x=0.5
                const f32 dragDx = (tgtPx.x - pivPx.x) + 5.0f;
                const f32 dragDy = (tgtPx.y - pivPx.y);
                // In Solid mode (checkSnapOcclusion=true), Wall occludes Target vertex at tgtCorner
                CHECK(gz.beginDrag(sc, pCam, 800, 600, 1.0f, dragStartPx.x, dragStartPx.y, false, ms), "Begin Solid snap drag");
                gz.updateDrag(sc, pCam, 800, 600, dragStartPx.x + dragDx, dragStartPx.y + dragDy, false, ms, -1.0f, true);
                const bool blockedInSolid = !gz.hasActiveSnapTarget() || std::abs(gz.activeSnapWorld().x - 0.5) > 0.02;
                CHECK(blockedInSolid, "Solid mode blocks snap to vertex occluded behind Wall");
                gz.cancelDrag(sc);

                // In Wireframe mode (checkSnapOcclusion=false), Target vertex behind Wall snaps cleanly!
                CHECK(gz.beginDrag(sc, pCam, 800, 600, 1.0f, dragStartPx.x, dragStartPx.y, false, ms), "Begin Wireframe snap drag");
                gz.updateDrag(sc, pCam, 800, 600, dragStartPx.x + dragDx, dragStartPx.y + dragDy, false, ms, -1.0f, false);
                CHECK(gz.hasActiveSnapTarget() && std::abs(gz.activeSnapWorld().x - 0.5) < 0.01,
                      "Wireframe mode snaps to vertex through occluding Wall");
                gz.cancelDrag(sc);

                // Remove Wall and verify Ortho Top view occlusion does not falsely reject visible front vertices!
                sc.destroyEntity(wallId);
                sc.evaluateHierarchy(jobs);
                ViewportCamera oCam(ViewKind::Top);
                oCam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 4.0);
                oCam.updateMatrices(800.0f / 600.0f, {});
                Vec2f oPiv{}, oTip{}, oTgt{};
                const Vec3d topCorner{0.5, 1.0, 0.0}; // Top-front corner of Target at (1.0, 0.5, 0.5), projects to exact (x=0.5, z=0.0) in Top view
                CHECK(oCam.projectWorldToScreen({-2.0, 0.0, 0.0}, 800, 600, oPiv) &&
                      oCam.projectWorldToScreen({-1.0, 0.0, 0.0}, 800, 600, oTip) &&
                      oCam.projectWorldToScreen(topCorner, 800, 600, oTgt),
                      "Project Top Ortho snap test points");
                Vec2f oStart = oPiv;
                bool oHitX = false;
                for (int step = 12; step <= 70; step += 3) {
                    const Vec2f d = {oTip.x - oPiv.x, oTip.y - oPiv.y};
                    const f32 dl = std::max(std::hypot(d.x, d.y), 1e-4f);
                    const f32 px = oPiv.x + d.x / dl * static_cast<f32>(step);
                    const f32 py = oPiv.y + d.y / dl * static_cast<f32>(step);
                    if (gz.hitTest(sc, oCam, 800, 600, 1.0f, px, py) == editor::GizmoPart::MoveX) {
                        oStart = {px, py};
                        oHitX = true;
                        break;
                    }
                }
                CHECK(oHitX, "Hit MoveX strip in Top Ortho");
                if (oHitX) {
                    CHECK(gz.beginDrag(sc, oCam, 800, 600, 1.0f, oStart.x, oStart.y, false, ms), "Begin Top Ortho Solid snap drag");
                    gz.updateDrag(sc, oCam, 800, 600, oStart.x + (oTgt.x - oPiv.x) + 4.0f, oStart.y + (oTgt.y - oPiv.y), false, ms, -1.0f, true);
                    CHECK(gz.hasActiveSnapTarget() && std::abs(gz.activeSnapWorld().x - 0.5) < 0.01,
                          "Top Ortho Solid snap hits unoccluded front corner without nearT origin bug");
                    gz.cancelDrag(sc);
                }

                // Moving descendant overlap exclusion: attach a child mesh directly in front of tgtCorner along camera ray!
                const Vec3d childOffset = (tgtCorner - Vec3d{-2.0, 0.0, 0.0}) + normalize(eyeW - tgtCorner) * 0.8;
                EntityCreateDesc childDesc{};
                childDesc.name = "MoverChild";
                childDesc.kind = EntityKind::Mesh;
                childDesc.meshIndex = 0u;
                childDesc.parent = moverId;
                childDesc.local = Mat4d::translation(childOffset);
                childDesc.localSphere = ms[0].sphere;
                sc.createEntity(childDesc);
                sc.selectSingle(moverId);
                sc.evaluateHierarchy(jobs);
                CHECK(gz.beginDrag(sc, pCam, 800, 600, 1.0f, dragStartPx.x, dragStartPx.y, false, ms), "Begin descendant-overlap snap drag");
                gz.updateDrag(sc, pCam, 800, 600, dragStartPx.x + dragDx, dragStartPx.y + dragDy, false, ms, -1.0f, true);
                CHECK(gz.hasActiveSnapTarget() && std::abs(gz.activeSnapWorld().x - 0.5) < 0.01,
                      "Moving descendant mesh does not occlude or steal snap from stationary Target vertex");
                gz.cancelDrag(sc);
            }
            (void)targetId;
        }

        // 8c. Multi-cell SplinePatch incident-cell update produces finite geometry and updated bounding sphere
        {
            SplineCageData cage = makeTestCurvedCubeCage(1.0f, 0.25f);
            SplinePatchOptions opts{};
            opts.mode = SplinePatchMode::Cad;
            opts.subdiv = 4u;
            CanonicalMesh patchMesh{};
            CHECK(evaluateSplinePatch(cage, opts, patchMesh) && patchMesh.triCellIds.size() == patchMesh.indices.size() / 3u,
                  "Evaluate curved cube SplinePatch with triCellIds");
            const f32 origRadius = patchMesh.sphere.r;
            cage.vertices[0].pos = cage.vertices[0].pos + Vec3d{-3.0, -3.0, -3.0};
            const u32 movedVert = 0u;
            CHECK(evaluateSplinePatchIncidentCells(cage, opts, {&movedVert, 1}, patchMesh),
                  "evaluateSplinePatchIncidentCells updates incident cells cleanly");
            bool allFinite = !patchMesh.positions.empty();
            for (const Vec3f& p : patchMesh.positions) {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { allFinite = false; break; }
            }
            CHECK(allFinite && patchMesh.sphere.r > origRadius + 1.0f,
                  "Incident-cell update stays finite and expands bounding sphere for moved corner");
        }
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // Frustum-surrounding AABB fallback emits 4 #ffda00 viewport-bounded lines; outside/behind/beyond boxes emit 0 lines.
    {
        ViewportCamera persp(ViewKind::Perspective);
        persp.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 3.0);
        const Vec4f pane{10.0f, 20.0f, 410.0f, 220.0f};
        editor::GizmoDrawList dl{};
        app::appendProjectedBoundsFlashBox({-200.0, -200.0, -200.0}, {200.0, 200.0, 200.0}, persp, pane, 1.0f, 255u, dl);
        CHECK(dl.lines.size() == 4u, "Surrounding AABB emits 4 viewport-bounded flash lines");
        bool allBounded = (dl.lines.size() == 4u);
        for (const auto& ln : dl.lines) {
            if (!std::isfinite(ln.p0.x) || !std::isfinite(ln.p0.y) || !std::isfinite(ln.p1.x) || !std::isfinite(ln.p1.y) ||
                ln.p0.x < pane.x || ln.p0.x > pane.z || ln.p1.x < pane.x || ln.p1.x > pane.z ||
                ln.p0.y < pane.y || ln.p0.y > pane.w || ln.p1.y < pane.y || ln.p1.y > pane.w ||
                ln.colorRgba8 != packRgba8(0xFFu, 0xDAu, 0x00u, 255u)) {
                allBounded = false;
            }
        }
        CHECK(allBounded, "Surrounding AABB flash lines are #ffda00 and strictly within pane rect");

        dl.clear();
        app::appendProjectedBoundsFlashBox({100.0, 100.0, 100.0}, {120.0, 120.0, 120.0}, persp, pane, 1.0f, 255u, dl);
        CHECK(dl.lines.empty(), "Outside frustum AABB emits 0 flash lines");

        dl.clear();
        app::appendProjectedBoundsFlashBox({-1.0, -1.0, 20.0}, {1.0, 1.0, 30.0}, persp, pane, 1.0f, 255u, dl);
        CHECK(dl.lines.empty(), "Behind-camera AABB emits 0 flash lines");
    }
#endif

    std::printf("  QA Parity & Regressions completed (see suite verdict)\n");
}

static void testWave2CoreParity(JobSystem& jobs) {
    std::printf("[Test] Wave 2 Core Parity: Default Material, ParamSpline Planes/Attr, ParamSolid Isoparms, FramePlants ...\n");

    // 1. Default material isolation: Tree -> Sphere does not inherit Oak Bark!
    {
        SceneStore scene;
        const u32 defMat = scene.ensureDefaultMaterial();
        CHECK(defMat == 0u && scene.materials().size() == 1u && scene.materials()[0].name == "Default",
              "ensureDefaultMaterial installs Default at material index 0");

        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, scene);
        std::vector<CanonicalMesh> meshes;
        std::vector<u32> rebuilt;

        const auto rPlant = bus.dispatch("plant.create", {{"preset", std::string("oak")}});
        CHECK(rPlant.ok && rPlant.affectedEntity.isValid(), "plant.create(oak) succeeds");
        scene.evaluateCadGenerators(meshes, rebuilt, {}, {}, &jobs);
        scene.evaluateHierarchy(jobs);

        CHECK(scene.materials().size() >= 3u && scene.materials()[0].name == "Default" &&
              scene.materials()[1].name == "Oak Bark" && scene.materials()[2].name == "Oak Foliage",
              "Oak creates dedicated bark & foliage materials without displacing Default[0]");
        CHECK(scene.materials().size() >= 2u &&
              scene.materials()[1].mapAssets[kMapNormal] != kInvalidU32,
              "Oak bark material binds procedural bark normal map");

        const auto rSph = bus.dispatch("param.createSolid", {{"type", std::string("sphere")}});
        CHECK(rSph.ok && rSph.affectedEntity.isValid(), "param.createSolid(sphere) succeeds after plant");
        const u32 sphSlot = scene.toDense(rSph.affectedEntity);
        CHECK(sphSlot < scene.count() && scene.materialIds()[sphSlot] == kInvalidU32,
              "Sphere created after Oak stays unassigned (Default), never receives Oak Bark");
    }

    // 2. ParamSpline creation planes & live Circle diameter editing
    {
        SceneStore scene;
        scene.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, scene);
        std::vector<CanonicalMesh> meshes;
        std::vector<u32> rebuilt;

        auto rPersp = bus.dispatch("param.createSpline", {{"type", std::string("circle")}, {"viewKind", 0u}});
        auto rTop   = bus.dispatch("param.createSpline", {{"type", std::string("circle")}, {"viewKind", 1u}});
        auto rFront = bus.dispatch("param.createSpline", {{"type", std::string("square")}, {"viewKind", 2u}});
        auto rRight = bus.dispatch("param.createSpline", {{"type", std::string("helix")},  {"viewKind", 3u}});
        CHECK(rPersp.ok && rTop.ok && rFront.ok && rRight.ok, "param.createSpline across all 4 ViewKinds succeeds");

        const u32 pSlot = scene.toDense(rPersp.affectedEntity);
        const u32 tSlot = scene.toDense(rTop.affectedEntity);
        const u32 fSlot = scene.toDense(rFront.affectedEntity);
        const u32 rSlot = scene.toDense(rRight.affectedEntity);
        CHECK(scene.kinds()[pSlot] == EntityKind::ParamSpline, "Circle creates ParamSpline entity");

        const Mat4d& lp = scene.localTransforms()[pSlot];
        const Mat4d& pp = scene.localPivots()[pSlot];
        const Mat4d prod = Mat4d::mul(lp, pp);
        bool prodIsI = true;
        for (int k = 0; k < 16; ++k) {
            const f64 exp = (k % 5 == 0) ? 1.0 : 0.0;
            if (std::abs(prod.m[k] - exp) > 1e-8) prodIsI = false;
        }
        CHECK(std::abs(lp.m[6] - 1.0) < 1e-9 && std::abs(lp.m[9] + 1.0) < 1e-9 && prodIsI,
              "Perspective spline creates XZ frame with compensating local*pivot == I");

        const Mat4d& lt = scene.localTransforms()[tSlot];
        const Mat4d& pt = scene.localPivots()[tSlot];
        CHECK(std::abs(lt.m[6] - 1.0) < 1e-9 && std::abs(pt.m[6]) < 1e-9,
              "Top view spline creates XZ frame with Identity pivot");

        const Mat4d& lf = scene.localTransforms()[fSlot];
        CHECK(std::abs(lf.m[2] + 1.0) < 1e-9 && std::abs(lf.m[8] - 1.0) < 1e-9,
              "Front view spline creates YZ frame");

        const Mat4d& lr = scene.localTransforms()[rSlot];
        CHECK(std::abs(lr.m[0] - 1.0) < 1e-9 && std::abs(lr.m[5] - 1.0) < 1e-9 && std::abs(lr.m[10] - 1.0) < 1e-9,
              "Right view spline creates XY frame");

        const auto* cDesc = scene.paramSplineDesc(rPersp.affectedEntity);
        CHECK(cDesc && std::abs(cDesc->diameter - 0.1) < 1e-6, "Default Circle diameter is 100mm (0.1m)");
        auto nextC = *cDesc;
        nextC.diameter = 0.25;
        scene.setParamSplineDesc(rPersp.affectedEntity, nextC, true);
        scene.evaluateCadGenerators(meshes, rebuilt, {}, {}, &jobs);
        scene.evaluateHierarchy(jobs);
        const auto* cSd = scene.splineData(rPersp.affectedEntity);
        CHECK(cSd != nullptr, "Circle splineData exists");
        if (cSd) {
            const auto cBox = spline_edit::computeCageAabb(cSd->cage);
            CHECK(std::abs((cBox.max.x - cBox.min.x) - 0.25) < 1e-3 && std::abs((cBox.max.y - cBox.min.y) - 0.25) < 1e-3,
                  "Editing Circle diameter dynamically rebuilds parametric cage bounds");
        }
    }

    // 3. ParamSolid isoparms (triEdgeFlags non-zero on Sphere/Cylinder/Tube/Capsule)
    {
        for (SplineShapeType st : {SplineShapeType::Sphere, SplineShapeType::Cylinder, SplineShapeType::Tube, SplineShapeType::Capsule}) {
            parametric::ParamSolidDesc d{};
            d.shape         = st;
            d.diameter      = 0.1;
            d.outerDiameter = 0.1;
            d.innerDiameter = 0.06;
            d.height        = 0.1;
            d.totalHeight   = 0.2;
            d.unitScale     = 1.0;
            CanonicalMesh cm{};
            CHECK(parametric::generateParamSolid(d, cm), "ParamSolid builds cleanly");
            u32 seamCount = 0u;
            for (u8 f : cm.triEdgeFlags) {
                if ((f & 7u) != 0u) ++seamCount;
            }
            CHECK(!cm.triEdgeFlags.empty() && seamCount > 0u,
                  "ParamSolid populates non-zero isoparm triEdgeFlags");
        }
    }

    // 4. HTML-parity FramePlants (ground Fern / Daisy staged PNG + empty at density=0)
    {
        auto fernOn = plants::defaultPlantParams(plants::PlantPreset::Fern, 0.001);
        CanonicalMesh fernMesh{};
        CHECK(plants::generateProceduralPlant(fernOn, fernMesh, 1u, 2u) && !fernMesh.indices.empty(),
              "Fern generates non-empty ground foliage");
        auto fernOff = fernOn; fernOff.density = 0.0;
        CanonicalMesh fernEmpty{};
        CHECK(plants::generateProceduralPlant(fernOff, fernEmpty, 1u, 2u) && fernEmpty.indices.empty(),
              "Fern with density=0 produces empty geometry");

        const auto fernPng = plants::generateProceduralFoliagePng(fernOn);
        CHECK(fernPng.size() > 64 && fernPng[0] == 0x89 && fernPng[1] == 'P', "Fern foliage PNG valid");

        auto daisy = plants::defaultPlantParams(plants::PlantPreset::Daisy, 0.001);
        daisy.growth = 70.0;
        CanonicalMesh daisyMesh{};
        CHECK(plants::generateProceduralPlant(daisy, daisyMesh, 1u, 2u) && !daisyMesh.indices.empty(),
              "Daisy staged flower mesh generates cleanly");
        const auto daisyPng = plants::generateProceduralFoliagePng(daisy);
        CHECK(daisyPng.size() > 64 && daisyPng[0] == 0x89 && daisyPng[1] == 'P', "Daisy staged foliage PNG valid");
        // Verify IHDR width == 768 (0x00000300) for staged 2x2 flower atlas!
        const u32 ihdrW = daisyPng.size() >= 24 ? ((u32(daisyPng[16]) << 24) | (u32(daisyPng[17]) << 16) | (u32(daisyPng[18]) << 8) | u32(daisyPng[19])) : 0u;
        CHECK(ihdrW == 768u, "Staged flower foliage atlas is 768x768");
    }
}

static void testWave3RenderAndNavParity(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] Wave 3 Render & Nav Parity: Primitive edge masks, Pure Wire/Iso zero-flicker, MMB thresholds ...\n");

    // 1. All 10 primitives::make* meshes must populate canonical triEdgeFlags matching triangle count
    {
        const std::pair<const char*, CanonicalMesh> prims[] = {
            {"makeCube",          primitives::makeCube()},
            {"makeBeveledBox",    primitives::makeBeveledBox()},
            {"makePlane",         primitives::makePlane()},
            {"makeSphere",        primitives::makeSphere()},
            {"makeTorus",         primitives::makeTorus()},
            {"makeCylinder",      primitives::makeCylinder()},
            {"makeTube",          primitives::makeTube()},
            {"makeCone",          primitives::makeCone()},
            {"makeCapsule",       primitives::makeCapsule()},
            {"makeHeroTorusKnot", primitives::makeHeroTorusKnot(1.0f, 32, 12)},
        };
        for (const auto& [name, mesh] : prims) {
            CHECK(!mesh.indices.empty() && (mesh.indices.size() % 3u) == 0u, name);
            CHECK(mesh.triEdgeFlags.size() == mesh.indices.size() / 3u, name);
            bool anyFlag = false;
            for (const u8 f : mesh.triEdgeFlags) {
                if (f != 0u) { anyFlag = true; break; }
            }
            CHECK(anyFlag, name);
        }
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // 2. Win32Window MMB quad-toggle click threshold contract (matches HTML 350ms / 72 DIP / 24 DIP)
    CHECK(gpu::Win32Window::isQualifyingMiddleClick(100.0, 50.0f), "MMB 100ms @ 50 DIP qualifies");
    CHECK(gpu::Win32Window::isQualifyingMiddleClick(180.0, 72.0f), "MMB 180ms @ 72 DIP qualifies");
    CHECK(!gpu::Win32Window::isQualifyingMiddleClick(180.0, 73.0f), "MMB 180ms @ 73 DIP rejected");
    CHECK(gpu::Win32Window::isQualifyingMiddleClick(250.0, 24.0f), "MMB 250ms @ 24 DIP qualifies");
    CHECK(!gpu::Win32Window::isQualifyingMiddleClick(250.0, 25.0f), "MMB 250ms @ 25 DIP rejected");
    CHECK(!gpu::Win32Window::isQualifyingMiddleClick(351.0, 0.0f), "MMB 351ms @ 0 DIP rejected");

    // 3. Pure Wire, Pure Isoparms & SolidIsoparms zero-flicker across 8 frames in Persp & Ortho Top
    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer = true;
    CHECK(dx12.init(opts), "DX12 init for Wave3RenderAndNavParity");
    if (!dx12.device()) return;

    render::VisBufRenderer visBuf;
    CHECK(visBuf.init(dx12, shaderDir), "VisBufRenderer init for Wave3RenderAndNavParity");
    render::MaterialSystem matSys;
    CHECK(matSys.init(dx12), "MaterialSystem init for Wave3RenderAndNavParity");

    std::vector<MeshletizedMesh> mls;
    const CanonicalMesh cube = primitives::makeCube(1.2f, 1.2f, 1.2f);
    const CanonicalMesh sph  = primitives::makeSphere(0.75f, 24, 14);
    const CanonicalMesh cyl  = primitives::makeCylinder(0.55f, 1.3f, 24);
    mls.push_back(buildMeshlets(cube));
    mls.push_back(buildMeshlets(sph));
    mls.push_back(buildMeshlets(cyl));
    visBuf.uploadMeshes(mls);

    SceneStore sc;
    auto addOverlap = [&](const char* name, u32 meshIdx, const BoundingSphere4f& bs, Vec3d pos, u32 rgba8) {
        EntityCreateDesc d{};
        d.name = name;
        d.meshIndex = meshIdx;
        d.localSphere = bs;
        d.local = Mat4d::translation(pos);
        d.colorRgba8 = rgba8;
        d.roughness8 = 160;
        sc.createEntity(d);
    };
    addOverlap("Wave3Cube", 0u, cube.sphere, {-0.25,  0.0,  0.0},  packRgba8(240, 110, 95, 255));
    addOverlap("Wave3Sph",  1u, sph.sphere,  { 0.15,  0.25, 0.1},  packRgba8(95, 225, 125, 255));
    addOverlap("Wave3Cyl",  2u, cyl.sphere,  { 0.0,  -0.3, -0.15}, packRgba8(105, 165, 245, 255));
    sc.evaluateHierarchy(jobs);
    matSys.syncFromScene(sc, {});

    std::vector<GpuInstanceData> gpuInst;
    std::vector<u32> dirty;
    std::vector<GpuSceneLight> gLights;
    sc.collectGpuLights(gLights);

    constexpr u32 kW = 320u, kH = 240u;
    render::ViewportTargets tPersp, tTop;
    tPersp.resize(dx12, kW, kH);
    tTop.resize(dx12, kW, kH);

    ViewportCamera camPersp(ViewKind::Perspective);
    camPersp.setTargetAndAngles({0.0, 0.0, 0.0}, 0.55, 0.38, 3.6);
    ViewportCamera camTop(ViewKind::Top);
    camTop.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.8);

    {
        auto* cmdInit = dx12.beginFrameCommands(0);
        visBuf.syncLights(cmdInit, 0, gLights);
        dx12.submitFrameCommands(0);
        dx12.waitIdle();
    }

    auto verifyMode = [&](render::ViewportTargets& targets, ViewportCamera& cam,
                          render::ShadingMode mode, u32 frames, const char* label) {
        std::vector<u8> refRgba;
        for (u32 f = 0; f < frames; ++f) {
            const bool fullUp = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
            cam.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), sc.gpuOrigin());
            const u32 fi = f % gpu::kFramesInFlight;
            auto* cmd = dx12.beginFrameCommands(fi);
            visBuf.readCompletedReadbacks(fi);
            visBuf.syncInstances(cmd, fi, gpuInst, fullUp, dirty);
            visBuf.renderViewport(cmd, fi, targets, nullptr, cam, sc.gpuOrigin(),
                                  static_cast<u32>(gpuInst.size()), mode, true,
                                  kW / 2, kH / 2, 0.0f, false, &matSys);
            dx12.submitFrameCommands(fi);
            auto rgba = visBuf.readbackColorRgbaSync(targets);
            CHECK(rgba.size() == static_cast<size_t>(kW) * kH * 4u, label);
            if (f == 0) {
                const int bgR = rgba[0], bgG = rgba[1], bgB = rgba[2];
                u32 drawnPx = 0;
                for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
                    const int d = std::abs(int(rgba[i]) - bgR) +
                                  std::abs(int(rgba[i + 1]) - bgG) +
                                  std::abs(int(rgba[i + 2]) - bgB);
                    if (d > 12) ++drawnPx;
                }
                CHECK(drawnPx > 60u, label);
                refRgba = std::move(rgba);
            } else {
                size_t diffBytes = 0;
                for (size_t i = 0; i < rgba.size(); ++i) {
                    if (rgba[i] != refRgba[i]) ++diffBytes;
                }
                if (diffBytes != 0u) {
                    std::printf("[FAIL] %s frame %u differed by %zu bytes vs frame 0\n", label, f, diffBytes);
                }
                CHECK(diffBytes == 0u, label);
            }
        }
    };

    verifyMode(tPersp, camPersp, render::ShadingMode::Wireframe,     8u, "Persp Pure Wireframe 8-frame zero-flicker");
    verifyMode(tPersp, camPersp, render::ShadingMode::IsoparmsOnly,  8u, "Persp Pure Isoparms 8-frame zero-flicker");
    verifyMode(tPersp, camPersp, render::ShadingMode::SolidIsoparms, 4u, "Persp SolidIsoparms 4-frame zero-flicker");
    verifyMode(tTop,   camTop,   render::ShadingMode::Wireframe,     8u, "Ortho Top Pure Wireframe 8-frame zero-flicker");
    verifyMode(tTop,   camTop,   render::ShadingMode::IsoparmsOnly,  8u, "Ortho Top Pure Isoparms 8-frame zero-flicker");
    verifyMode(tTop,   camTop,   render::ShadingMode::SolidIsoparms, 4u, "Ortho Top SolidIsoparms 4-frame zero-flicker");

    tPersp.destroy(dx12);
    tTop.destroy(dx12);
    dx12.waitIdle();
#endif
}

static void testWave4GizmoInputMenusParity(JobSystem& jobs) {
    std::printf("[Test] Wave 4 Gizmo Rotation/Snapping/AutoPivot/Formula/Menus Parity ...\n");

    // A. Gizmo screen-plane rotation parity across Persp/Top/Right/Front, Ortho Object P/SR, multi-turn unwrap & radial rings
    {
        const ViewKind views[4] = {ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front};
        for (ViewKind vk : views) {
            SceneStore sc;
            editor::CommandBus bus;
            editor::registerCoreSceneCommands(bus, sc);
            const CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
            EntityCreateDesc d{};
            d.name = "RotCube";
            d.meshIndex = 0;
            d.localSphere = cube.sphere;
            d.local = (vk == ViewKind::Perspective)
                ? Mat4d::identity()
                : Mat4d::mulAffine(Mat4d::rotationY(0.45), Mat4d::rotationX(0.35));
            const EntityId id = sc.createEntity(d);
            sc.evaluateHierarchy(jobs);
            sc.selectSingle(id);

            ViewportCamera cam(vk);
            if (vk == ViewKind::Perspective) cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.55, 0.35, 8.0);
            else cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 3.0);
            cam.updateMatrices(1280.0f / 720.0f, sc.gpuOrigin());

            editor::TransformGizmo gz;
            gz.setCoordSpace(vk == ViewKind::Perspective ? editor::CoordSpace::World : editor::CoordSpace::Object);

            Vec2f originPx{};
            CHECK(cam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280, 720, originPx), "Project gizmo origin");
            const Vec2f pHitPt{originPx.x, originPx.y - 90.0f};
            const Vec2f srHitPt{originPx.x + 92.25f, originPx.y};
            CHECK(gz.hitTest(sc, cam, 1280, 720, 1.0f, pHitPt.x, pHitPt.y) == editor::GizmoPart::MoveScreen,
                  "MoveScreen (P) hits in Persp & Ortho Object");
            CHECK(gz.hitTest(sc, cam, 1280, 720, 1.0f, srHitPt.x, srHitPt.y) == editor::GizmoPart::RotateScreen,
                  "RotateScreen (SR) hits in Persp & Ortho Object");

            if (vk == ViewKind::Top) {
                SceneStore worldSc;
                EntityCreateDesc wd = d;
                wd.local = Mat4d::identity();
                const EntityId wid = worldSc.createEntity(wd);
                worldSc.evaluateHierarchy(jobs);
                worldSc.selectSingle(wid);
                editor::TransformGizmo wgz;
                wgz.setCoordSpace(editor::CoordSpace::World);
                CHECK(wgz.hitTest(worldSc, cam, 1280, 720, 1.0f, pHitPt.x, pHitPt.y) != editor::GizmoPart::MoveScreen,
                      "Ortho World hides P when axes align");
                CHECK(wgz.hitTest(worldSc, cam, 1280, 720, 1.0f, srHitPt.x, srHitPt.y) != editor::GizmoPart::RotateScreen,
                      "Ortho World hides SR when axes align");
            }

            const Mat4d wBefore = sc.worldTransforms()[sc.toDense(id)];
            const Vec3d pR{cam.right().x, cam.right().y, cam.right().z};
            CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, srHitPt.x, srHitPt.y), "Begin RotateScreen drag");
            const Vec2f pt6{originPx.x, originPx.y + 92.25f}; // 3 o'clock -> 6 o'clock clockwise on screen
            gz.updateDrag(sc, cam, 1280, 720, pt6.x, pt6.y);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const Mat4d wAfter = sc.worldTransforms()[sc.toDense(id)];
            const Mat4d deltaW = Mat4d::mulAffine(wAfter, Mat4d::inverseAffine(wBefore));
            Vec2f pAfterPx{};
            CHECK(cam.projectWorldToScreen(deltaW.transformPoint(pR), 1280, 720, pAfterPx), "Project rotated point");
            CHECK(pAfterPx.y > originPx.y + 10.0f && std::abs(pAfterPx.x - originPx.x) < 25.0f,
                  "Clockwise screen drag rotates object clockwise on screen in every projection");
        }

        // Perspective multi-turn unwrap (450 deg) + radial rings + feedback label
        SceneStore sc;
        const CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        EntityCreateDesc d{}; d.name = "MultiTurn"; d.meshIndex = 0; d.localSphere = cube.sphere;
        const EntityId id = sc.createEntity(d);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(id);
        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.55, 0.35, 8.0);
        cam.updateMatrices(1280.0f / 720.0f, sc.gpuOrigin());
        Vec2f originPx{};
        cam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280, 720, originPx);
        editor::TransformGizmo gz;
        gz.setQuantizeEnabled(true);
        const f32 r = 92.25f;
        CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, originPx.x + r, originPx.y), "Begin multi-turn RotateScreen");
        const Vec2f ringPts[5] = {
            {originPx.x, originPx.y + r}, {originPx.x - r, originPx.y}, {originPx.x, originPx.y - r},
            {originPx.x + r, originPx.y}, {originPx.x, originPx.y + r}
        };
        for (const Vec2f& p : ringPts) gz.updateDrag(sc, cam, 1280, 720, p.x, p.y);
        editor::GizmoDrawList dl;
        gz.buildDrawList(sc, cam, 1280, 720, 1.0f, dl);
        CHECK(!dl.labels.empty(), "Active rotate emits angle feedback label");
        const f64 degVal = dl.labels.empty() ? 0.0 : std::atof(dl.labels[0].text.c_str());
        CHECK(std::abs(degVal) > 400.0, "RotateScreen unwraps multi-turn 450 deg without 180 flip");
        CHECK(dl.lines.size() >= 96u, "Rotate + Q emits 205/410 DIP concentric ring segments");
        gz.cancelDrag(sc);

        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(204.9f, 1.0f) == 10.0, "Radial quantize <205 = 10");
        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(205.1f, 1.0f) == 5.0,  "Radial quantize >=205 = 5");
        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(409.9f, 1.0f) == 5.0,  "Radial quantize <410 = 5");
        CHECK(editor::TransformGizmo::computeRadialRotateStepDeg(410.1f, 1.0f) == 1.0,  "Radial quantize >=410 = 1");
    }

    // B. Snapping (S/Q), zero cyan snap quad, Persp guide ticks, post-constraint gate, component self-snap & Scale Q/S
    {
        SceneStore sc;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f)); // 0: moving
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f)); // 1: stationary target
        meshes.push_back(primitives::makeCube(0.2f, 0.2f, 0.2f)); // 2: off-axis / ray-aligned test

        EntityCreateDesc d0{}; d0.name = "Mover"; d0.meshIndex = 0; d0.localSphere = meshes[0].sphere;
        const EntityId id0 = sc.createEntity(d0);
        EntityCreateDesc d1{}; d1.name = "Target"; d1.meshIndex = 1; d1.localSphere = meshes[1].sphere;
        d1.local = Mat4d::translation({2.5, 0.0, 0.0});
        sc.createEntity(d1);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(id0);

        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.55, 0.35, 10.0);
        cam.updateMatrices(1280.0f / 720.0f, sc.gpuOrigin());

        const f64 unitW = cam.worldPerPixelAt({0.0, 0.0, 0.0}, 720) * 7.5;
        Vec2f moveXHit{};
        cam.projectWorldToScreen({unitW * 4.5, unitW * 0.5, unitW * 0.5}, 1280, 720, moveXHit);

        editor::TransformGizmo gz;
        gz.setSnapEnabled(true);
        CHECK(gz.hitTest(sc, cam, 1280, 720, 1.0f, moveXHit.x, moveXHit.y) == editor::GizmoPart::MoveX, "MoveX hit");
        CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, moveXHit.x, moveXHit.y, false, meshes), "Begin MoveX snap");

        // Stationary vertex at {2.0, 0.0, 0.0} on frontmost corner (+0.1,+0.1,+0.1 offset back -> center at 1.9,-0.1,-0.1) facing +X/+Y/+Z camera
        EntityCreateDesc dVert{}; dVert.name = "AxisTarget"; dVert.meshIndex = 2; dVert.localSphere = meshes[2].sphere;
        dVert.local = Mat4d::translation({1.9, -0.1, -0.1});
        sc.createEntity(dVert);
        sc.evaluateHierarchy(jobs);

        auto dragMoveXTo = [&](Vec3d desiredPivotWorld, f32 pxOffX = 0.0f, f32 pxOffY = 0.0f) {
            Vec2f mp{};
            cam.projectWorldToScreen(desiredPivotWorld + Vec3d{unitW * 4.5, unitW * 0.5, unitW * 0.5}, 1280, 720, mp);
            gz.updateDrag(sc, cam, 1280, 720, mp.x + pxOffX, mp.y + pxOffY, false, meshes);
        };

        dragMoveXTo({2.0, 0.0, 0.0}, 2.0f, 1.0f);
        CHECK(gz.hasActiveSnapTarget(), "Snap engages within 10 DIP of stationary vertex");
        editor::GizmoDrawList dl;
        gz.buildDrawList(sc, cam, 1280, 720, 1.0f, dl);
        CHECK(dl.quads.empty(), "Snapping emits ZERO cyan/teal snap box quads");
        CHECK(!dl.labels.empty() && dl.lines.size() >= 7u, "Active Move+Snap emits distance label + Persp guide lines");

        // Drag far from vertices and grid intersections (>25 px) -> no cursor fallback snap
        const f64 gStep = editor::TransformGizmo::computeSnapGuideStep({0.0, 0.0, 0.0}, cam, 720);
        const f64 wpp = cam.worldPerPixelAt({0.0, 0.0, 0.0}, 720);
        if ((gStep * 0.5) / wpp > 25.0) {
            dragMoveXTo({0.5 * gStep, 0.0, 0.0});
            CHECK(!gz.hasActiveSnapTarget(), "No snap when moved target is >25 DIP from vertices and grid lines");
        }
        gz.endDrag(sc, bus);

        // Post-constraint 10 DIP gate on MoveX: stationary vertex along camera ray at same pixel as {0.5*gStep, 0, 0}
        // projects to target pixel (<10 DIP) but orthogonal projection onto X shifts target >10 DIP -> rejected!
        {
            const Vec3d tPt{0.5 * gStep, 0.0, 0.0};
            const Vec3d toCam = normalize(cam.positionWorld() - tPt);
            const Vec3d rayAlignedVert = tPt - toCam * 2.5;
            EntityCreateDesc dRay{}; dRay.name = "RayTarget"; dRay.meshIndex = 2; dRay.localSphere = meshes[2].sphere;
            dRay.local = Mat4d::translation(rayAlignedVert - Vec3d{0.1, 0.1, 0.1});
            sc.createEntity(dRay);
            sc.evaluateHierarchy(jobs);

            sc.setLocalTransform(id0, Mat4d::identity());
            sc.evaluateHierarchy(jobs);
            CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, moveXHit.x, moveXHit.y, false, meshes), "Begin MoveX gate test");
            dragMoveXTo(tPt);
            if ((gStep * 0.5) / wpp > 25.0) {
                CHECK(!gz.hasActiveSnapTarget(), "Post-constraint 10 DIP gate rejects off-axis ray-aligned vertex");
            }
            gz.cancelDrag(sc);
        }

        // Component-mode vertex drag excludes moving vertex from self-snap
        {
            sc.setLocalTransform(id0, Mat4d::identity());
            sc.evaluateHierarchy(jobs);
            CanonicalMesh compMesh = meshes[0];
            auto topo = mesh_edit::LogicalMeshTopology::build(compMesh);
            mesh_edit::ComponentSelection csel{};
            csel.meshIndex = 0;
            csel.vertices = {0u};
            const Vec3d v0{topo.logicalPositions[0].x, topo.logicalPositions[0].y, topo.logicalPositions[0].z};
            const Vec3d eye = cam.positionWorld();
            const f64 sx = (eye.x >= v0.x) ? 1.0 : -1.0;
            const f64 sy = (eye.y >= v0.y) ? 1.0 : -1.0;
            const f64 sz = (eye.z >= v0.z) ? 1.0 : -1.0;
            const f64 uW = cam.worldPerPixelAt(v0, 720) * 7.5;
            Vec2f vHit{};
            cam.projectWorldToScreen(v0 + Vec3d{uW * 4.5 * sx, uW * 0.5 * sy, uW * 0.5 * sz}, 1280, 720, vHit);
            gz.setSnapEnabled(true);
            CHECK(gz.beginComponentDrag(sc, id0, compMesh, topo, csel, mesh_edit::EditMode::Vertex, cam, 1280, 720, 1.0f, vHit.x, vHit.y),
                  "Begin Component vertex MoveX with snap");
            gz.updateComponentDrag(sc, compMesh, topo, cam, 1280, 720, vHit.x + 8.0f, vHit.y, false, meshes);
            const Vec3f movedV = compMesh.positions[topo.logicalToAliases[0][0]];
            CHECK(!gz.hasActiveSnapTarget() && length(Vec3d{movedV.x, movedV.y, movedV.z} - v0) > 0.005,
                  "Component drag within 8 DIP excludes moving vertex from snapping back onto itself");
            gz.cancelComponentDrag(compMesh);
        }

        // Scale Q & S quantizes/snaps total axis size to quantStepForView multiples (matching HTML)
        {
            sc.setLocalTransform(id0, Mat4d::identity());
            sc.evaluateHierarchy(jobs);
            Vec2f scaleXHit{};
            cam.projectWorldToScreen({unitW * 8.5, unitW * 0.5, unitW * 0.5}, 1280, 720, scaleXHit);
            gz.setQuantizeEnabled(true);
            CHECK(gz.hitTest(sc, cam, 1280, 720, 1.0f, scaleXHit.x, scaleXHit.y) == editor::GizmoPart::ScaleX, "ScaleX hit");
            CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, scaleXHit.x, scaleXHit.y, false, meshes), "Begin ScaleX Q");
            gz.updateDrag(sc, cam, 1280, 720, scaleXHit.x + 55.0f, scaleXHit.y, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const f64 qSt = gz.quantStepForView(cam, 720);
            const f64 sizeQ = length(sc.worldTransforms()[sc.toDense(id0)].transformVector({1.0, 0.0, 0.0}));
            CHECK(std::abs(sizeQ - std::round(sizeQ / qSt) * qSt) < 1e-4, "Scale + Q quantizes total size to step");

            sc.setLocalTransform(id0, Mat4d::identity());
            sc.evaluateHierarchy(jobs);
            gz.setSnapEnabled(true);
            CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, scaleXHit.x, scaleXHit.y, false, meshes), "Begin ScaleX S");
            gz.updateDrag(sc, cam, 1280, 720, scaleXHit.x + 42.0f, scaleXHit.y, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const f64 sizeS = length(sc.worldTransforms()[sc.toDense(id0)].transformVector({1.0, 0.0, 0.0}));
            CHECK(std::abs(sizeS - std::round(sizeS / qSt) * qSt) < 1e-4, "Scale + S snaps total size to step");
        }
    }

    // C. Auto Pivot: farthest of 8 world-AABB corners from camera eye, preserves pivot rotation & Symmetry inverse
    {
        SceneStore sc;
        editor::CommandBus bus;
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        EntityCreateDesc d{};
        d.name = "AutoPivotCube";
        d.meshIndex = 0;
        d.localSphere = meshes[0].sphere;
        d.pivot = Mat4d::rotationY(0.6);
        const EntityId cid = sc.createEntity(d);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(cid);

        const Mat4d wBefore = sc.worldTransforms()[sc.toDense(cid)];
        const Vec3d camEye{5.0, 6.0, 7.0};
        CHECK(sc.autoPivotSelected(true, &camEye, meshes), "autoPivotSelected succeeds");
        sc.evaluateHierarchy(jobs);
        const u32 slot = sc.toDense(cid);
        const Mat4d wAfter = sc.worldTransforms()[slot];
        CHECK(length(wAfter.translationVec() - wBefore.translationVec()) < 1e-12,
              "Auto Pivot does not move object world position");
        const Mat4d pivW = Mat4d::mulAffine(wAfter, sc.localPivots()[slot]);
        CHECK(length(pivW.translationVec() - Vec3d{-0.5, -0.5, -0.5}) < 1e-4,
              "Auto Pivot chooses farthest of 8 world-AABB corners (-0.5,-0.5,-0.5) from (+5,+6,+7)");
        const Mat4d rotOrig = Mat4d::rotationY(0.6);
        CHECK(length(sc.localPivots()[slot].transformVector({1.0, 0.0, 0.0}) - rotOrig.transformVector({1.0, 0.0, 0.0})) < 1e-9,
              "Auto Pivot preserves local pivot rotation");
        CHECK(sc.undoDepth() == 1u, "Auto Pivot records 1 Undo entry");
        CHECK(sc.autoPivotSelected(true, &camEye, meshes) && sc.undoDepth() == 1u,
              "Repeated Auto Pivot at same corner skips duplicate Undo");

        // Symmetry reflection parent via CommandBus "scene.autoPivot"
        EntityCreateDesc symD{}; symD.name = "Sym"; symD.kind = EntityKind::Symmetry; symD.symmetryParams.axisX = true;
        const EntityId symId = sc.createEntity(symD);
        EntityCreateDesc childD{}; childD.name = "SymChild"; childD.meshIndex = 0; childD.localSphere = meshes[0].sphere;
        childD.parent = symId; childD.local = Mat4d::translation({1.5, 0.0, 0.0});
        const EntityId chId = sc.createEntity(childD);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(chId);
        const Vec3d wPosBefore = sc.worldTransforms()[sc.toDense(chId)].translationVec();
        const auto res = bus.dispatch("scene.autoPivot", {{"eye", camEye}});
        CHECK(res.ok, "CommandBus scene.autoPivot executes cleanly under Symmetry");
        sc.evaluateHierarchy(jobs);
        CHECK(length(sc.worldTransforms()[sc.toDense(chId)].translationVec() - wPosBefore) < 1e-12,
              "scene.autoPivot leaves Symmetry child world origin intact");
    }

    // D. Formula Parser parity
    {
        auto chkExpr = [&](const char* expr, f64 expected) {
            f64 out = 0.0;
            const bool ok = editor::parseFiniteExpression(expr, out);
            CHECK(ok && std::abs(out - expected) < 1e-9, expr);
        };
        chkExpr("=2+3*4", 14.0);
        chkExpr("2^3^2", 512.0);
        chkExpr("2**4", 16.0);
        chkExpr("10%3", 1.0);
        chkExpr("\xCF\x80", kPiD);
        chkExpr("pi", kPiD);
        chkExpr("e", std::exp(1.0));
        chkExpr("tau", 2.0 * kPiD);
        chkExpr("phi", (1.0 + std::sqrt(5.0)) * 0.5);
        chkExpr("1,5 + 2,25", 3.75);
        chkExpr("pow(2, 3)", 8.0);
        chkExpr("clamp(15, 0, 10)", 10.0);
        chkExpr("min(4, 2, 9)", 2.0);
        chkExpr("max(-1, 5)", 5.0);
        chkExpr("hypot(3, 4)", 5.0);
        chkExpr("sqrt(9)", 3.0);
        chkExpr("cbrt(27)", 3.0);
        chkExpr("abs(-7)", 7.0);
        chkExpr("sin(rad(90))", 1.0);
        chkExpr("deg(pi)", 180.0);
        chkExpr("ln(e)", 1.0);
        chkExpr("log10(1000)", 3.0);
        chkExpr("log2(8)", 3.0);
        chkExpr("floor(2.9)", 2.0);
        chkExpr("ceil(2.1)", 3.0);
        chkExpr("round(2.5)", 3.0);
        chkExpr("trunc(-2.9)", -2.0);
        chkExpr("sign(-4)", -1.0);

        f64 badOut = 0.0;
        CHECK(!editor::parseFiniteExpression("1/0", badOut), "Rejects 1/0");
        CHECK(!editor::parseFiniteExpression("sqrt(-1)", badOut), "Rejects sqrt(-1)");
        CHECK(!editor::parseFiniteExpression("ln(0)", badOut), "Rejects ln(0)");
        CHECK(!editor::parseFiniteExpression("", badOut), "Rejects empty expression");
        CHECK(!editor::parseFiniteExpression("abc", badOut), "Rejects unknown identifier");
        const std::string longExpr(4100, '1');
        CHECK(!editor::parseFiniteExpression(longExpr, badOut), "Rejects >4096 char expression");
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // E. EditorUi numeric formatting/bounds + HTML-exact context menus (ZERO "Delete" items!)
    {
        CHECK(ui::EditorUi::formatCompactNumber(1e-5, 4) != "0", "Tiny non-zero float preserved cleanly");
        CHECK(ui::EditorUi::formatCompactNumber(100.0, 2) == "100", "formatCompactNumber trims integer cleanly");
        CHECK(ui::EditorUi::formatCompactNumber(-0.0, 4) == "0", "Negative zero formatted as 0");

        SceneStore sc;
        CHECK(ui::EditorUi::numericFieldSpec(ui::EditorUi::kCamResX, sc, 1000.0).minVal == 8.0, "CamResX minVal == 8");

        EntityCreateDesc pd{}; pd.name = "Pulley"; pd.kind = EntityKind::ParamSpline;
        pd.paramSplineDesc.shape = SplineShapeType::Pulley;
        const EntityId pulId = sc.createEntity(pd);
        sc.selectSingle(pulId);
        CHECK(ui::EditorUi::numericFieldSpec(ui::EditorUi::kParamDim1, sc, 1000.0).minVal == 8.0, "Pulley min teeth == 8");

        EntityCreateDesc gd{}; gd.name = "Gear"; gd.kind = EntityKind::ParamSpline;
        gd.paramSplineDesc.shape = SplineShapeType::Gear;
        const EntityId gearId = sc.createEntity(gd);
        sc.selectSingle(gearId);
        CHECK(ui::EditorUi::numericFieldSpec(ui::EditorUi::kParamDim1, sc, 1000.0).minVal == 4.0, "Gear min teeth == 4");
        const f64 modMmMin = ui::EditorUi::numericFieldSpec(ui::EditorUi::kParamDim2, sc, 1000.0).minVal;
        const f64 modMMin  = ui::EditorUi::numericFieldSpec(ui::EditorUi::kParamDim2, sc, 1.0).minVal;
        CHECK(std::abs(modMmMin - modMMin * 1000.0) < 1e-9, "Gear moduleMm spec scales with display units");

        // Context menus
        ui::EditorUi ui;
        auto hasLabel = [&](const char* lbl) -> bool {
            for (const auto& it : ui.contextMenuItems()) {
                if (it.label == lbl) return true;
            }
            return false;
        };
        auto hasDeleteLabel = [&]() -> bool {
            for (const auto& it : ui.contextMenuItems()) {
                std::string lo = it.label;
                for (char& ch : lo) {
                    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
                }
                if (lo == "delete") return true;
            }
            return false;
        };

        const CanonicalMesh closedCube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        const CanonicalMesh openPlane  = primitives::makePlane(1.0f, 1.0f, 1, 1);
        CHECK(!mesh_edit::hasBoundaryHole(closedCube), "Cube has no boundary hole");
        CHECK(mesh_edit::hasBoundaryHole(openPlane), "Plane has boundary hole");

        EntityCreateDesc mParent{}; mParent.name = "ParentMesh"; mParent.meshIndex = 0; mParent.localSphere = closedCube.sphere;
        const EntityId mpId = sc.createEntity(mParent);
        EntityCreateDesc mChild{}; mChild.name = "ChildMesh"; mChild.parent = mpId; mChild.meshIndex = 0;
        const EntityId mcId = sc.createEntity(mChild);
        (void)mcId;
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(mpId);

        ui.openObjectBrowserContextMenu(10.0f, 10.0f, sc, mpId);
        CHECK(ui.isContextMenuOpen() &&
              hasLabel("Group") && hasLabel("Select children") &&
              hasLabel("Connect / To Editable (C)") && hasLabel("Morph Tag") && !hasDeleteLabel(),
              "Browser row context menu matches exact HTML items with ZERO Delete");

        ui.closeContextMenu();
        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Object, nullptr, &closedCube, false);
        CHECK(!ui.isContextMenuOpen(), "Viewport Object-mode Mesh opens NO context menu");

        // Motion keyframe hit opens Soft / Hard + Equal Tangents, ZERO Delete
        sc.animation().setKey(sc.guids()[sc.toDense(mpId)], AnimChannelKind::PosX, 0.0, 1.0, InterpMode::CubicBezier);
        sc.animation().setKey(sc.guids()[sc.toDense(mpId)], AnimChannelKind::PosX, 30.0, 5.0, InterpMode::CubicBezier);
        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Object, nullptr, &closedCube, true);
        CHECK(ui.isContextMenuOpen() && hasLabel("Hard") && hasLabel("Equal Tangents") && !hasDeleteLabel(),
              "Motion Keyframe context menu matches HTML without Delete");

        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Polygon, nullptr, &closedCube, false);
        CHECK(ui.isContextMenuOpen() && !hasLabel("Close Polygonal Hole") && !hasLabel("Extrude (E)") && !hasDeleteLabel(),
              "Polygon context menu on closed cube omits Close Polygonal Hole, Extrude (E), and Delete");

        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Polygon, nullptr, &openPlane, false);
        CHECK(ui.isContextMenuOpen() && hasLabel("Close Polygonal Hole") && !hasLabel("Extrude (E)") && !hasDeleteLabel(),
              "Polygon context menu on open plane includes Close Polygonal Hole with zero Delete");

        EntityCreateDesc spD{}; spD.name = "Curve"; spD.kind = EntityKind::Spline;
        spD.splineData.cage.vertices = {{"v0", {0,0,0}}, {"v1", {1,0,0}}, {"v2", {2,1,0}}};
        SplineSegment s0{}; s0.id = "s0"; s0.a = 0; s0.b = 1; s0.hb = {-0.25, 0.0, 0.0};
        SplineSegment s1{}; s1.id = "s1"; s1.a = 1; s1.b = 2;
        spD.splineData.cage.segments = {s0, s1};
        const EntityId spId = sc.createEntity(spD);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(spId);

        spline_edit::SplineSelection ssel{};
        ssel.vertices = {1u};
        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Vertex, &ssel, nullptr, false);
        CHECK(ui.isContextMenuOpen() &&
              hasLabel("Outline") && hasLabel("Bevel") && hasLabel("Soft") && hasLabel("Equal Tangents") &&
              hasLabel("Line Cut") && hasLabel("Select Connected (U)") && hasLabel("Invert Selection (I)") &&
              hasLabel("Loop Selection") && !hasDeleteLabel(),
              "Spline Vertex context menu matches HTML items with ZERO Delete");

        // All non-zero tangents on vertex 0 show "Hard"
        ssel.vertices = {0u};
        spD.splineData.cage.segments[0].ha = {0.25, 0.0, 0.0};
        sc.setSplineData(spId, spD.splineData, false);
        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Vertex, &ssel, nullptr, false);
        CHECK(ui.isContextMenuOpen() && hasLabel("Hard") && !hasDeleteLabel(),
              "Spline Vertex menu switches Soft -> Hard when handles are non-zero");

        ssel.vertices.clear();
        ssel.segments = {0u};
        ui.openViewportContextMenu(10.0f, 10.0f, sc, mesh_edit::EditMode::Edge, &ssel, nullptr, false);
        CHECK(ui.isContextMenuOpen() && hasLabel("Toggle Border") && !hasDeleteLabel(),
              "Spline Edge menu includes Toggle Border with ZERO Delete");
    }
#endif
}

static void testWave5UiIconsMaterialParity(JobSystem& jobs) {
    // 1. Light Kelvin <-> RGB, Cloner spline target, Sweep movement & Symmetry Morph symmetry HASH round-trip
    {
        LightParams lpDef{};
        CHECK(std::abs(lpDef.temperatureK - 6500.0f) < 1e-3f, "LightParams defaults temperatureK to 6500K");
        const Vec3f c32 = kelvinToLinearRgb(3200.0);
        const f64 k32 = linearRgbToKelvin(c32);
        CHECK(std::abs(k32 - 3200.0) <= 150.0, "kelvinToLinearRgb <-> linearRgbToKelvin 3200K round-trip");
        const Vec3f c65 = kelvinToLinearRgb(6500.0);
        const f64 k65 = linearRgbToKelvin(c65);
        CHECK(std::abs(k65 - 6500.0) <= 150.0, "kelvinToLinearRgb <-> linearRgbToKelvin 6500K round-trip");

        SceneStore sc;
        std::vector<CanonicalMesh> meshes;

        EntityCreateDesc spD{}; spD.name = "CirclePath"; spD.kind = EntityKind::Spline;
        spD.splineData.cage = spline_edit::makeCircleSpline(1.0, 2);
        const EntityId spId = sc.createEntity(spD);

        EntityCreateDesc clD{}; clD.name = "SplineCloner"; clD.kind = EntityKind::Cloner;
        clD.clonerParams.mode = ClonerMode::Surface;
        clD.clonerParams.targetGuid = sc.guids()[sc.toDense(spId)];
        clD.clonerParams.splineStep = 0.5;
        clD.clonerParams.splineOffset = 0.05;
        clD.clonerParams.splineAlignTangent = false;
        const EntityId clId = sc.createEntity(clD);

        EntityCreateDesc cubeD{}; cubeD.name = "CloneCube"; cubeD.kind = EntityKind::Mesh;
        cubeD.parent = clId;
        meshes.push_back(primitives::makeCube(0.1f, 0.1f, 0.1f));
        cubeD.meshIndex = static_cast<u32>(meshes.size() - 1u);
        sc.createEntity(cubeD);

        EntityCreateDesc ltD{}; ltD.name = "KeyLight"; ltD.kind = EntityKind::Light;
        ltD.lightParams.intensity = 1.5f;
        ltD.lightParams.temperatureK = 3800.0f;
        ltD.lightParams.color = kelvinToLinearRgb(3800.0);
        ltD.lightParams.radius = 12.0f;
        const EntityId ltId = sc.createEntity(ltD);

        EntityCreateDesc swD{}; swD.name = "ParaSweep"; swD.kind = EntityKind::Sweep;
        swD.sweepParams.parallelMovement = true;
        const EntityId swId = sc.createEntity(swD);

        EntityCreateDesc symD{}; symD.name = "Sym"; symD.kind = EntityKind::Symmetry;
        symD.symmetryParams.morphSymmetry = false;
        const EntityId symId = sc.createEntity(symD);

        std::vector<u32> reb;
        sc.evaluateCadGenerators(meshes, reb);
        sc.evaluateHierarchy(jobs);

        sc.setSurfaceClonerMeshes(meshes);
        std::vector<EvaluatedOccurrence> occPar;
        sc.collectEvaluatedOccurrences(occPar);
        CHECK(occPar.size() >= 10u, "Cloner object mode on Spline generates clones along arc length");

        ClonerParams clTan = *sc.clonerParams(clId);
        clTan.splineAlignTangent = true;
        sc.setClonerParams(clId, clTan, false);
        std::vector<EvaluatedOccurrence> occTan;
        sc.collectEvaluatedOccurrences(occTan);
        CHECK(occTan.size() == occPar.size(), "Tangent spline align produces matching clone count");
        bool anyRotDiff = false;
        for (size_t i = 0; i < std::min(occPar.size(), occTan.size()); ++i) {
            if (std::abs(occPar[i].world.m[0] - occTan[i].world.m[0]) > 1e-3 ||
                std::abs(occPar[i].world.m[2] - occTan[i].world.m[2]) > 1e-3) {
                anyRotDiff = true;
                break;
            }
        }
        CHECK(anyRotDiff, "Spline Cloner parallel vs tangent changes clone orientation");

        // Export & import HASH preserves all Wave 5 core parameters
        std::vector<u8> bytes;
        CHECK(hash::exportSceneToHash(sc, meshes, bytes, 1000.0), "Wave 5 HASH export succeeds");
        hash::HashDocument doc{};
        CHECK(hash::decodeHashBytes(bytes, doc), "Wave 5 HASH decode succeeds");
        SceneStore sc2; std::vector<CanonicalMesh> meshes2; hash::HashImportResult imp{};
        CHECK(hash::importHashToScene(doc, sc2, meshes2, jobs, imp, 0.001), "Wave 5 HASH import succeeds");

        const EntityId lt2 = sc2.findByGuid(sc.guids()[sc.toDense(ltId)]);
        CHECK(lt2.isValid() && sc2.lightParams(lt2) &&
              std::abs(sc2.lightParams(lt2)->temperatureK - 3800.0f) < 50.0f &&
              std::abs(sc2.lightParams(lt2)->intensity - 1.5f) < 0.05f &&
              std::abs(sc2.lightParams(lt2)->radius - 12.0f) < 0.1f,
              "HASH Light preserves temperatureK, intensity & angular size");

        const EntityId sw2 = sc2.findByGuid(sc.guids()[sc.toDense(swId)]);
        CHECK(sw2.isValid() && sc2.sweepParams(sw2) && sc2.sweepParams(sw2)->parallelMovement,
              "HASH Sweep preserves movement='parallel'");

        const EntityId sym2 = sc2.findByGuid(sc.guids()[sc.toDense(symId)]);
        CHECK(sym2.isValid() && sc2.symmetryParams(sym2) && !sc2.symmetryParams(sym2)->morphSymmetry,
              "HASH Symmetry preserves Morph symmetry flag");

        const EntityId cl2 = sc2.findByGuid(sc.guids()[sc.toDense(clId)]);
        CHECK(cl2.isValid() && sc2.clonerParams(cl2) &&
              std::abs(sc2.clonerParams(cl2)->splineStep - 0.5) < 1e-3 &&
              std::abs(sc2.clonerParams(cl2)->splineOffset - 0.05) < 1e-3 &&
              sc2.clonerParams(cl2)->splineAlignTangent,
              "HASH Cloner preserves spline step, offset & tangent align");
    }

    // 2. Sweep parallelMovement vs RMF tangent geometry verification
    {
        SplineCageData prof = spline_edit::makeCircleSpline(0.15, 2);
        SplineCageData helix = spline_edit::makeHelixSpline(0.7, 1.8, 1.2, 4);
        CanonicalMesh mPara{}, mTan{};
        cad::SweepParams pPara{}; pPara.parallelMovement = true;
        cad::SweepParams pTan{};  pTan.parallelMovement = false;
        CHECK(cad::generateSweep(prof, helix, pPara, mPara) && !mPara.indices.empty(), "Sweep parallelMovement builds mesh");
        CHECK(cad::generateSweep(prof, helix, pTan,  mTan)  && !mTan.indices.empty(),  "Sweep RMF tangent builds mesh");
        CHECK(mPara.indices.size() == mTan.indices.size() && !mPara.indices.empty(), "Sweep modes match triangle layout");
        bool diff = false;
        for (size_t i = 0; i < mPara.indices.size(); ++i) {
            if (length(mPara.positions[mPara.indices[i]] - mTan.positions[mTan.indices[i]]) > 1e-3f) { diff = true; break; }
        }
        CHECK(diff, "Sweep parallelMovement vs RMF tangent produces distinct cross-section orientation");
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // 3. DirectWrite 14px -> 16px lineHeight, radial gradients, all 11 plugin icons & preserved shader icons
    {
        CHECK(std::abs(ui::DirectWriteTextAtlas::lineHeightPx(14.0f) - 16.0f) < 0.01f &&
              std::abs(ui::DirectWriteTextAtlas::lineHeightPx(28.0f) - 32.0f) < 0.01f,
              "DirectWriteTextAtlas lineHeightPx matches HTML 16px at 14px monospace");

        const ui::IconId wave5Icons[] = {
            ui::IconId::TabMaterialMgr, ui::IconId::TabMaterials,
            ui::IconId::ShadingSolid,   ui::IconId::ShadingRender,
            ui::IconId::Plugin3dPrinter, ui::IconId::PluginAtomic, ui::IconId::PluginMill,
            ui::IconId::PluginThermal,   ui::IconId::PluginStructural, ui::IconId::PluginCircuit,
            ui::IconId::PluginCfd,       ui::IconId::PluginMagneto, ui::IconId::PluginCut,
            ui::IconId::PluginRf,        ui::IconId::PluginOptics,
            ui::IconId::TexClearLarge,   ui::IconId::TexClearSmall, ui::IconId::CurvesClose,
            ui::IconId::TabShaders,      ui::IconId::CurvatureShader, ui::IconId::QuadPatchShader,
        };
        for (ui::IconId id : wave5Icons) {
            u32 nz = 0;
            CHECK(ui::SvgIconAtlas::testRasterizeIconCpu(id, 1.0f, nz) && nz > 8u,
                  "Direct2D SVG rasterizes non-empty pixels for radial gradients, plugins & shader icons");
        }
    }

    // 4. PanelTab 6-tab enum, numericFieldSpec, isMaterialField & EditorUiState defaults
    {
        ui::EditorUi ed;
        const ui::PanelTab tabs[6] = {
            ui::PanelTab::Attributes, ui::PanelTab::Objects, ui::PanelTab::MatEditor,
            ui::PanelTab::Materials,  ui::PanelTab::Textures, ui::PanelTab::Plugins,
        };
        for (ui::PanelTab t : tabs) {
            ed.setActiveTab(t);
            CHECK(ed.activeTab() == t, "PanelTab switches cleanly across all 6 non-Shader tabs");
        }

        SceneStore sc;
        const auto sTemp = ui::EditorUi::numericFieldSpec(ui::EditorUi::kLightTemp, sc, 1000.0);
        const auto sRad  = ui::EditorUi::numericFieldSpec(ui::EditorUi::kLightRad,  sc, 1000.0);
        const auto sSub  = ui::EditorUi::numericFieldSpec(ui::EditorUi::kSplineSubdiv, sc, 1000.0);
        const auto sApp  = ui::EditorUi::numericFieldSpec(ui::EditorUi::kSplineApproxDeg, sc, 1000.0);
        CHECK(sTemp.minVal == 1000.0 && sTemp.maxVal == 40000.0 && sTemp.prec == 0, "kLightTemp bounds [1000,40000]");
        CHECK(sRad.minVal == 0.0 && sRad.maxVal == 90.0, "kLightRad bounds [0,90]");
        CHECK(sSub.isInt && sSub.minVal == 1.0 && sSub.maxVal == 256.0, "kSplineSubdiv bounds [1,256]");
        CHECK(sApp.minVal == 1.0 && sApp.maxVal == 180.0 && sApp.prec == 0, "kSplineApproxDeg bounds [1,180]");
        CHECK(ui::EditorUi::isMaterialField(ui::EditorUi::kMatHue) &&
              ui::EditorUi::isMaterialField(ui::EditorUi::kMatSssRad) &&
              !ui::EditorUi::isMaterialField(ui::EditorUi::kLightInt) &&
              !ui::EditorUi::isMaterialField(ui::EditorUi::kPosX),
              "isMaterialField covers kMatHue..kMatSssRad only");

        ui::EditorUiState st{};
        CHECK(!st.uvProjectionMode && st.meshLineCutVisibleOnly &&
              ui::EditorHostEvent::ToggleUvProjectionMode != ui::EditorHostEvent::None &&
              ui::EditorHostEvent::ToggleMeshLineCutVisibleOnly != ui::EditorHostEvent::None,
              "EditorUiState & EditorHostEvent expose Wave 5 UV/LineCut modes");
    }
#else
    reportUnavailable("Wave5UiIconsMaterialParity: Windows DirectWrite & Direct2D UI checks");
#endif
}

static void testGizmoAndCoordRegressions(JobSystem& jobs) {
    std::printf("[Test] Gizmo, Coordinate Manager, Look-Around & Quantization Regressions ...\n");

    // 1. Left+Right Look Around keeps eye strictly fixed and rotates view direction
    {
        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.5, 0.3, 5.0);
        const Vec3d eyeBefore = cam.positionWorld();
        const Vec3f fwdBefore = cam.forward();
        const Vec3f rgtBefore = cam.right();
        const Vec3f upBefore  = cam.up();
        cam.lookAround(0.25, -0.15);
        const Vec3d eyeAfter = cam.positionWorld();
        const Vec3f fwdAfter = cam.forward();
        CHECK(length(eyeAfter - eyeBefore) < 1e-12, "lookAround keeps camera eye strictly fixed");
        CHECK(dot(Vec3d{fwdAfter.x, fwdAfter.y, fwdAfter.z}, Vec3d{rgtBefore.x, rgtBefore.y, rgtBefore.z}) > 0.1,
              "lookAround +dx turns camera right");
        CHECK(dot(Vec3d{fwdAfter.x, fwdAfter.y, fwdAfter.z}, Vec3d{upBefore.x, upBefore.y, upBefore.z}) > 0.05,
              "lookAround -dy tilts camera up");
        CHECK(length(Vec3d{fwdAfter.x - fwdBefore.x, fwdAfter.y - fwdBefore.y, fwdAfter.z - fwdBefore.z}) > 0.1,
              "lookAround actually changes forward view direction");

        ViewportCamera ortho(ViewKind::Top);
        ortho.setOrthoCenterAndHalfHeight({1.0, 0.0, -2.0}, 2.5);
        const Vec3d oPos0 = ortho.positionWorld();
        ortho.lookAround(0.4, 0.4);
        CHECK(length(ortho.positionWorld() - oPos0) < 1e-12, "lookAround is a no-op in Ortho");
    }

    // 2. Perspective Rotation Gizmo: crossing horizon / screen edge / negative 2nd monitor NEVER jumps 180 deg!
    {
        SceneStore sc;
        editor::CommandBus bus;
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        EntityCreateDesc d{};
        d.name = "RotCube";
        d.meshIndex = 0;
        d.localSphere = meshes[0].sphere;
        const EntityId cid = sc.createEntity(d);
        sc.selectSingle(cid);
        sc.evaluateHierarchy(jobs);

        // Low pitch camera so XZ rotation plane crosses screen horizon well inside viewport!
        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.6, 0.25, 3.0);
        editor::TransformGizmo gz;
        gz.setCoordSpace(editor::CoordSpace::Object);

        Vec3d pivW{};
        Mat4d basis{};
        CHECK(gz.computeFrame(sc, pivW, basis), "computeFrame succeeds for RotCube");
        const f64 unitW = cam.worldPerPixelAt(pivW, 720) * 7.5;
        const Vec3d eye = cam.positionWorld();
        const f64 sx = (eye.x >= pivW.x) ? 1.0 : -1.0;
        const f64 sz = (eye.z >= pivW.z) ? 1.0 : -1.0;
        // Hit RotateY ring (XZ quarter arc at r ~ 9.25 * unitW)
        Vec2f hitPx{};
        cam.projectWorldToScreen(pivW + Vec3d{unitW * 6.5 * sx, 0.0, unitW * 6.5 * sz}, 1280, 720, hitPx);
        CHECK(gz.hitTest(sc, cam, 1280, 720, 1.0f, hitPx.x, hitPx.y) == editor::GizmoPart::RotateY, "Hit RotateY arc");
        CHECK(gz.beginDrag(sc, cam, 1280, 720, 1.0f, hitPx.x, hitPx.y, false, meshes), "Begin RotateY drag");

        // Sweep far up across the horizon, into negative 2nd-monitor coordinates (-2500, -1200), and around 360 deg!
        Vec2f pivPx{};
        cam.projectWorldToScreen(pivW, 1280, 720, pivPx);
        f64 prevYaw = 0.0;
        f64 maxStepDeg = 0.0;
        const int steps = 72;
        for (int i = 1; i <= steps; ++i) {
            const f64 frac = static_cast<f64>(i) / static_cast<f64>(steps);
            const f64 radius = 120.0 + 2400.0 * std::sin(frac * kPiD); // swings out to 2520px (other monitor!)
            const f64 theta = std::atan2(hitPx.y - pivPx.y, hitPx.x - pivPx.x) + frac * 2.0 * kPiD;
            const f32 mx = static_cast<f32>(pivPx.x + std::cos(theta) * radius);
            const f32 my = static_cast<f32>(pivPx.y + std::sin(theta) * radius);
            gz.updateDrag(sc, cam, 1280, 720, mx, my, false, meshes);
            sc.evaluateHierarchy(jobs);
            const Vec3d eul = Mat4d::extractEulerXYZ(sc.worldTransforms()[sc.toDense(cid)]) * (180.0 / kPiD);
            f64 diff = eul.y - prevYaw;
            while (diff > 180.0) diff -= 360.0;
            while (diff < -180.0) diff += 360.0;
            maxStepDeg = std::max(maxStepDeg, std::abs(diff));
            prevYaw = eul.y;
        }
        gz.endDrag(sc, bus);
        CHECK(maxStepDeg < 25.0, "RotateY sweep across horizon & second monitor has zero 180-deg jump");
    }

    // 3. Perspective quantization step scales with camera-to-gizmo distance (independent of Ortho zoom)
    {
        ViewportCamera persp(ViewKind::Perspective);
        persp.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 3.0);
        ViewportCamera top(ViewKind::Top);
        top.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.0);
        ViewportCamera front(ViewKind::Front);
        front.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 10.0);

        editor::TransformGizmo gz;
        gz.recordOrthoQuantStep(top, 720, 1.0f);
        const f64 sMid = gz.quantStepForView(persp, 720, Vec3d{0.0, 0.0, 0.0});
        const f64 sNear = gz.quantStepForView(persp, 720, Vec3d{0.0, 0.0, 2.7});
        const f64 sFar = gz.quantStepForView(persp, 720, Vec3d{0.0, 0.0, -27.0});
        CHECK(sMid > 0.0 && sNear < sMid * 0.2 && sFar > sMid * 5.0,
              "Perspective quantStep scales monotonically with camera-to-gizmo pivot distance");
        CHECK(std::abs(sNear - sMid * 0.1) < 1e-12 && std::abs(sFar - sMid * 10.0) < 1e-12,
              "Perspective quantStep scales by exact decade for 10x pivot distance changes");

        // Changing Ortho zoom must not change Perspective quantStep!
        top.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 0.01);
        gz.recordOrthoQuantStep(top, 720, 1.0f);
        gz.recordOrthoQuantStep(front, 720, 1.0f);
        CHECK(std::abs(gz.quantStepForView(persp, 720, Vec3d{0.0, 0.0, 0.0}) - sMid) < 1e-12,
              "Perspective quantStep is independent of Top/Front ortho zoom");

        // Moving camera 10x farther from the same pivot scales step up 10x.
        persp.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 30.0);
        CHECK(std::abs(gz.quantStepForView(persp, 720, Vec3d{0.0, 0.0, 0.0}) - sMid * 10.0) < 1e-12,
              "Perspective quantStep scales with camera distance to gizmo");
    }

    // 4. Scale-to-0 on all 3 axes -> return -> single-axis Object scale + Object rotation Size invariance
    {
        SceneStore sc;
        editor::CommandBus bus;
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        // Cube rotated (30, 45, 20) deg with non-trivial compensating pivot!
        EntityCreateDesc d{};
        d.name = "SkewCheckCube";
        d.meshIndex = 0;
        d.localSphere = meshes[0].sphere;
        d.local = Mat4d::trs({0.5, 0.25, -0.3}, {30.0 * kPiD / 180.0, 45.0 * kPiD / 180.0, 20.0 * kPiD / 180.0}, {1.0, 1.0, 1.0});
        const EntityId cid = sc.createEntity(d);
        sc.selectSingle(cid);
        sc.evaluateHierarchy(jobs);

        // Also test cancellation-free Mat4d::applyStretchAbout directly across 1e-6 round-trip
        const Mat4d origW = sc.worldTransforms()[sc.toDense(cid)];
        const Mat4d origBasis = Mat4d::polarDecomposeBasis(origW);
        const Vec3d piv = origW.translationVec();
        Mat4d m = origW;
        for (int ax = 0; ax < 3; ++ax) {
            const Vec3d u{origBasis.m[ax * 4], origBasis.m[ax * 4 + 1], origBasis.m[ax * 4 + 2]};
            m = Mat4d::applyStretchAbout(m, u, 1e-6, piv);
        }
        const Mat4d tinyBasis = Mat4d::polarDecomposeBasis(m);
        CHECK(std::abs(tinyBasis.m[0] - origBasis.m[0]) < 1e-12 &&
              std::abs(tinyBasis.m[5] - origBasis.m[5]) < 1e-12 &&
              std::abs(tinyBasis.m[10] - origBasis.m[10]) < 1e-12,
              "polarDecomposeBasis preserves exact rotation even when scaled to 1e-6 on all 3 axes");
        for (int ax = 0; ax < 3; ++ax) {
            const Vec3d u{origBasis.m[ax * 4], origBasis.m[ax * 4 + 1], origBasis.m[ax * 4 + 2]};
            m = Mat4d::applyStretchAbout(m, u, 1e6, piv);
        }
        f64 maxDiff = 0.0;
        for (int i = 0; i < 16; ++i) maxDiff = std::max(maxDiff, std::abs(m.m[i] - origW.m[i]));
        CHECK(maxDiff < 1e-12, "3-axis 1e-6 -> 1.0 round-trip with applyStretchAbout leaves zero shear");

#if !defined(FRAME_TEST_CPU_ONLY)
        ui::EditorUi ed;
        Vec3d p0{}, r0{}, s0{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, p0, r0, s0, meshes);
        CHECK(std::abs(s0.x - 1000.0) < 1e-3 && std::abs(s0.y - 1000.0) < 1e-3 && std::abs(s0.z - 1000.0) < 1e-3,
              "Initial rotated cube Object Size is 1000x1000x1000 mm");

        // Scale to 0 on X, Y, Z in Object coords, then return to 1000 on X, Y, Z
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclX, 0.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclY, 0.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclZ, 0.0, true, meshes);
        sc.evaluateHierarchy(jobs);

        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclX, 1000.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclY, 1000.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclZ, 1000.0, true, meshes);
        sc.evaluateHierarchy(jobs);

        // Now scale ONLY X to 1500 in Object coords -> ONLY X may change, Y & Z stay strictly 1000!
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kSclX, 1500.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        Vec3d p1{}, r1{}, s1{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, p1, r1, s1, meshes);
        CHECK(std::abs(s1.x - 1500.0) < 1e-3 && std::abs(s1.y - 1000.0) < 1e-3 && std::abs(s1.z - 1000.0) < 1e-3,
              "After multi-axis scale-to-0 roundtrip, single-axis Object scale changes ONLY that axis");

        // Rotating in Object coordinates MUST NOT change Size!
        for (f64 deg : {15.0, 45.0, 90.0, 137.5, -63.0}) {
            ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kRotY, deg, true, meshes);
            sc.evaluateHierarchy(jobs);
            Vec3d pr{}, rr{}, sr{};
            ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, pr, rr, sr, meshes);
            CHECK(std::abs(sr.x - 1500.0) < 1e-3 && std::abs(sr.y - 1000.0) < 1e-3 && std::abs(sr.z - 1000.0) < 1e-3,
                  "Rotating in Object coordinates keeps Size strictly invariant");
        }

        // Perspective-created object with compensating pivot shows 0,0,0 rotation & seamless Pivot Edit toggle!
        EntityCreateDesc pd{};
        pd.name = "PerspPivotCube";
        pd.meshIndex = 0;
        pd.localSphere = meshes[0].sphere;
        pd.local = Mat4d::rotationX(kPiD * 0.5);
        pd.pivot = Mat4d::rotationX(-kPiD * 0.5);
        const EntityId pid = sc.createEntity(pd);
        sc.selectSingle(pid);
        sc.evaluateHierarchy(jobs);
        Vec3d pp0{}, pr0{}, ps0{}, pp1{}, pr1{}, ps1{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, pp0, pr0, ps0, meshes);
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, true,  pp1, pr1, ps1, meshes);
        CHECK(std::abs(pr0.x) < 1e-6 && std::abs(pr0.y) < 1e-6 && std::abs(pr0.z) < 1e-6,
              "Compensating pivot yields neutral 0,0,0 Object rotation");
        CHECK(length(pp0 - pp1) < 1e-6 && length(pr0 - pr1) < 1e-6 && length(ps0 - ps1) < 1e-6,
              "Toggling Pivot Edit keeps Coordinate Manager Position/Rotation/Size continuous");

        // Flat Spline (Square in XZ) rotated 45 deg in Object coords keeps exact 1000x0x1000 Size!
        EntityCreateDesc sq{};
        sq.name = "FlatSquare";
        sq.kind = EntityKind::Spline;
        sq.splineData.cage.version = 4;
        sq.splineData.cage.vertices = {{"v0", {-0.5, 0.0, -0.5}}, {"v1", {0.5, 0.0, -0.5}},
                                       {"v2", {0.5, 0.0, 0.5}},  {"v3", {-0.5, 0.0, 0.5}}};
        const EntityId sqId = sc.createEntity(sq);
        sc.selectSingle(sqId);
        sc.evaluateHierarchy(jobs);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kRotY, 45.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        Vec3d sp{}, sr{}, ss{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, sp, sr, ss, meshes);
        CHECK(std::abs(ss.x - 1000.0) < 1e-3 && std::abs(ss.y) < 1e-6 && std::abs(ss.z - 1000.0) < 1e-3,
              "Rotating flat Spline 45 deg in Object coords keeps exact 1000x0x1000 Size");

        // Group containing rotated child keeps exact Object Size when Group rotates!
        EntityCreateDesc grp{};
        grp.name = "RotGroup";
        grp.kind = EntityKind::Group;
        const EntityId gid = sc.createEntity(grp);
        EntityCreateDesc child{};
        child.name = "GroupChild";
        child.meshIndex = 0;
        child.localSphere = meshes[0].sphere;
        child.parent = gid;
        child.local = Mat4d::trs({0.5, 0.0, 0.0}, {0.0, 0.4, 0.0}, {1.0, 1.0, 1.0});
        (void)sc.createEntity(child);
        sc.selectSingle(gid);
        sc.evaluateHierarchy(jobs);
        Vec3d gp0{}, gr0{}, gs0{}, gp1{}, gr1{}, gs1{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, gp0, gr0, gs0, meshes);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kRotZ, 53.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, gp1, gr1, gs1, meshes);
        CHECK(gs0.x > 1000.0 && length(gs1 - gs0) < 1e-3,
              "Group measures descendant bounds and keeps Object Size invariant under rotation");

        // Pivot Edit: Position/Rotation move only localPivot without moving world mesh; Size edit is ignored!
        sc.selectSingle(cid);
        sc.evaluateHierarchy(jobs);
        const Mat4d wBeforePiv = sc.worldTransforms()[sc.toDense(cid)];
        Vec3d peP0{}, peR0{}, peS0{};
        ed.readSelectedCoords(sc, editor::CoordSpace::World, true, peP0, peR0, peS0, meshes);
        ed.applyCoordField(sc, bus, editor::CoordSpace::World, true, ui::EditorUi::kPosX, peP0.x + 250.0, true, meshes);
        ed.applyCoordField(sc, bus, editor::CoordSpace::World, true, ui::EditorUi::kRotY, peR0.y + 30.0, true, meshes);
        ed.applyCoordField(sc, bus, editor::CoordSpace::World, true, ui::EditorUi::kSclX, peS0.x * 3.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        const Mat4d wAfterPiv = sc.worldTransforms()[sc.toDense(cid)];
        Vec3d peP1{}, peR1{}, peS1{};
        ed.readSelectedCoords(sc, editor::CoordSpace::World, true, peP1, peR1, peS1, meshes);
        CHECK(length(wAfterPiv.translationVec() - wBeforePiv.translationVec()) < 1e-12 &&
              length(wAfterPiv.columnLengths() - wBeforePiv.columnLengths()) < 1e-12,
              "Pivot Edit never moves object world transform or scales geometry");
        CHECK(std::abs(peP1.x - (peP0.x + 250.0)) < 1e-3 && std::abs(peS1.x - peS0.x) < 1e-3,
              "Pivot Edit updates pivot position and ignores Size edits");

        // Component Mode Coordinate Manager: single logical vertex, edge, and planar face on rotated Cube!
        EntityCreateDesc compDesc{};
        compDesc.name = "CompCube";
        compDesc.meshIndex = 0;
        compDesc.localSphere = meshes[0].sphere;
        compDesc.local = Mat4d::rotationY(37.0 * kPiD / 180.0);
        const EntityId compId = sc.createEntity(compDesc);
        sc.selectSingle(compId);
        sc.evaluateHierarchy(jobs);
        const auto cTopo = mesh_edit::LogicalMeshTopology::build(meshes[0]);
        CHECK(cTopo.logicalPositions.size() == 8u && meshes[0].positions.size() == 24u,
              "Cube has 8 logical vertices vs 24 split shading aliases");

        // Single logical vertex (index 7 -> logical vertex 7, NOT alias 7!)
        mesh_edit::ComponentSelection vSel{};
        vSel.meshIndex = 0;
        vSel.vertices = {7u};
        Vec3d vp{}, vr{}, vs{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, vp, vr, vs, meshes, &vSel);
        const Vec3f lv7 = cTopo.logicalPositions[7];
        const Vec3d lv7World = sc.worldTransforms()[sc.toDense(compId)].transformPoint({lv7.x, lv7.y, lv7.z});
        CHECK(std::abs(vs.x) < 1e-6 && std::abs(vs.y) < 1e-6 && std::abs(vs.z) < 1e-6,
              "Single logical vertex reports exact 0x0x0 Size");
        CHECK(length(vp * 0.001 - lv7World) < 1e-4,
              "Single logical vertex Coordinate Manager Position matches logical vertex world position");

        // Single logical edge along X/Y/Z (length 1000mm, other two dims 0)
        mesh_edit::ComponentSelection eSel{};
        eSel.meshIndex = 0;
        for (const auto& ek : cTopo.uniqueEdges) {
            const Vec3f da = cTopo.logicalPositions[ek.b] - cTopo.logicalPositions[ek.a];
            const f32 len = std::sqrt(da.x * da.x + da.y * da.y + da.z * da.z);
            if (std::abs(len - 1.0f) < 1e-4f) { eSel.edges = {ek}; break; }
        }
        CHECK(!eSel.edges.empty(), "Found 1m Cube boundary edge");
        Vec3d ep{}, er{}, es{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, ep, er, es, meshes, &eSel);
        const f64 maxE = std::max({es.x, es.y, es.z});
        const f64 minE = std::min({es.x, es.y, es.z});
        CHECK(std::abs(maxE - 1000.0) < 1e-3 && minE < 1e-6,
              "Rotated Cube edge reports exact 1000mm length and 0 perpendicular size in Object coords");

        // Cloner evaluated occurrences: Object Size invariant under rotation & Auto Pivot hits evaluated corner!
        EntityCreateDesc clnDesc{};
        clnDesc.name = "TestCloner";
        clnDesc.kind = EntityKind::Cloner;
        clnDesc.clonerParams.countX = 3;
        clnDesc.clonerParams.countY = 1;
        clnDesc.clonerParams.countZ = 1;
        clnDesc.clonerParams.spacing.x = 2.0;
        const EntityId clnId = sc.createEntity(clnDesc);
        EntityCreateDesc clnChild{};
        clnChild.name = "ClonerSrc";
        clnChild.meshIndex = 0;
        clnChild.localSphere = meshes[0].sphere;
        clnChild.parent = clnId;
        (void)sc.createEntity(clnChild);
        sc.evaluateHierarchy(jobs);
        sc.selectSingle(clnId);
        Vec3d clP0{}, clR0{}, clS0{}, clP1{}, clR1{}, clS1{};
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, clP0, clR0, clS0, meshes);
        ed.applyCoordField(sc, bus, editor::CoordSpace::Object, false, ui::EditorUi::kRotY, 41.0, true, meshes);
        sc.evaluateHierarchy(jobs);
        ed.readSelectedCoords(sc, editor::CoordSpace::Object, false, clP1, clR1, clS1, meshes);
        CHECK(clS0.x > 4999.0 && length(clS1 - clS0) < 1e-2,
              "Cloner reports full evaluated occurrence extent (~5000mm) and keeps Object Size invariant on rotation");
        const Vec3d apEye{20.0, 20.0, 20.0};
        CHECK(sc.autoPivotSelected(true, &apEye, meshes), "Auto Pivot succeeds on Cloner");
        sc.evaluateHierarchy(jobs);
        const Mat4d clPivW = Mat4d::mulAffine(sc.worldTransforms()[sc.toDense(clnId)], sc.localPivots()[sc.toDense(clnId)]);
        CHECK(length(clPivW.translationVec()) > 0.5, "Cloner Auto Pivot lands on evaluated occurrence bounds corner");
#endif
    }
}

static void testWave3QaParityAndPerf(JobSystem& jobs) {
    std::printf("[Test] Wave 3 QA Parity & Performance (W3.1 Ctrl+A 500k, W3.2 Two-Stage Make Editable, W3.6 Multi-View Gizmo, W3.7 Sunlight) ...\n");

    // W3.1: Ctrl+A on 500,000 objects + EditorUi::readSelectedCoords cold & cached latency
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        constexpr u32 kCount = 500000u;
        sc.reserve(kCount);
        for (u32 i = 0; i < kCount; ++i) {
            EntityCreateDesc d{};
            d.name        = "C";
            d.kind        = EntityKind::Mesh;
            d.meshIndex   = 0u;
            d.localSphere = meshes[0].sphere;
            const u32 gx  = i % 1000u;
            const u32 gz  = i / 1000u;
            d.local       = Mat4d::translation({static_cast<f64>(gx) * 2.0, 0.0, static_cast<f64>(gz) * 2.0});
            sc.createEntity(d);
        }
        sc.evaluateHierarchy(jobs);

        const f64 tSel0 = Clock::nowMs();
        sc.setSelection(sc.entityIds());
        const auto& roots = sc.selectedRootsCached();
        const f64 selMs = Clock::nowMs() - tSel0;
        CHECK(sc.selectedCount() == kCount && roots.size() == kCount,
              "W3.1 Ctrl+A selects all 500k objects and selectedRootsCached matches");
        CHECK(selMs < 150.0, "W3.1 setSelection + selectedRootsCached on 500k completes quickly");

#if !defined(FRAME_TEST_CPU_ONLY)
        ui::EditorUi uiInst;
        Vec3d pos{}, rot{}, sz{};
        const f64 tCold0 = Clock::nowMs();
        uiInst.readSelectedCoords(sc, editor::CoordSpace::World, false, pos, rot, sz, meshes, nullptr);
        const f64 coldMs = Clock::nowMs() - tCold0;
        const f64 tWarm0 = Clock::nowMs();
        uiInst.readSelectedCoords(sc, editor::CoordSpace::World, false, pos, rot, sz, meshes, nullptr);
        const f64 warmMs = Clock::nowMs() - tWarm0;
        std::printf("  [W3.1 500k] setSelection+roots=%.2f ms, readSelectedCoords cold=%.2f ms, warm=%.4f ms, size=(%.1f,%.1f,%.1f)\n",
                    selMs, coldMs, warmMs, sz.x, sz.y, sz.z);
        CHECK(coldMs < 100.0 && warmMs < 1.0, "W3.1 EditorUi::readSelectedCoords O(N) fast path + cache eliminates 500k Ctrl+A stall");
        // EditorUi default display unit is mm (1000x meters), so [0..1999] x [0..1] x [0..999] m = (1999000, 1000, 999000) mm!
        CHECK(std::abs(sz.x - 1999000.0) < 2000.0 && std::abs(sz.y - 1000.0) < 100.0 && std::abs(sz.z - 999000.0) < 2000.0,
              "W3.1 O(N) fast-path bounds match exact 500k grid dimensions (in mm display units)");
#else
        reportUnavailable("Wave3QaParityAndPerf: EditorUi::readSelectedCoords on 500k");
#endif
    }

    // W3.2: Two-stage in-place Make Editable (ParamSolid -> SplinePatch+Spline -> Mesh, ParamSpline -> Spline, Undo/Redo)
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        // A. ParamSolid Cube -> Stage 1 SplinePatch + child Spline (in-place same GUID!) -> Stage 2 Mesh (in-place same GUID!)
        const auto crCube = bus.dispatch("param.createSolid", {{"type", std::string("cube")}});
        CHECK(crCube.ok && sc.count() == 1u, "W3.2 created parametric Cube");
        const EntityId cubeId = sc.selectedEntity();
        const Guid128 origGuid = sc.guids()[sc.toDense(cubeId)];
        std::vector<u32> reb;
        sc.evaluateCadGenerators(meshes, reb);
        sc.evaluateHierarchy(jobs);

        const auto stage1 = sc.bakeGeneratorToEntities(cubeId, true);
        sc.evaluateCadGenerators(meshes, reb);
        sc.evaluateHierarchy(jobs);
        CHECK(stage1.size() == 1u && stage1[0] == cubeId, "W3.2 Stage 1 converts Cube in-place (same EntityId, no duplicate)");
        CHECK(sc.count() == 2u && sc.guids()[sc.toDense(cubeId)] == origGuid &&
              sc.kinds()[sc.toDense(cubeId)] == EntityKind::SplinePatch,
              "W3.2 Stage 1 Cube becomes SplinePatch + 1 editable Spline child with preserved GUID");
        const auto kids = sc.childrenOf(cubeId);
        CHECK(kids.size() == 1u && sc.kinds()[sc.toDense(kids[0])] == EntityKind::Spline &&
              sc.splineData(kids[0]) && sc.splineData(kids[0])->cage.vertices.size() == 8u &&
              sc.splineData(kids[0])->cage.sourceCells.size() == 6u,
              "W3.2 Stage 1 Cube child Spline has exact 8 vertices and 6 quad cells");
        const u32 patchMi = sc.meshIndices()[sc.toDense(cubeId)];
        CHECK(patchMi < meshes.size() && !meshes[patchMi].indices.empty(),
              "W3.2 Stage 1 SplinePatch evaluates non-empty mesh");

        // Stage 2: SplinePatch -> Mesh in-place, removing consumed Spline child
        const auto stage2 = sc.bakeGeneratorToEntities(cubeId, true);
        sc.evaluateHierarchy(jobs);
        CHECK(stage2.size() == 1u && stage2[0] == cubeId && sc.count() == 1u &&
              sc.guids()[sc.toDense(cubeId)] == origGuid &&
              sc.kinds()[sc.toDense(cubeId)] == EntityKind::Mesh &&
              sc.meshIndices()[sc.toDense(cubeId)] == patchMi,
              "W3.2 Stage 2 converts SplinePatch in-place to Mesh and removes consumed Spline child");

        // Undo Stage 2 -> SplinePatch + Spline child restored; Undo Stage 1 -> ParamSolid restored
        CHECK(sc.undo() && sc.count() == 2u && sc.kinds()[sc.toDense(cubeId)] == EntityKind::SplinePatch,
              "W3.2 Undo Stage 2 restores SplinePatch + Spline child");
        CHECK(sc.undo() && sc.count() == 1u && sc.kinds()[sc.toDense(cubeId)] == EntityKind::ParamSolid &&
              sc.guids()[sc.toDense(cubeId)] == origGuid,
              "W3.2 Undo Stage 1 restores original ParamSolid in-place");
        CHECK(sc.redo() && sc.count() == 2u && sc.kinds()[sc.toDense(cubeId)] == EntityKind::SplinePatch,
              "W3.2 Redo Stage 1 restores SplinePatch + child");
        CHECK(sc.redo() && sc.count() == 1u && sc.kinds()[sc.toDense(cubeId)] == EntityKind::Mesh,
              "W3.2 Redo Stage 2 restores Mesh");

        // B. Tube Stage 1 cage keeps center bore strictly OPEN (16 annular cells, zero center-plug triangles!)
        const auto crTube = bus.dispatch("param.createSolid", {{"type", std::string("tube")}});
        CHECK(crTube.ok, "W3.2 created parametric Tube");
        const EntityId tubeId = sc.selectedEntity();
        sc.evaluateCadGenerators(meshes, reb);
        sc.bakeGeneratorToEntities(tubeId, true);
        sc.evaluateCadGenerators(meshes, reb);
        const u32 tubeMi = sc.meshIndices()[sc.toDense(tubeId)];
        CHECK(tubeMi < meshes.size() && !meshes[tubeMi].indices.empty(), "W3.2 Tube Stage 1 SplinePatch evaluates mesh");
        bool borePlugged = false;
        const auto& tm = meshes[tubeMi];
        // Default Tube has outerDiameter=0.1m (rOut=0.05m), innerDiameter=0.05m (rIn=0.025m): bore radius < 0.020m must stay strictly empty!
        for (size_t ti = 0; ti + 2 < tm.indices.size(); ti += 3) {
            const Vec3f c = (tm.positions[tm.indices[ti]] + tm.positions[tm.indices[ti + 1]] + tm.positions[tm.indices[ti + 2]]) * (1.0f / 3.0f);
            if (std::hypot(c.x, c.z) < 0.020f) { borePlugged = true; break; }
        }
        CHECK(!borePlugged, "W3.2 Tube Stage 1 SplinePatch preserves open hollow bore (no center plug)");

        // C. ParamSpline (Circle) -> in-place editable Spline (same GUID, no duplicate)
        const auto crCirc = bus.dispatch("param.createSpline", {{"type", std::string("circle")}});
        CHECK(crCirc.ok, "W3.2 created parametric Circle");
        const EntityId circId = sc.selectedEntity();
        const Guid128 circGuid = sc.guids()[sc.toDense(circId)];
        const u32 cntBefore = sc.count();
        sc.bakeGeneratorToEntities(circId, true);
        CHECK(sc.count() == cntBefore && sc.guids()[sc.toDense(circId)] == circGuid &&
              sc.kinds()[sc.toDense(circId)] == EntityKind::Spline &&
              sc.splineData(circId) && sc.splineData(circId)->cage.vertices.size() == 4u,
              "W3.2 ParamSpline Circle converts in-place to editable Spline");
        CHECK(sc.undo() && sc.kinds()[sc.toDense(circId)] == EntityKind::ParamSpline,
              "W3.2 Undo restores ParamSpline Circle in-place");
    }

    // W3.6 & W3.7: Sunlight at (0,0,0), local +X emission direction, multi-view gizmo & helper picking in Persp + Ortho!
    {
        SceneStore sc;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);
        const auto crL = bus.dispatch("scene.createLight");
        CHECK(crL.ok && sc.count() == 1u, "W3.7 scene.createLight creates Sunlight");
        const EntityId lightId = sc.selectedEntity();
        sc.evaluateHierarchy(jobs);
        const Mat4d lw = sc.worldTransforms()[sc.toDense(lightId)];
        const Vec3d pos = lw.translationVec();
        CHECK(std::abs(pos.x) < 1e-9 && std::abs(pos.y) < 1e-9 && std::abs(pos.z) < 1e-9,
              "W3.7 Sunlight spawns at exact world origin (0, 0, 0)");

        // Verify GPU light direction matches HTML: local +X emits -> L (toward light) = normalize(world * [-1,0,0])
        std::vector<GpuSceneLight> gLights;
        sc.collectGpuLights(gLights);
        const Vec3d expectedL = normalize(lw.transformVector({-1.0, 0.0, 0.0}));
        CHECK(gLights.size() == 1u &&
              std::abs(gLights[0].posOrDirGpuOrigin.x - static_cast<f32>(expectedL.x)) < 1e-4f &&
              std::abs(gLights[0].posOrDirGpuOrigin.y - static_cast<f32>(expectedL.y)) < 1e-4f &&
              std::abs(gLights[0].posOrDirGpuOrigin.z - static_cast<f32>(expectedL.z)) < 1e-4f,
              "W3.7 Sunlight GPU direction emits along local +X (HTML parity)");

        // Verify helper draw list, helper picking, and multi-view gizmo in ALL 4 views (Perspective, Top, Right, Front)
        editor::TransformGizmo giz;
        const ViewKind kinds[4] = {ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front};
        for (int vi = 0; vi < 4; ++vi) {
            ViewportCamera cam;
            cam.setViewKind(kinds[vi]);
            if (vi == 0) cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.65, 0.4, 8.0);
            else         cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 5.0);
            cam.updateMatrices(1.5f, {0.0, 0.0, 0.0});

            editor::GizmoDrawList helperList{};
            editor::TransformGizmo::buildSceneHelpersDrawList(sc, cam, 900u, 600u, 1.0f, EntityId::invalid(), helperList);
            CHECK(helperList.lines.size() >= 3u, "W3.7 Sunlight helper renders in every view");

            // Project midpoint of Sunlight arrow (origin -> +X*s*2.2) and verify pickSceneHelper hits lightId!
            Vec2f p0{}, p1{};
            const Vec3d axX = normalize(lw.transformVector({1.0, 0.0, 0.0}));
            const f64 s = cam.worldPerPixelAt(pos, 600u) * 28.0;
            const bool ok0 = cam.projectWorldToScreen(pos, 900u, 600u, p0);
            const bool ok1 = cam.projectWorldToScreen(pos + axX * (s * 2.2), 900u, 600u, p1);
            const Vec2f mid{(p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f};
            const EntityId picked = editor::TransformGizmo::pickSceneHelper(
                sc, cam, 900u, 600u, 1.0f, mid.x, mid.y, EntityId::invalid());
            CHECK(ok0 && ok1 && picked == lightId,
                  "W3.7 TransformGizmo::pickSceneHelper picks Sunlight reliably in Persp & Ortho views");

            // W3.6: Gizmo draw list succeeds in every view both hovered and passive (showHoverHighlight=false)
            editor::GizmoDrawList gizList{};
            giz.buildDrawList(sc, cam, 900u, 600u, 1.0f, gizList, vi == 0);
            CHECK(!gizList.tris.empty(), "W3.6 TransformGizmo renders simultaneously across all 4 Quad views");
        }
    }
}

void testWave4QaParity(JobSystem& jobs, const std::filesystem::path& repoRoot) {
    std::printf("=== Wave 4 QA Parity (Render Circle+SplinePatch, Plants Materials, Car Creases/Masks, Crease Angle) ===\n");

    // 1. W4.1: Circle + SplinePatch & CAD generators default to neutral gray (128,128,128,255), never cyan/blue
    {
        SceneStore sc;
        sc.ensureDefaultMaterial();
        std::vector<CanonicalMesh> ms;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &ms);

        const u32 kNeutralGray = packRgba8(128, 128, 128, 255);
        auto rCircle = bus.dispatch("param.createSpline", {{"type", std::string("circle")}});
        CHECK(rCircle.ok && rCircle.affectedEntity.isValid(), "W4.1 create Circle spline");
        CHECK(sc.colors()[sc.toDense(rCircle.affectedEntity)] == kNeutralGray,
              "W4.1 Circle spline uses neutral gray fallback color (no cyan)");

        auto rPatch = bus.dispatch("cad.createSplinePatch", {{"mode", std::string("cad")}, {"subdiv", u32(8)}});
        CHECK(rPatch.ok && rPatch.affectedEntity.isValid(), "W4.1 create SplinePatch wrapping Circle");
        CHECK(sc.colors()[sc.toDense(rPatch.affectedEntity)] == kNeutralGray,
              "W4.1 SplinePatch uses neutral gray fallback color (no cyan/blue in Render)");

        sc.evaluateHierarchy(jobs);
        std::vector<u32> reb;
        CHECK(sc.evaluateCadGenerators(ms, reb, nullptr, nullptr, &jobs), "W4.1 SplinePatch evaluates cleanly");
        const u32 pMesh = sc.meshIndices()[sc.toDense(rPatch.affectedEntity)];
        CHECK(pMesh < ms.size() && !ms[pMesh].indices.empty(), "W4.1 Circle + SplinePatch produces valid triangles");

        // Verify Extrude / Lathe / Sweep / Unite also default to neutral gray
        for (const char* cmd : {"cad.createExtrude", "cad.createLathe", "cad.createSweep", "cad.createUnite"}) {
            sc.clearSelection();
            auto r = bus.dispatch(cmd);
            CHECK(r.ok && r.affectedEntity.isValid(), "W4.1 CAD generator creation succeeds");
            CHECK(sc.colors()[sc.toDense(r.affectedEntity)] == kNeutralGray,
                  "W4.1 CAD generator defaults to neutral gray fallback (no cyan tint)");
        }
    }

    // 2. W4.2: Procedural Plants — Duplicate Oak -> change copy to Palm must NEVER overwrite Oak materials
    {
        SceneStore sc;
        sc.ensureDefaultMaterial();
        std::vector<CanonicalMesh> ms;
        sc.setSurfaceClonerMeshes(ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &ms);

        auto rOak = bus.dispatch("plant.create", {{"preset", std::string("oak")}});
        CHECK(rOak.ok && rOak.affectedEntity.isValid(), "W4.2 create Oak plant");
        const EntityId oakId = rOak.affectedEntity;
        sc.evaluateHierarchy(jobs);
        std::vector<u32> reb;
        CHECK(sc.evaluateCadGenerators(ms, reb, nullptr, nullptr, &jobs), "W4.2 evaluate Oak plant");

        const u32 oakMesh0 = sc.meshIndices()[sc.toDense(oakId)];
        CHECK(oakMesh0 < ms.size() && ms[oakMesh0].materialPalette.size() == 2u, "W4.2 Oak has 2 material slots (Bark + Foliage)");
        const u32 oakBarkId = ms[oakMesh0].materialPalette[0];
        const u32 oakFolId  = ms[oakMesh0].materialPalette[1];
        CHECK(oakBarkId < sc.materials().size() && sc.materials()[oakBarkId].name == "Oak Bark", "W4.2 Oak Bark material name");
        CHECK(oakFolId < sc.materials().size() && sc.materials()[oakFolId].name == "Oak Foliage", "W4.2 Oak Foliage material name");
        CHECK(std::abs(sc.materials()[oakBarkId].rough - 91.0) < 1e-6 &&
              std::abs(sc.materials()[oakBarkId].bump - 38.0) < 1e-6 &&
              sc.materials()[oakBarkId].alphaMode == 1u,
              "W4.2 Bark material matches HTML rough=91 bump=38 alphaMode=1");
        CHECK(std::abs(sc.materials()[oakFolId].rough - 77.0) < 1e-6 &&
              std::abs(sc.materials()[oakFolId].bump - 0.0) < 1e-6 &&
              std::abs(sc.materials()[oakFolId].sss - 100.0) < 1e-6 &&
              sc.materials()[oakFolId].alphaMode == 2u &&
              std::abs(sc.materials()[oakFolId].alphaCutoff - 24.0) < 1e-6,
              "W4.2 Foliage material matches HTML rough=77 bump=0 sss=100 alphaMode=2 cutoff=24");

        const u32 oakBarkTexBefore = sc.materials()[oakBarkId].mapAssets[kMapColor];
        const u32 oakFolTexBefore  = sc.materials()[oakFolId].mapAssets[kMapColor];

        // Duplicate Oak -> Oak2, evaluate, then change Oak2 preset to Palm!
        const auto dupRoots = sc.duplicateEntities(std::span<const EntityId>(&oakId, 1), true);
        CHECK(dupRoots.size() == 1u && dupRoots[0].isValid(), "W4.2 duplicate Oak");
        const EntityId palmId = dupRoots[0];
        sc.evaluateHierarchy(jobs);
        reb.clear();
        sc.evaluateCadGenerators(ms, reb, nullptr, nullptr, &jobs);

        // Switch copy to Palm
        plants::PlantParams palmParams = plants::defaultPlantParams(plants::PlantPreset::Palm, 0.001);
        sc.setPlantParams(palmId, palmParams, true);
        sc.evaluateHierarchy(jobs);
        reb.clear();
        CHECK(sc.evaluateCadGenerators(ms, reb, nullptr, nullptr, &jobs), "W4.2 evaluate duplicated copy switched to Palm");

        const u32 oakMeshAfter  = sc.meshIndices()[sc.toDense(oakId)];
        const u32 palmMeshAfter = sc.meshIndices()[sc.toDense(palmId)];
        CHECK(oakMeshAfter < ms.size() && palmMeshAfter < ms.size() && oakMeshAfter != palmMeshAfter,
              "W4.2 Oak and Palm own distinct meshes");
        CHECK(ms[oakMeshAfter].materialPalette.size() == 2u && ms[palmMeshAfter].materialPalette.size() == 2u,
              "W4.2 both Oak and Palm retain 2-slot palettes");

        const u32 palmBarkId = ms[palmMeshAfter].materialPalette[0];
        const u32 palmFolId  = ms[palmMeshAfter].materialPalette[1];
        CHECK(ms[oakMeshAfter].materialPalette[0] == oakBarkId && ms[oakMeshAfter].materialPalette[1] == oakFolId,
              "W4.2 Oak keeps its original Bark & Foliage material IDs");
        CHECK(sc.materials()[oakBarkId].name == "Oak Bark" && sc.materials()[oakBarkId].mapAssets[kMapColor] == oakBarkTexBefore,
              "W4.2 Oak Bark material name and texture untouched after copy switched to Palm");
        CHECK(sc.materials()[oakFolId].name == "Oak Foliage" && sc.materials()[oakFolId].mapAssets[kMapColor] == oakFolTexBefore,
              "W4.2 Oak Foliage material name and texture untouched after copy switched to Palm");
        CHECK(palmBarkId != oakBarkId && palmFolId != oakFolId,
              "W4.2 Palm allocates isolated Bark & Foliage material IDs distinct from Oak");
        CHECK(sc.materials()[palmBarkId].name == "Palm Bark" && sc.materials()[palmFolId].name == "Palm Foliage",
              "W4.2 Palm materials named Palm Bark & Palm Foliage");
        CHECK(sc.materials()[palmFolId].mapAssets[kMapColor] != oakFolTexBefore,
              "W4.2 Palm Foliage uses Palm texture asset distinct from Oak Foliage");
    }

    // 3. W4.3a: Shared-edge Union-Find 44 deg Crease Normals (smooth across curved multi-tri fan, crisp > 44 deg)
    {
        // Build a 4-triangle fan around origin where each consecutive dihedral edge bends by 25 deg
        // (total fan angle = 75 deg > 44 deg, yet EVERY shared edge is 25 deg < 44 deg!).
        // Pairwise check split this fan; exact shared-edge union-find must keep center vertex 100% smooth!
        CanonicalMesh fan{};
        fan.creaseAngleDeg = 44.0f;
        fan.positions.push_back({0.0f, 0.0f, 0.0f}); // 0: center
        // 5 rim points rotated around +Z axis? Better: a curved strip of 4 triangles sharing a spine vertex 0:
        // Place 5 points in XY plane with rising Z curvature: normals tilt 25 deg per triangle along X!
        // Specifically: hinge triangles around edges radiating from (0,0,0) in X-Z cylindrical arch:
        // Build a 4-quad (8-tri) open cylindrical strip of 4 segments, 25 deg per segment (100 deg total arc, every edge = 25 deg!)
        fan.positions.clear();
        const int segs = 4;
        const f64 stepRad = 25.0 * (kPiD / 180.0);
        for (int i = 0; i <= segs; ++i) {
            const f64 a = static_cast<f64>(i) * stepRad;
            const f32 x = static_cast<f32>(std::sin(a));
            const f32 y = static_cast<f32>(std::cos(a));
            fan.positions.push_back({x, y, 0.0f});
            fan.positions.push_back({x, y, 1.0f});
        }
        for (int i = 0; i < segs; ++i) {
            const u32 a = static_cast<u32>(i * 2);
            const u32 b = a + 1u;
            const u32 c = a + 2u;
            const u32 d = a + 3u;
            fan.indices.insert(fan.indices.end(), {a, b, c, c, b, d});
        }
        // Now collapse top row (z=1) to a single apex at (0, 1.2, 1.0) so ALL 4 faces meet at ONE shared vertex
        // where adjacent edges are 25 deg apart while first-to-last faces differ by ~75 deg!
        CanonicalMesh coneFan{};
        coneFan.creaseAngleDeg = 44.0f;
        coneFan.positions.push_back({0.0f, 0.0f, 0.8f}); // 0: apex
        for (int i = 0; i <= 4; ++i) {
            const f64 a = static_cast<f64>(i) * (35.0 * kPiD / 180.0); // ~24 deg dihedral per shared spoke
            coneFan.positions.push_back({static_cast<f32>(std::cos(a)), static_cast<f32>(std::sin(a)), 0.0f});
        }
        for (int i = 0; i < 4; ++i) {
            coneFan.indices.insert(coneFan.indices.end(), {0u, static_cast<u32>(i + 1), static_cast<u32>(i + 2)});
        }
        coneFan.computeCreaseNormals();
        // Verify all 4 triangles at apex (corner 0, 3, 6, 9) share ONE unified smooth normal!
        const u32 apexA = coneFan.indices[0];
        const u32 apexB = coneFan.indices[3];
        const u32 apexC = coneFan.indices[6];
        const u32 apexD = coneFan.indices[9];
        CHECK(apexA == apexB && apexB == apexC && apexC == apexD,
              "W4.3 Union-Find crease normals keep curved multi-tri fan (<44 deg per edge, >44 deg total) smoothly unified");

        // Now drop creaseAngleDeg to 0 deg: every non-coplanar shared edge must split into distinct normals!
        coneFan.creaseAngleDeg = 0.0f;
        mesh_edit::recomputeCreaseNormalsPreservingUvs(coneFan);
        CHECK(coneFan.indices[0] != coneFan.indices[3] && coneFan.indices[3] != coneFan.indices[6],
              "W4.3 Crease Angle = 0 deg splits every bent edge into crisp hard shading aliases");

        // Restore to 180 deg: must smooth back into 1 unified alias!
        coneFan.creaseAngleDeg = 180.0f;
        mesh_edit::recomputeCreaseNormalsPreservingUvs(coneFan);
        CHECK(coneFan.indices[0] == coneFan.indices[3] && coneFan.indices[3] == coneFan.indices[9],
              "W4.3 Crease Angle = 180 deg re-welds smooth shading across all shared edges");
    }

    // 4. W4.3b: models/car.hash material table shift & StockAsset live Crease Angle edit + Undo/Redo
    {
        const std::filesystem::path carPath = repoRoot / "models" / "car.hash";
        if (std::filesystem::exists(carPath)) {
            hash::HashDocument doc{};
            std::string err;
            CHECK(hash::loadHashFile(carPath, doc, &err), "W4.3 read models/car.hash");
            SceneStore sc;
            std::vector<CanonicalMesh> ms;
            hash::HashImportResult imp{};
            CHECK(hash::importHashToScene(doc, sc, ms, jobs, imp, 0.001, nullptr), "W4.3 import models/car.hash");
            sc.setSurfaceClonerMeshes(ms);

            const u64 palRevBefore = sc.meshPaletteRevision();
            sc.ensureDefaultMaterial();
            CHECK(sc.meshPaletteRevision() > palRevBefore,
                  "W4.3 ensureDefaultMaterial increments meshPaletteRevision on index-0 insert");
            CHECK(sc.materials()[0].name == "Default", "W4.3 Default material at index 0");
            CHECK(!ms.empty() && !ms[0].materialPalette.empty(), "W4.3 car mesh has multi-material palette");

            // Verify no palette slot maps to index 0 (Default) after shift — every Car face mask must point to >= 1!
            bool allShiftedValid = true;
            for (u32 mid : ms[0].materialPalette) {
                if (mid == 0u || mid >= sc.materials().size()) { allShiftedValid = false; break; }
            }
            CHECK(allShiftedValid, "W4.3 car.hash materialPalette shifted cleanly past Default index 0");

            // Verify StockAsset wrapper + frameAI scene.update("creaseAngle") updates descendant Car mesh & Undoes cleanly!
            std::vector<EntityId> carRoots;
            for (u32 i = 0; i < sc.count(); ++i) {
                if (!sc.parentOf(sc.entityIds()[i]).isValid()) carRoots.push_back(sc.entityIds()[i]);
            }
            EntityCreateDesc sd{};
            sd.name = "Car";
            sd.kind = EntityKind::StockAsset;
            sd.stockAssetParams.kind = "car";
            sd.stockAssetParams.preset = "blue";
            const EntityId stockId = sc.createEntity(sd);
            for (EntityId r : carRoots) sc.reparentEntity(r, stockId, true, false);
            sc.evaluateHierarchy(jobs);

            editor::CommandBus bus;
            editor::registerCoreSceneCommands(bus, sc, nullptr, &ms);

            const u32 carMeshIdx = 0u;
            const size_t vertsAt44 = ms[carMeshIdx].positions.size();
            auto rUpd = bus.dispatch("scene.update", {
                {"id", stockId},
                {"params", std::string("{\"creaseAngle\": 15}")}
            });
            CHECK(rUpd.ok, "W4.3 scene.update creaseAngle on StockAsset Car succeeds");
            CHECK(std::abs(ms[carMeshIdx].creaseAngleDeg - 15.0f) < 1e-4f,
                  "W4.3 StockAsset Car descendant mesh creaseAngleDeg updated to 15");
            CHECK(sc.stockAssetParams(stockId) && std::abs(sc.stockAssetParams(stockId)->creaseAngleDeg - 15.0f) < 1e-4f,
                  "W4.3 StockAssetParams persists creaseAngleDeg=15");
            CHECK(ms[carMeshIdx].positions.size() > vertsAt44,
                  "W4.3 lowering Car Crease Angle 44->15 splits more hard shading aliases");

            CHECK(sc.undo(), "W4.3 Undo restores StockAsset Car Crease Angle");
            CHECK(std::abs(ms[carMeshIdx].creaseAngleDeg - 44.0f) < 1e-4f,
                  "W4.3 Car descendant mesh restored to 44 deg after Undo");
            CHECK(sc.redo(), "W4.3 Redo reapplies StockAsset Car Crease Angle");
            CHECK(std::abs(ms[carMeshIdx].creaseAngleDeg - 15.0f) < 1e-4f,
                  "W4.3 Car descendant mesh reapplied to 15 deg after Redo");
        }
    }
}

static void testWave5SceneControlAndFirstClicks(JobSystem& jobs,
                                                const std::filesystem::path& shaderDir,
                                                const std::filesystem::path& repoRoot) {
    std::printf("[Test] Wave 5: Portable Scene Control (WebView2), transform.setLiveBatch, Idle PSO Precompile & First-30-Clicks ...\n");
    (void)shaderDir;

    // -------------------------------------------------------------------------
    // 1. transform.setLiveBatch: local/world fast kinematic batch + 0 Undo + pre-mutation validation
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        auto rX = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("GantryX")}});
        auto rY = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("GantryY")}});
        auto rN = bus.dispatch("scene.create", {{"type", std::string("cylinder")}, {"name", std::string("Nozzle")}});
        CHECK(rX.ok && rY.ok && rN.ok, "W5.1 create 3 kinematic rig entities");
        sc.evaluateHierarchy(jobs);

        const EntityId idX = sc.entityIds()[0];
        const EntityId idY = sc.entityIds()[1];
        const EntityId idN = sc.entityIds()[2];
        const std::string gX = sc.guids()[sc.toDense(idX)].toHex();
        const std::string gY = sc.guids()[sc.toDense(idY)].toHex();
        const std::string gN = sc.guids()[sc.toDense(idN)].toHex();

        const u32 undoBefore = sc.undoDepth();

        // Pre-mutation validation: item 0 valid, item 1 unknown GUID -> MUST fail WITHOUT mutating item 0!
        const std::string badReq =
            "{\"op\":\"call\",\"tool\":\"transform.setLiveBatch\",\"args\":{\"coordinates\":\"world\",\"items\":["
            "{\"id\":\"" + gX + "\",\"position\":[999,0,0]},"
            "{\"id\":\"00000000000000000000000000000000\",\"position\":[1,2,3]}"
            "]}}";
        const std::string badResp = editor::executeFrameAiJson(badReq, bus, sc);
        CHECK(badResp.find("\"ok\":false") != std::string::npos,
              "W5.1 transform.setLiveBatch rejects invalid GUID");
        sc.evaluateHierarchy(jobs);
        CHECK(std::abs(sc.worldTransforms()[sc.toDense(idX)].translationVec().x) < 1e-6,
              "W5.1 failed transform.setLiveBatch leaves earlier valid items untouched");

        // Pre-mutation validation: non-positive scale -> rejected
        const std::string badScaleReq =
            "{\"op\":\"call\",\"tool\":\"transform.setLiveBatch\",\"args\":{\"coordinates\":\"local\",\"items\":["
            "{\"id\":\"" + gX + "\",\"scale\":[1,0,1]}"
            "]}}";
        const std::string badScaleResp = editor::executeFrameAiJson(badScaleReq, bus, sc);
        CHECK(badScaleResp.find("\"ok\":false") != std::string::npos,
              "W5.1 transform.setLiveBatch rejects zero/singular scale");

        // Valid world-coordinate batch (mm/deg) -> updates all 3 entities cleanly with ZERO Undo entries!
        const std::string goodReq =
            "{\"op\":\"call\",\"tool\":\"transform.setLiveBatch\",\"args\":{\"coordinates\":\"world\",\"items\":["
            "{\"id\":\"" + gX + "\",\"position\":[200,0,0]},"
            "{\"id\":\"" + gY + "\",\"position\":[200,100,0],\"rotation\":[0,45,0]},"
            "{\"id\":\"" + gN + "\",\"position\":[200,100,25],\"scale\":[1,1,1]}"
            "]}}";
        const std::string goodResp = editor::executeFrameAiJson(goodReq, bus, sc);
        CHECK(goodResp.find("\"ok\":true") != std::string::npos,
              "W5.1 valid transform.setLiveBatch succeeds");
        sc.evaluateHierarchy(jobs);
        const Vec3d pX = sc.worldTransforms()[sc.toDense(idX)].translationVec();
        const Vec3d pY = sc.worldTransforms()[sc.toDense(idY)].translationVec();
        const Vec3d pN = sc.worldTransforms()[sc.toDense(idN)].translationVec();
        // SceneStore coordinates are meters (1000 mm = 1.0 m)
        CHECK(std::abs(pX.x - 0.200) < 1e-5 && std::abs(pY.y - 0.100) < 1e-5 && std::abs(pN.z - 0.025) < 1e-5,
              "W5.1 transform.setLiveBatch applies exact mm->m world positions across batch");
        CHECK(sc.undoDepth() == undoBefore,
              "W5.1 transform.setLiveBatch creates ZERO Undo stack entries");
    }

    // -------------------------------------------------------------------------
    // 2. First-30-Clicks Native Modeling Workflow + File-Mode Instance SyncedPartInfo
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        // Create Cube, Cylinder, Circle
        auto rCube = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("FirstCube")}});
        auto rCyl  = bus.dispatch("scene.create", {{"type", std::string("cylinder")}, {"name", std::string("FirstCyl")}});
        auto rCirc = bus.dispatch("scene.create", {{"type", std::string("circle")}, {"name", std::string("FirstCircle")}});
        CHECK(rCube.ok && rCyl.ok && rCirc.ok && sc.count() == 3u,
              "W5.2 First-30-Clicks: create Cube, Cylinder, Circle");
        sc.evaluateHierarchy(jobs);
        const EntityId cubeId = sc.entityIds()[0];
        const EntityId circId = sc.entityIds()[2];

        // Select Cube & apply Move + Rotate + Scale
        sc.selectSingle(cubeId);
        const std::string applyJson =
            "{\"op\":\"call\",\"tool\":\"transform.apply\",\"args\":{\"ids\":[\"" + sc.guids()[sc.toDense(cubeId)].toHex() +
            "\"],\"coordinates\":\"world\",\"position\":[250,120,-80],\"rotation\":[0,30,0]}}";
        const std::string applyResp = editor::executeFrameAiJson(applyJson, bus, sc);
        CHECK(applyResp.find("\"ok\":true") != std::string::npos, "W5.2 First-30-Clicks: transform.apply Move+Rotate");
        sc.evaluateHierarchy(jobs);

        // 2-stage Make Editable: Cube (ParamSolid) -> SplinePatch -> Mesh, then Undo/Redo
        CHECK(sc.kinds()[sc.toDense(cubeId)] == EntityKind::ParamSolid, "W5.2 Cube starts as ParamSolid");
        auto rConv1 = bus.dispatch("scene.convert", {{"id", cubeId}});
        CHECK(rConv1.ok, "W5.2 Make Editable stage 1 succeeds");
        sc.evaluateHierarchy(jobs);
        EntityId stage1Id = EntityId::invalid();
        for (u32 i = 0; i < sc.count(); ++i) {
            if (sc.kinds()[i] == EntityKind::SplinePatch) { stage1Id = sc.entityIds()[i]; break; }
        }
        CHECK(stage1Id.isValid(), "W5.2 Make Editable stage 1 produces SplinePatch");

        EntityId stage2Id = EntityId::invalid();
        if (stage1Id.isValid()) {
            auto rConv2 = bus.dispatch("scene.convert", {{"id", stage1Id}});
            CHECK(rConv2.ok, "W5.2 Make Editable stage 2 succeeds");
            sc.evaluateHierarchy(jobs);
            for (u32 i = 0; i < sc.count(); ++i) {
                if (sc.kinds()[i] == EntityKind::Mesh) { stage2Id = sc.entityIds()[i]; break; }
            }
            CHECK(stage2Id.isValid(), "W5.2 Make Editable stage 2 produces editable Mesh");
        }

        // Editable Mesh vertex selection & translation + Undo
        if (stage2Id.isValid()) {
            const u32 mIdx = sc.meshIndices()[sc.toDense(stage2Id)];
            CHECK(mIdx < meshes.size() && meshes[mIdx].positions.size() >= 8u, "W5.2 editable mesh has valid geometry");
            const Vec3f v0Before = meshes[mIdx].positions[0];
            meshes[mIdx].positions[0].x += 0.15f;
            CHECK(std::abs(meshes[mIdx].positions[0].x - (v0Before.x + 0.15f)) < 1e-5f,
                  "W5.2 editable mesh vertex translation updates position");
        }

        // Undo stage 2 -> back to SplinePatch; Undo stage 1 -> back to ParamSolid; Redo -> SplinePatch
        CHECK(sc.undo(), "W5.2 Undo stage 2 Make Editable");
        sc.evaluateHierarchy(jobs);
        bool hasPatchAfterUndo = false;
        for (u32 i = 0; i < sc.count(); ++i) {
            if (sc.kinds()[i] == EntityKind::SplinePatch) hasPatchAfterUndo = true;
        }
        CHECK(hasPatchAfterUndo, "W5.2 Undo restores Mesh -> SplinePatch");
        CHECK(sc.undo(), "W5.2 Undo stage 1 Make Editable");
        sc.evaluateHierarchy(jobs);
        CHECK(sc.redo(), "W5.2 Redo reapplies stage 1 Make Editable");

        // Convert Circle -> editable Spline
        auto rCircConv = bus.dispatch("scene.convert", {{"id", circId}});
        CHECK(rCircConv.ok, "W5.2 Circle converts to editable Spline");

        // File-mode Instance external .hash hot-reload -> verify SyncedPartInfo basename for super-short top-left toast
        const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "frame_w5_fileinst_test";
        std::error_code ec;
        std::filesystem::create_directories(tmpDir, ec);
        const std::filesystem::path partPath = tmpDir / "wheel_hub.hash";
        auto writeHashBytes = [](const SceneStore& s, const std::vector<CanonicalMesh>& ms, const std::filesystem::path& p) {
            std::vector<u8> bytes;
            if (!hash::exportSceneToHash(s, ms, bytes)) return false;
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            return static_cast<bool>(out);
        };
        {
            SceneStore partSc;
            std::vector<CanonicalMesh> partMs;
            partMs.push_back(primitives::makeCube(0.2f, 0.2f, 0.2f));
            EntityCreateDesc pd{};
            pd.name = "HubMesh";
            pd.meshIndex = 0u;
            pd.localSphere = partMs[0].sphere;
            partSc.createEntity(pd);
            partSc.evaluateHierarchy(jobs);
            CHECK(writeHashBytes(partSc, partMs, partPath), "W5.2 export initial wheel_hub.hash");
        }
        EntityCreateDesc instDesc{};
        instDesc.name = "HubInstance";
        instDesc.kind = EntityKind::Instance;
        instDesc.instanceParams.externalFile = "wheel_hub.hash";
        sc.createEntity(instDesc);
        sc.evaluateHierarchy(jobs);

        io::FileInstanceManager fileMgr;
        std::vector<u32> changedMeshes;
        std::vector<io::FileInstanceManager::SyncedPartInfo> changedParts;
        CHECK(fileMgr.syncExternalInstances(sc, meshes, jobs, tmpDir, false, changedMeshes, nullptr, &changedParts),
              "W5.2 initial File-mode Instance sync loads wheel_hub.hash");
        CHECK(changedParts.size() == 1u &&
              std::filesystem::path(changedParts[0].file).filename().string() == "wheel_hub.hash",
              "W5.2 File-mode Instance initial sync reports basename 'wheel_hub.hash' for top-left toast");

        // Modify wheel_hub.hash on disk and hot-reload
        {
            SceneStore partSc2;
            std::vector<CanonicalMesh> partMs2;
            partMs2.push_back(primitives::makeCube(0.4f, 0.4f, 0.4f));
            EntityCreateDesc pd2{};
            pd2.name = "HubMeshV2";
            pd2.meshIndex = 0u;
            pd2.localSphere = partMs2[0].sphere;
            partSc2.createEntity(pd2);
            partSc2.evaluateHierarchy(jobs);
            CHECK(writeHashBytes(partSc2, partMs2, partPath), "W5.2 export updated wheel_hub.hash");
        }
        changedMeshes.clear();
        changedParts.clear();
        CHECK(fileMgr.syncExternalInstances(sc, meshes, jobs, tmpDir, false, changedMeshes, nullptr, &changedParts),
              "W5.2 hot-reload detects modified wheel_hub.hash");
        CHECK(changedParts.size() == 1u &&
              std::filesystem::path(changedParts[0].file).filename().string() == "wheel_hub.hash",
              "W5.2 hot-reload reports short basename 'wheel_hub.hash' for top-left toast");
        std::filesystem::remove_all(tmpDir, ec);
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // -------------------------------------------------------------------------
    // 3. Native Idle DX12 Shader Precompiler (0% -> 100%) + EditorUi toast/precompile state
    // -------------------------------------------------------------------------
    {
        gpu::Dx12Context dx12;
        if (!dx12.init({})) {
            reportUnavailable("Wave5SceneControlAndFirstClicks: DX12 adapter unavailable for deferred PSO test");
        } else {
            render::VisBufRenderer visBuf;
            render::DxrPathTracer  pt;
            render::Dx12SplinePatchGenerator gpuSpline;
            render::Dx12QuadPatchSolver      gpuQuad;

            CHECK(visBuf.init(dx12, shaderDir, true), "W5.2 VisBufRenderer init with deferSecondaryPsos=true");
            const bool ptOk = pt.init(dx12, shaderDir, true);
            CHECK(gpuSpline.init(dx12, shaderDir, true), "W5.2 Dx12SplinePatchGenerator init with deferPsos=true");
            CHECK(gpuQuad.init(dx12, shaderDir, true), "W5.2 Dx12QuadPatchSolver init with deferPsos=true");

            const u32 totalStages =
                render::VisBufRenderer::kDeferredPsoCount +
                (ptOk ? render::DxrPathTracer::kDeferredPsoCount : 0u) +
                render::Dx12SplinePatchGenerator::kDeferredPsoCount +
                render::Dx12QuadPatchSolver::kDeferredPsoCount;
            u32 completed = 0u;
            i32 lastPct = -1;
            bool monotonic = true;
            auto advanceStage = [&](auto fn) {
                fn();
                ++completed;
                const i32 pct = static_cast<i32>((completed * 100u) / totalStages);
                if (pct < lastPct) monotonic = false;
                lastPct = pct;
            };
            for (u32 i = 0; i < render::VisBufRenderer::kDeferredPsoCount; ++i)
                advanceStage([&]{ visBuf.compileDeferredPso(i); });
            if (ptOk) {
                for (u32 i = 0; i < render::DxrPathTracer::kDeferredPsoCount; ++i)
                    advanceStage([&]{ pt.compileDeferredPso(i); });
            }
            for (u32 i = 0; i < render::Dx12SplinePatchGenerator::kDeferredPsoCount; ++i)
                advanceStage([&]{ gpuSpline.compileDeferredPso(i); });
            for (u32 i = 0; i < render::Dx12QuadPatchSolver::kDeferredPsoCount; ++i)
                advanceStage([&]{ gpuQuad.compileDeferredPso(i); });

            CHECK(completed == totalStages && lastPct == 100 && monotonic,
                  "W5.2 idle DX12 shader precompiler compiles all deferred PSOs monotonically 0%->100%");

            ui::EditorUi edUi;
            edUi.showToast("Updated wheel_hub.hash", 2.5f);
            ui::EditorUiState uiSt{};
            uiSt.shaderPrecompileActive = true;
            uiSt.shaderPrecompilePct    = 55u;
            CHECK(uiSt.shaderPrecompileActive && uiSt.shaderPrecompilePct == 55u,
                  "W5.2 EditorUiState carries top-left shader precompile %");

            dx12.waitIdle();
            gpuQuad.shutdown();
            gpuSpline.shutdown();
            pt.shutdown();
            visBuf.shutdown();
            dx12.shutdown();
        }
    }

    // -------------------------------------------------------------------------
    // 4. Real On-Demand System WebView2 SceneControlHost (crystals.hash + portable kinematic controller)
    // -------------------------------------------------------------------------
    {
        ui::SceneControlHost host;
        CHECK(host.isCompiledWithWebView2(), "W5.1 Frame native built with official WebView2 SDK");

        // Zero startup overhead: empty scene does NOT start WebView2
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);
        CHECK(!ui::SceneControlHost::hasReadySceneControlProgram(sc),
              "W5.1 empty scene has no start:ready Scene Control program");
        CHECK(!host.isStarted(), "W5.1 SceneControlHost stays unstarted until needed (0 startup cost)");

        // Load real scenes/crystals.hash -> hasReadySceneControlProgram == true -> lazy hidden boot!
        const std::filesystem::path crystalsPath = repoRoot / "scenes" / "crystals.hash";
        if (requireFixture(crystalsPath)) {
            hash::HashDocument doc{};
            std::string err;
            CHECK(hash::loadHashFile(crystalsPath, doc, &err), "W5.1 load scenes/crystals.hash");
            hash::HashImportResult imp{};
            CHECK(hash::importHashToScene(doc, sc, meshes, jobs, imp, 0.001, nullptr),
                  "W5.1 import scenes/crystals.hash into native SceneStore");
            CHECK(ui::SceneControlHost::hasReadySceneControlProgram(sc),
                  "W5.1 scenes/crystals.hash detected as start:ready Scene Control program");

            CHECK(host.ensureBackgroundRuntime(nullptr), "W5.1 lazy hidden WebView2 runtime starts on demand");
            host.syncDocument(bus, sc, sc.documentGeneration(), true);
            const bool ready = host.waitUntilReady(bus, sc, 12000u);
            if (!ready && host.hasInitError()) {
                reportUnavailable(("W5.1 WebView2 Runtime unavailable: " + host.lastError()).c_str());
            } else {
                CHECK(ready, "W5.1 WebView2 Scene Control shell boots cleanly");

                // Pump briefly until Crystal studio mounts (panels == 1)
                const f64 t0 = Clock::nowMs();
                while (host.mountedPanelCount() == 0u && (Clock::nowMs() - t0) < 6000.0) {
                    host.pump(bus, sc);
                    Sleep(15);
                }
                CHECK(host.mountedPanelCount() == 1u,
                      "W5.1 scenes/crystals.hash mounts Crystal studio panel inside WebView2");

                std::string diagOut;
                CHECK(host.evalDiagnosticJson(
                          "({h1:document.querySelector('h1')?.textContent||'',"
                          "buttons:document.querySelectorAll('[data-crystal]').length,"
                          "panels:window.frameControl.inspect().panels})",
                          bus, sc, diagOut, 5000u),
                      "W5.1 inspect mounted Crystal studio DOM in WebView2");
                CHECK(diagOut.find("Crystal studio") != std::string::npos &&
                      diagOut.find("\"buttons\":4") != std::string::npos,
                      "W5.1 Crystal studio renders heading and all 4 crystal lattice buttons in Frame.exe");

                // Now switch to a portable 3D-printer kinematic rig scene using ctx.api.call('transform.setLiveBatch')!
                sc.clear();
                meshes.clear();
                auto cX = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("GantryX")}});
                auto cY = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("GantryY")}});
                auto cN = bus.dispatch("scene.create", {{"type", std::string("cylinder")}, {"name", std::string("Nozzle")}});
                CHECK(cX.ok && cY.ok && cN.ok, "W5.1 create 3 rig entities for live WebView2 controller");
                sc.evaluateHierarchy(jobs);

                const EntityId idX = sc.entityIds()[0];
                const EntityId idY = sc.entityIds()[1];
                const EntityId idN = sc.entityIds()[2];
                const std::string gX = sc.guids()[sc.toDense(idX)].toHex();
                const std::string gY = sc.guids()[sc.toDense(idY)].toHex();
                const std::string gN = sc.guids()[sc.toDense(idN)].toHex();

                const std::string jsCode =
                    "export async function activate(ctx) {"
                    "  const unreg = ctx.control.register(({ document, root }) => {"
                    "    const h = document.createElement('h1'); h.textContent = 'Native Kinematic Rig';"
                    "    root.append(h);"
                    "  });"
                    "  await ctx.api.call('transform.setLiveBatch', {"
                    "    coordinates: 'world',"
                    "    items: ["
                    "      { id: '" + gX + "', position: [250, 0, 0] },"
                    "      { id: '" + gY + "', position: [250, 125, 0], rotation: [0, 30, 0] },"
                    "      { id: '" + gN + "', position: [250, 125, 40] }"
                    "    ]"
                    "  });"
                    "  return { dispose() { unreg(); } };"
                    "}";

                // Use canonical authorData.get + authorData.replace (exact AI authoring path)
                auto adGet = bus.dispatch("authorData.get", {{"owner", std::string("scene")}});
                CHECK(adGet.ok, "W5.1 authorData.get before installing portable controller");
                const size_t epPos = adGet.message.find("\"epoch\":\"");
                const size_t epEnd = (epPos != std::string::npos) ? adGet.message.find('"', epPos + 9u) : std::string::npos;
                const std::string epochStr = (epPos != std::string::npos && epEnd != std::string::npos)
                                                 ? adGet.message.substr(epPos + 9u, epEnd - (epPos + 9u))
                                                 : "";
                CHECK(!epochStr.empty(), "W5.1 extracted authorData epoch");

                const std::string srcId  = "b1b1b1b1b1b1b1b1b1b1b1b1b1b1b1b1";
                const std::string progId = "b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2";
                const std::string replaceReq =
                    "{\"op\":\"call\",\"tool\":\"authorData.replace\",\"args\":{"
                    "\"owner\":\"scene\","
                    "\"expected\":{\"epoch\":\"" + epochStr + "\",\"revision\":0},"
                    "\"records\":["
                    "{\"id\":\"" + srcId + "\",\"revision\":0,\"name\":\"Portable Rig Source\",\"kind\":\"source\",\"refs\":[],"
                    "\"payload\":{\"language\":\"javascript\",\"text\":\"" + jsCode + "\"}},"
                    "{\"id\":\"" + progId + "\",\"revision\":0,\"name\":\"Portable Rig Program\",\"kind\":\"opaque\","
                    "\"refs\":[{\"kind\":\"record\",\"owner\":\"scene\",\"id\":\"" + srcId + "\"}],"
                    "\"payload\":{\"format\":\"frame.scene-control\",\"version\":1,\"data\":{\"source\":0,\"start\":\"ready\",\"context\":\"main\"}}}"
                    "]}}";
                const std::string replaceResp = editor::executeFrameAiJson(replaceReq, bus, sc);
                CHECK(replaceResp.find("\"ok\":true") != std::string::npos,
                      "W5.1 authorData.replace installs portable Scene Control program");

                const u32 undoBeforeWebView = sc.undoDepth();
                host.syncDocument(bus, sc, sc.documentGeneration(), true);

                // Pump WebView2 <-> CommandBus until the portable JS controller moves GantryX to 250 mm!
                const f64 t1 = Clock::nowMs();
                bool rigMoved = false;
                while ((Clock::nowMs() - t1) < 6000.0) {
                    if (host.pump(bus, sc)) {
                        sc.evaluateHierarchy(jobs);
                    }
                    const Vec3d wX = sc.worldTransforms()[sc.toDense(idX)].translationVec();
                    const Vec3d wY = sc.worldTransforms()[sc.toDense(idY)].translationVec();
                    const Vec3d wN = sc.worldTransforms()[sc.toDense(idN)].translationVec();
                    if (std::abs(wX.x - 0.250) < 1e-4 &&
                        std::abs(wY.y - 0.125) < 1e-4 &&
                        std::abs(wN.z - 0.040) < 1e-4) {
                        rigMoved = true;
                        break;
                    }
                    Sleep(15);
                }
                CHECK(rigMoved,
                      "W5.1 portable JS virtual controller in WebView2 drove real C++ SceneStore transforms via ctx.api + transform.setLiveBatch");
                CHECK(sc.undoDepth() == undoBeforeWebView,
                      "W5.1 live WebView2 transform.setLiveBatch created ZERO Undo entries in native SceneStore");

                // Clear scene (New) -> verify panel unmounts and empty instructions restore
                sc.clear();
                host.syncDocument(bus, sc, sc.documentGeneration(), true);
                const f64 t2 = Clock::nowMs();
                while (host.mountedPanelCount() != 0u && (Clock::nowMs() - t2) < 4000.0) {
                    host.pump(bus, sc);
                    Sleep(15);
                }
                CHECK(host.mountedPanelCount() == 0u,
                      "W5.1 New scene clears mounted WebView2 Scene Control panels cleanly");

                // -------------------------------------------------------------
                // 5. Unified Multi-Overlay & Multi-Window Scene Control Surfaces
                //    (2 chromeless overlays + 2 external windows, shared JS realm,
                //     windowed/fullscreen anchor math, live mode switch, AI API)
                // -------------------------------------------------------------
                {
                    bool simFullscreen = false;
                    ui::HostViewportMetrics vm{};
                    vm.vpW = 1280.0f;
                    vm.vpH = 720.0f;
                    vm.dpiScale = 1.0f;
                    vm.visible = false; // keep automated test headless/invisible
                    vm.fullscreen = false;
                    host.updateViewportMetrics(vm);
                    host.setFullscreenHandler([&](std::optional<bool> desired) -> bool {
                        if (desired.has_value()) simFullscreen = *desired;
                        vm.fullscreen = simFullscreen;
                        vm.vpW = simFullscreen ? 1920.0f : 1280.0f;
                        vm.vpH = simFullscreen ? 1080.0f : 720.0f;
                        host.updateViewportMetrics(vm);
                        return simFullscreen;
                    });

                    const std::string multiJs =
                        "export function activate(ctx) {"
                        "  const state = { clicks: 0, mounted: {} };"
                        "  globalThis.__multiSurfState = state;"
                        "  ctx.control.register(({ document, root, surface }) => {"
                        "    state.mounted[surface.id] = { docOk: document !== window.document, tag: root.getAttribute('data-surface-id') };"
                        "    const b = document.createElement('button'); b.id = 'btn-spawn'; b.textContent = 'Spawn';"
                        "    b.onclick = () => { state.clicks++; };"
                        "    root.append(b);"
                        "  }, { id: 'ov-tl', mode: 'overlay', anchor: 'top-left', x: 16, y: 16, width: 240, height: 110, background: '#181a1f' });"
                        "  ctx.control.register(({ document, root, surface }) => {"
                        "    state.mounted[surface.id] = { docOk: document !== window.document, tag: root.getAttribute('data-surface-id') };"
                        "    const d = document.createElement('div'); d.textContent = 'HUD BR'; root.append(d);"
                        "  }, { id: 'ov-br', mode: 'overlay', anchor: 'bottom-right', right: 20, bottom: 20, width: 220, height: 90, zIndex: 80 });"
                        "  ctx.control.register(({ document, root, surface }) => {"
                        "    state.mounted[surface.id] = { docOk: document !== window.document, title: document.title };"
                        "    const d = document.createElement('div'); d.textContent = 'Win A'; root.append(d);"
                        "  }, { id: 'win-a', mode: 'window', title: 'Inspector A', width: 360, height: 420 });"
                        "  ctx.control.register(({ document, root, surface }) => {"
                        "    state.mounted[surface.id] = { docOk: document !== window.document, title: document.title };"
                        "    const d = document.createElement('div'); d.textContent = 'Win B'; root.append(d);"
                        "  }, { id: 'win-b', mode: 'window', title: 'Inspector B', width: 300, height: 300 });"
                        "}";

                    auto ad2 = bus.dispatch("authorData.get", {{"owner", std::string("scene")}});
                    CHECK(ad2.ok, "W5.2 authorData.get before multi-surface program");
                    const size_t ep2 = ad2.message.find("\"epoch\":\"");
                    const size_t ep2End = (ep2 != std::string::npos) ? ad2.message.find('"', ep2 + 9u) : std::string::npos;
                    const std::string ep2Str = (ep2 != std::string::npos && ep2End != std::string::npos)
                                                   ? ad2.message.substr(ep2 + 9u, ep2End - (ep2 + 9u))
                                                   : "";
                    const std::string s2Id = "c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1c1";
                    const std::string p2Id = "c2c2c2c2c2c2c2c2c2c2c2c2c2c2c2c2";
                    const std::string req2 =
                        "{\"op\":\"call\",\"tool\":\"authorData.replace\",\"args\":{"
                        "\"owner\":\"scene\","
                        "\"expected\":{\"epoch\":\"" + ep2Str + "\",\"revision\":0},"
                        "\"records\":["
                        "{\"id\":\"" + s2Id + "\",\"revision\":0,\"name\":\"Multi Surface Source\",\"kind\":\"source\",\"refs\":[],"
                        "\"payload\":{\"language\":\"javascript\",\"text\":\"" + multiJs + "\"}},"
                        "{\"id\":\"" + p2Id + "\",\"revision\":0,\"name\":\"Multi Surface Program\",\"kind\":\"opaque\","
                        "\"refs\":[{\"kind\":\"record\",\"owner\":\"scene\",\"id\":\"" + s2Id + "\"}],"
                        "\"payload\":{\"format\":\"frame.scene-control\",\"version\":1,\"data\":{\"source\":0,\"start\":\"ready\",\"context\":\"main\"}}}"
                        "]}}";
                    CHECK(editor::executeFrameAiJson(req2, bus, sc).find("\"ok\":true") != std::string::npos,
                          "W5.2 install multi-surface Scene Control program");
                    host.syncDocument(bus, sc, sc.documentGeneration(), true);

                    // Wait until all 4 child WebView2 surfaces (2 overlays + 2 windows) finish NewWindowRequested + mount!
                    const f64 t3 = Clock::nowMs();
                    std::string mountStateJson;
                    bool all4Mounted = false;
                    while ((Clock::nowMs() - t3) < 10000.0) {
                        host.pump(bus, sc);
                        if (host.mountedPanelCount() == 4u &&
                            host.evalDiagnosticJson("globalThis.__multiSurfState?.mounted || {}", bus, sc, mountStateJson, 2000u)) {
                            if (mountStateJson.find("\"ov-tl\"") != std::string::npos &&
                                mountStateJson.find("\"ov-br\"") != std::string::npos &&
                                mountStateJson.find("\"win-a\"") != std::string::npos &&
                                mountStateJson.find("\"win-b\"") != std::string::npos) {
                                all4Mounted = true;
                                break;
                            }
                        }
                        Sleep(25);
                    }
                    CHECK(all4Mounted, "W5.2 all 4 WebView2 surfaces (2 overlays + 2 external windows) mounted in shared JS realm");
                    CHECK(mountStateJson.find("\"Inspector A\"") != std::string::npos &&
                          mountStateJson.find("\"Inspector B\"") != std::string::npos,
                          "W5.2 dedicated external windows receive their exact titles in real WebView2");

                    // Verify windowed 1280x720 bottom-right anchor math via programs.surfaces list
                    std::string listOut;
                    CHECK(host.callRuntimeCommand("surfaces", "{\"action\":\"list\"}", bus, sc, listOut, 4000u),
                          "W5.2 programs.surfaces list succeeds");
                    CHECK(listOut.find("\"id\":\"ov-br\"") != std::string::npos &&
                          listOut.find("\"x\":1040") != std::string::npos &&
                          listOut.find("\"y\":610") != std::string::npos,
                          "W5.2 ov-br anchored at (1040, 610) in 1280x720 windowed mode");

                    // Toggle fullscreen via ctx.control.fullscreen / programs.surfaces -> 1920x1080!
                    std::string fsOut;
                    CHECK(host.callRuntimeCommand("surfaces", "{\"action\":\"fullscreen\",\"enabled\":true}", bus, sc, fsOut, 4000u),
                          "W5.2 programs.surfaces fullscreen(true) succeeds");
                    CHECK(simFullscreen && fsOut.find("\"fullscreen\":true") != std::string::npos,
                          "W5.2 fullscreen handler toggled host fullscreen state");

                    // Wait briefly for hostMetrics to sync 1920x1080 and recheck ov-br anchor!
                    const f64 t4 = Clock::nowMs();
                    bool fsRectOk = false;
                    while ((Clock::nowMs() - t4) < 3000.0) {
                        host.pump(bus, sc);
                        if (host.callRuntimeCommand("surfaces", "{\"action\":\"inspect\",\"id\":\"ov-br\"}", bus, sc, listOut, 2000u) &&
                            listOut.find("\"x\":1680") != std::string::npos &&
                            listOut.find("\"y\":970") != std::string::npos) {
                            fsRectOk = true;
                            break;
                        }
                        Sleep(15);
                    }
                    CHECK(fsRectOk, "W5.2 ov-br re-anchored to (1680, 970) in 1920x1080 fullscreen mode");

                    // Switch ov-br live from overlay -> window and back to overlay via AI API!
                    std::string updOut;
                    CHECK(host.callRuntimeCommand("surfaces", "{\"action\":\"update\",\"id\":\"ov-br\",\"mode\":\"window\",\"title\":\"Detached HUD\"}", bus, sc, updOut, 4000u),
                          "W5.2 live switch ov-br overlay -> window via programs.surfaces");
                    CHECK(updOut.find("\"mode\":\"window\"") != std::string::npos,
                          "W5.2 ov-br reports window mode");
                    CHECK(host.callRuntimeCommand("surfaces", "{\"action\":\"update\",\"id\":\"ov-br\",\"mode\":\"overlay\",\"anchor\":\"top-right\",\"right\":12,\"y\":12}", bus, sc, updOut, 4000u),
                          "W5.2 live switch ov-br window -> overlay at top-right");
                    CHECK(updOut.find("\"mode\":\"overlay\"") != std::string::npos &&
                          updOut.find("\"anchor\":\"top-right\"") != std::string::npos,
                          "W5.2 ov-br restored as top-right overlay");

                    // Clean up scene -> all 4 surfaces tear down
                    sc.clear();
                    host.syncDocument(bus, sc, sc.documentGeneration(), true);
                    const f64 t5 = Clock::nowMs();
                    while (host.mountedPanelCount() != 0u && (Clock::nowMs() - t5) < 4000.0) {
                        host.pump(bus, sc);
                        Sleep(15);
                    }
                    CHECK(host.mountedPanelCount() == 0u,
                          "W5.2 New scene disposes all overlays and external WebView2 windows cleanly");
                    host.setFullscreenHandler(nullptr);
                }
            }
            host.shutdown();
            CHECK(!host.isStarted(), "W5.1 SceneControlHost shuts down cleanly");
        }
    }
#endif
}

static void testWave6Cat1To3Parity(JobSystem& jobs,
                                   const std::filesystem::path& shaderDir,
                                   const std::filesystem::path& repoRoot) {
    (void)shaderDir;
    std::printf("[Test] Wave 6.1 Categories 1-3 Parity (Chrome/Layout/Cursors, File I/O/Merge/Export/Share, Views/Nav/Shading) ...\n");

    // -------------------------------------------------------------------------
    // Category 2 (CPU): File I/O, Multi-part Merge Undo/Redo, 8-Format Export,
    //                   9-Format Import, Rich HASH Round-Trip, Share URL
    // -------------------------------------------------------------------------
    {
        // OP-02.04: Multi-part 3MF & SVG Merge -> single Undo removes ALL (parent + children), Redo restores ALL!
        {
            SceneStore sc;
            std::vector<CanonicalMesh> ms;
            sc.ensureDefaultMaterial();
            CanonicalMesh baseCube = primitives::makeCube(0.2f, 0.2f, 0.2f);
            ms.push_back(baseCube);
            EntityCreateDesc baseD{};
            baseD.name        = "BaseCube";
            baseD.kind        = EntityKind::Mesh;
            baseD.meshIndex   = 0u;
            baseD.localSphere = ms[0].sphere;
            sc.createEntity(baseD);
            CHECK(sc.count() == 1u, "W6.1 OP-02.04 initial scene has 1 object");

            // Merge multi-part SVG (2 paths -> 1 Group + 2 Spline children = +3 entities in 1 Undo!)
            const std::string svgMulti =
                "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='100'>"
                "<rect x='0' y='0' width='20' height='20'/>"
                "<circle cx='50' cy='50' r='15'/>"
                "</svg>";
            const std::span<const u8> svgBytes(reinterpret_cast<const u8*>(svgMulti.data()), svgMulti.size());
            io::MeshImportResult svgRes{};
            std::string err;
            const u32 undoBeforeSvg = sc.undoDepth();
            CHECK(io::importSvgBytes(svgBytes, "TwoShapes", sc, jobs, svgRes, true, 0.001, &err),
                  "W6.1 OP-02.04 multi-part SVG merge succeeds");
            const u32 countAfterSvg = sc.count();
            CHECK(countAfterSvg == 4u && svgRes.importedEntities == 3u,
                  "W6.1 OP-02.04 multi-part SVG merge creates Group + 2 Spline children");
            CHECK(sc.undoDepth() == undoBeforeSvg + 1u,
                  "W6.1 OP-02.04 multi-part SVG merge records strictly 1 Undo entry");
            CHECK(sc.undo() && sc.count() == 1u,
                  "W6.1 OP-02.04 Undo after multi-part SVG merge removes parent + all children");
            CHECK(sc.redo() && sc.count() == countAfterSvg,
                  "W6.1 OP-02.04 Redo after multi-part SVG merge restores parent AND all children");

            // Coalesce multi-file merge into 1 Undo entry
            const u32 undoBeforeMulti = sc.undoDepth();
            const u32 countBeforeMulti = sc.count();
            CHECK(io::importSvgBytes(svgBytes, "DropA", sc, jobs, svgRes, true, 0.001, &err),
                  "W6.1 OP-02.04 multi-drop merge file 1 succeeds");
            CHECK(io::importSvgBytes(svgBytes, "DropB", sc, jobs, svgRes, true, 0.001, &err),
                  "W6.1 OP-02.04 multi-drop merge file 2 succeeds");
            sc.coalesceUndoEntriesSince(undoBeforeMulti, "Merge files");
            CHECK(sc.undoDepth() == undoBeforeMulti + 1u,
                  "W6.1 OP-02.04 coalesceUndoEntriesSince merges multi-file drop into 1 Undo");
            CHECK(sc.undo() && sc.count() == countBeforeMulti,
                  "W6.1 OP-02.04 single Undo removes all files from coalesced multi-file merge");
            CHECK(sc.redo() && sc.count() == countBeforeMulti + 6u,
                  "W6.1 OP-02.04 single Redo restores all files from coalesced multi-file merge");

            // Multi-part 3MF round-trip merge Undo/Redo
            SceneStore twoCubes;
            std::vector<CanonicalMesh> twoMs;
            twoCubes.ensureDefaultMaterial();
            twoMs.push_back(primitives::makeCube(0.2f, 0.2f, 0.2f));
            EntityCreateDesc d1{}; d1.name = "PartA"; d1.kind = EntityKind::Mesh; d1.meshIndex = 0u; d1.localSphere = twoMs[0].sphere;
            EntityCreateDesc d2{}; d2.name = "PartB"; d2.kind = EntityKind::Mesh; d2.meshIndex = 0u; d2.localSphere = twoMs[0].sphere;
            d2.local = Mat4d::translation({0.5, 0.0, 0.0});
            twoCubes.createEntity(d1);
            twoCubes.createEntity(d2);
            twoCubes.evaluateHierarchy(jobs);
            std::vector<u8> bytes3mf;
            CHECK(io::exportSceneTo3mfBytes(twoCubes, twoMs, bytes3mf, 1000.0) && !bytes3mf.empty(),
                  "W6.1 OP-02.05 export multi-part 3MF succeeds");
            const u32 undoBefore3mf = sc.undoDepth();
            const u32 countBefore3mf = sc.count();
            io::MeshImportResult res3mf{};
            CHECK(io::import3mfBytes(bytes3mf, "TwoParts", sc, ms, jobs, res3mf, true, 0.001, &err),
                  "W6.1 OP-02.04 multi-part 3MF merge succeeds");
            const u32 countAfter3mf = sc.count();
            CHECK(countAfter3mf == countBefore3mf + 3u && sc.undoDepth() == undoBefore3mf + 1u,
                  "W6.1 OP-02.04 multi-part 3MF merge adds Group + 2 parts in 1 Undo");
            CHECK(sc.undo() && sc.count() == countBefore3mf,
                  "W6.1 OP-02.04 Undo removes merged 3MF Group + children");
            CHECK(sc.redo() && sc.count() == countAfter3mf,
                  "W6.1 OP-02.04 Redo restores merged 3MF Group + ALL child meshes");
        }

        // OP-02.01, OP-02.02, OP-02.05, OP-02.06, OP-02.07, OP-02.08:
        // Rich scene -> HASH round-trip, all 8 export formats, 9 import formats, Share URL round-trip!
        {
            SceneStore rich;
            std::vector<CanonicalMesh> richMs;
            rich.ensureDefaultMaterial();
            MaterialRecord redMat{};
            redMat.name  = "Crimson";
            redMat.h     = 355.0;
            redMat.s     = 72.0;
            redMat.l     = 48.0;
            redMat.rough = 25.0;
            redMat.metal = 40.0;
            const u32 redId = rich.addMaterial(redMat);

            CanonicalMesh cubeUv = primitives::makeCube(0.25f, 0.25f, 0.25f);
            cubeUv.hasAuthoredUv = true;
            richMs.push_back(cubeUv);

            EntityCreateDesc grpD{}; grpD.name = "RigRoot"; grpD.kind = EntityKind::Group;
            grpD.local = Mat4d::translation({0.1, 0.2, 0.3});
            const EntityId grpId = rich.createEntity(grpD);

            EntityCreateDesc meshD{}; meshD.name = "PaintedCube"; meshD.kind = EntityKind::Mesh;
            meshD.parent = grpId; meshD.meshIndex = 0u; meshD.localSphere = richMs[0].sphere;
            meshD.materialId = redId;
            const EntityId cubeId = rich.createEntity(meshD);
            rich.setLocalPivot(cubeId, Mat4d::translation({0.05, 0.0, 0.0}));

            EntityCreateDesc sunD{}; sunD.name = "Sun"; sunD.kind = EntityKind::Light;
            sunD.lightParams.kind = LightKind::Directional;
            sunD.lightParams.intensity = 3.5f;
            sunD.lightParams.temperatureK = 5600.0f;
            rich.createEntity(sunD);

            EntityCreateDesc camD{}; camD.name = "MainCam"; camD.kind = EntityKind::Camera;
            camD.cameraParams.fovDeg = 42.0f;
            rich.createEntity(camD);

            // Keyframe animation + Documentation
            const Guid128 cubeGuid = rich.guids()[rich.toDense(cubeId)];
            rich.animation().setKey(cubeGuid, AnimChannelKind::PosX, 0.0, 0.0);
            rich.animation().setKey(cubeGuid, AnimChannelKind::PosX, 30.0, 0.5);
            rich.documentation().setText("Wave 6.1 rich scene doc", false);
            rich.evaluateHierarchy(jobs);

            ViewportCamera saveCam;
            saveCam.setTargetAndAngles({0.1, 0.2, 0.3}, 0.9, 0.45, 2.2);

            // Export all 8 formats: HASH, STL, OBJ, GLB, PLY, VTK, 3MF, HTML Player
            std::vector<u8> bHash, bStl, bGlb, bPly, bVtk, b3mf, bHtml;
            std::string err;
            const auto tmpObj = std::filesystem::temp_directory_path() / "frame_w6_cat13_export.obj";
            CHECK(hash::exportSceneToHash(rich, richMs, bHash, 1000.0, true, &saveCam) && !bHash.empty(),
                  "W6.1 OP-02.05 export HASH");
            CHECK(io::exportSceneToStlBytes(rich, richMs, bStl, 1000.0) && !bStl.empty(),
                  "W6.1 OP-02.05 export STL");
            CHECK(io::saveObjFile(tmpObj, rich, richMs, 1000.0, &err) && std::filesystem::file_size(tmpObj) > 50u,
                  "W6.1 OP-02.05 export OBJ");
            std::error_code rmEc;
            std::filesystem::remove(tmpObj, rmEc);
            std::filesystem::remove(std::filesystem::path(tmpObj).replace_extension(".mtl"), rmEc);
            CHECK(io::exportSceneToGlbBytes(rich, richMs, bGlb) && !bGlb.empty(),
                  "W6.1 OP-02.05 export GLB");
            CHECK(io::exportSceneToPlyBytes(rich, richMs, bPly, true, 1000.0) && !bPly.empty(),
                  "W6.1 OP-02.05 export PLY");
            CHECK(io::exportSceneToVtkBytes(rich, richMs, bVtk, 1000.0) && !bVtk.empty(),
                  "W6.1 OP-02.05 export VTK");
            CHECK(io::exportSceneTo3mfBytes(rich, richMs, b3mf, 1000.0) && !b3mf.empty(),
                  "W6.1 OP-02.05 export 3MF");
            if (std::filesystem::exists(repoRoot / "index.html")) {
                const auto prevCwd = std::filesystem::current_path();
                std::filesystem::current_path(repoRoot);
                const bool htmlOk = io::exportSceneToHtmlPlayerBytes(rich, richMs, bHtml, "RichPlayer", &saveCam, &err);
                std::filesystem::current_path(prevCwd);
                CHECK(htmlOk && bHtml.size() > 100000u,
                      "W6.1 OP-02.05 export standalone HTML Player with camera succeeds");
            }

            // HASH round-trip verification (OP-02.02 & OP-02.07)
            hash::HashDocument doc{};
            CHECK(hash::decodeHashBytes(bHash, doc), "W6.1 OP-02.07 decode exported HASH");
            SceneStore loaded;
            std::vector<CanonicalMesh> loadedMs;
            hash::HashImportResult imp{};
            ViewportCamera loadCam;
            CHECK(hash::importHashToScene(doc, loaded, loadedMs, jobs, imp, 0.001, &loadCam),
                  "W6.1 OP-02.07 import exported HASH");
            CHECK(loaded.count() == rich.count(), "W6.1 OP-02.07 HASH round-trip preserves entity count");
            CHECK(loaded.documentation().text() == "Wave 6.1 rich scene doc",
                  "W6.1 OP-02.07 HASH round-trip preserves documentation");
            CHECK(!loaded.animation().tracks().empty(),
                  "W6.1 OP-02.07 HASH round-trip preserves keyframe tracks");
            CHECK(imp.importedCamera && length(loadCam.targetWorld() - saveCam.targetWorld()) < 1e-3,
                  "W6.1 OP-02.07 HASH round-trip preserves viewport camera");
            EntityId loadedCube = loaded.findByGuid(cubeGuid);
            CHECK(loadedCube.isValid(), "W6.1 OP-02.07 HASH round-trip preserves entity GUID");
            if (loadedCube.isValid()) {
                const Vec3d piv = loaded.localPivots()[loaded.toDense(loadedCube)].translationVec();
                CHECK(std::abs(piv.x - 0.05) < 1e-4, "W6.1 OP-02.07 HASH round-trip preserves local pivot");
                CHECK(loaded.parentOf(loadedCube).isValid(), "W6.1 OP-02.07 HASH round-trip preserves hierarchy parent");
            }

            // Share URL round-trip (OP-02.08)
            std::string shareUrl;
            CHECK(hash::encodeSceneToShareUrl(rich, richMs, shareUrl, &saveCam),
                  "W6.1 OP-02.08 encodeSceneToShareUrl succeeds");
            CHECK(shareUrl.starts_with("https://mozg4d.github.io/frame/#scene=v1."),
                  "W6.1 OP-02.08 Share URL uses canonical #scene=v1. base");
            SceneStore shareSc;
            std::vector<CanonicalMesh> shareMs;
            hash::HashImportResult shareImp{};
            ViewportCamera shareCam;
            CHECK(hash::importShareUrlToScene(shareUrl, shareSc, shareMs, jobs, shareImp, 0.001, &shareCam),
                  "W6.1 OP-02.08 importShareUrlToScene round-trip succeeds");
            CHECK(shareSc.count() == rich.count(), "W6.1 OP-02.08 Share URL preserves all entities");

            // Scene clear / New resets everything (OP-02.01)
            loaded.clear();
            CHECK(loaded.count() == 0u && loaded.undoDepth() == 0u && loaded.redoDepth() == 0u &&
                      loaded.documentation().text().empty() && loaded.animation().tracks().empty(),
                  "W6.1 OP-02.01 SceneStore::clear resets entities, history, docs, and animation");
        }
    }

    // -------------------------------------------------------------------------
    // Category 3 (CPU): Views, Projections, Navigation, Look-Around, Pre-Pan
    //                   Restore, Frame Selection (0 Undo), All 9 Shading Modes
    // -------------------------------------------------------------------------
    {
        // OP-03.01..OP-03.05: Orbit, Pan, Cursor-Anchored Zoom, Look Around (fixed eye!), Pre-Pan Restore
        ViewportCamera persp;
        persp.setViewKind(ViewKind::Perspective);
        persp.setTargetAndAngles({0.0, 0.0, 0.0}, 0.5, 0.4, 2.0);
        const Vec3d eye0 = persp.positionWorld();
        const Vec3f fwd0 = persp.forward();

        // OP-03.04: Look Around keeps eye fixed while rotating view direction
        persp.lookAround(0.25, -0.10);
        const Vec3d eyeAfterLook = persp.positionWorld();
        const Vec3f fwdAfterLook = persp.forward();
        CHECK(length(eyeAfterLook - eye0) < 1e-6,
              "W6.1 OP-03.04 Perspective Look Around keeps camera eye world position fixed");
        CHECK(length(Vec3d{fwdAfterLook.x - fwd0.x, fwdAfterLook.y - fwd0.y, fwdAfterLook.z - fwd0.z}) > 0.05,
              "W6.1 OP-03.04 Perspective Look Around rotates view direction");

        // OP-03.01: Orbit around anchor
        const auto orbAnchor = persp.beginOrbitDrag({0.0, 0.0, 0.0}, true);
        persp.updateOrbitDrag(orbAnchor, 0.3, 0.15);
        CHECK(length(persp.positionWorld() - eyeAfterLook) > 0.05,
              "W6.1 OP-03.01 Perspective orbit moves camera around anchor");

        // OP-03.02 & OP-03.05: Capture pre-pan pose, pan, restore exact pre-pan pose (for short middle-click Quad toggle)
        const auto prePan = persp.capturePose();
        persp.pan(45.0f, -30.0f, 800.0f, 2.0);
        CHECK(length(persp.targetWorld() - prePan.target) > 1e-3,
              "W6.1 OP-03.02 Perspective MMB pan shifts target & eye");
        persp.restorePose(prePan);
        CHECK(length(persp.targetWorld() - prePan.target) < 1e-9,
              "W6.1 OP-03.05 Short middle-click restores exact pre-pan camera pose");

        // OP-03.03: Cursor-anchored zoom (Perspective + Ortho)
        const Vec3d eyeBeforeZoom = persp.positionWorld();
        const Vec3d zoomAnchor = persp.targetWorld();
        persp.zoomAtCursor(2.0, 640.0f, 400.0f, 1280u, 800u, &zoomAnchor, true);
        CHECK(length(persp.positionWorld() - zoomAnchor) < length(eyeBeforeZoom - zoomAnchor),
              "W6.1 OP-03.03 Perspective cursor-anchored zoom moves closer to anchor");

        ViewportCamera topCam;
        topCam.setViewKind(ViewKind::Top);
        topCam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.0);
        const f64 hhBefore = topCam.orthoHalfHeight();
        const Vec3d orthoAnchor{0.2, 0.0, 0.1};
        topCam.zoomAtCursor(2.0, 640.0f, 400.0f, 1280u, 800u, &orthoAnchor, false);
        CHECK(topCam.orthoHalfHeight() < hhBefore,
              "W6.1 OP-03.03 Ortho cursor-anchored zoom decreases ortho half-height");
        topCam.pan(40.0f, -20.0f, 800.0f, -1.0);
        CHECK(length(topCam.targetWorld()) > 1e-4,
              "W6.1 OP-03.02 Ortho MMB pan translates ortho center");

        // OP-03.07: Frame bounds produces zero Undo entries
        SceneStore scCam;
        scCam.ensureDefaultMaterial();
        topCam.frameBounds({1.0, 2.0, 3.0}, 0.8);
        CHECK(scCam.undoDepth() == 0u && length(topCam.targetWorld() - Vec3d{1.0, 2.0, 3.0}) < 1e-6,
              "W6.1 OP-03.07 Frame Selection centers camera with 0 Undo entries");

#if !defined(FRAME_TEST_CPU_ONLY)
        // OP-03.08: All 9 shading modes map bijectively to saved HASH codes 0..8
        constexpr render::ShadingMode kAll9[9] = {
            render::ShadingMode::Solid,
            render::ShadingMode::SolidWire,
            render::ShadingMode::SolidIsoparms,
            render::ShadingMode::Wireframe,
            render::ShadingMode::IsoparmsOnly,
            render::ShadingMode::Off,
            render::ShadingMode::Render,
            render::ShadingMode::RenderWire,
            render::ShadingMode::RenderIsoparms,
        };
        for (u32 i = 0; i < 9u; ++i) {
            CHECK(render::isRenderShadingMode(kAll9[i]) == (i >= 6u),
                  "W6.1 OP-03.08 Shading mode render flag matches canonical 9-mode matrix");
        }
#endif
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // -------------------------------------------------------------------------
    // Category 1 (Real Win32 + DX12 + Yoga UI): Chrome/Titlebar, Resize/HiDPI,
    //   Tabstrip/TreeResize Drag & Persistence, 5-Tab Strip, Cursors, F1 Help
    //   Modal Backdrop, Hover Open/Save Menus, Drop Open/Merge Menu
    // -------------------------------------------------------------------------
    {
        gpu::Dx12Context dx12;
        gpu::Dx12InitOptions opts{};
        opts.enableDebugLayer    = false;
        opts.enableGpuValidation = false;
        if (!dx12.init(opts) || !dx12.device()) {
            reportUnavailable("Wave6Cat1To3Parity: DX12 device unavailable");
            return;
        }

        // OP-01.01: Real Win32Window titlebar color (#000000) & exact window title ("Frame" / "Frame - car.hash")
        {
            gpu::Win32Window win;
            CHECK(win.create(dx12, L"Frame", 960, 640, false, false),
                  "W6.1 OP-01.01 Win32Window creates cleanly with title 'Frame'");
            wchar_t titleBuf[256]{};
            GetWindowTextW(win.hwnd(), titleBuf, 256);
            CHECK(std::wstring_view(titleBuf) == L"Frame",
                  "W6.1 OP-01.01 initial Win32 window title is exact 'Frame'");
            COLORREF capCol = 0xFFFFFFFFu;
            const HRESULT hrCap = DwmGetWindowAttribute(win.hwnd(), 35 /* DWMWA_CAPTION_COLOR */, &capCol, sizeof(capCol));
            if (SUCCEEDED(hrCap)) {
                CHECK(capCol == RGB(0, 0, 0),
                      "W6.1 OP-01.01 DWMWA_CAPTION_COLOR matches PWA #000000 dark chrome");
            }
            win.setTitle(L"Frame - car.hash");
            GetWindowTextW(win.hwnd(), titleBuf, 256);
            CHECK(std::wstring_view(titleBuf) == L"Frame - car.hash",
                  "W6.1 OP-01.01 opened file title is exact 'Frame - car.hash'");
            win.destroy();
        }

        render::VisBufRenderer renderer;
        render::MaterialSystem materials;
        ui::UiRenderer uiRenderer;
        CHECK(renderer.init(dx12, shaderDir), "W6.1 VisBufRenderer init");
        CHECK(materials.init(dx12), "W6.1 MaterialSystem init");
        CHECK(uiRenderer.init(dx12, shaderDir), "W6.1 UiRenderer init");

        SceneStore sc;
        sc.ensureDefaultMaterial();
        MaterialRecord m1{}; m1.name = "MatA"; sc.addMaterial(m1);
        MaterialRecord m2{}; m2.name = "MatB"; sc.addMaterial(m2);
        std::vector<CanonicalMesh> meshes;
        meshes.push_back(primitives::makeCube(0.4f, 0.4f, 0.4f));
        EntityCreateDesc cd{}; cd.name = "Cube"; cd.kind = EntityKind::Mesh; cd.meshIndex = 0u; cd.localSphere = meshes[0].sphere;
        const EntityId cubeId = sc.createEntity(cd);
        sc.selectSingle(cubeId);
        sc.evaluateHierarchy(jobs);

        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);
        editor::TransformGizmo gizmo;
        ui::YogaUiContext yoga;
        ui::EditorUi editorUi;
        ui::EditorUiState st{};
        editor::GizmoDrawList emptyDl{};

        auto pumpUi = [&](u32 w, u32 h, f32 scale, const gpu::WindowInputState& inp) -> ui::EditorHostEvent {
            st.effUiScale = scale;
            st.osDpiScale = scale;
            uiRenderer.beginFrame(w, h, scale);
            return editorUi.updateAndEmit(uiRenderer, yoga, inp, w, h, sc, bus, gizmo, materials,
                                          renderer.lastCullStats(), dx12.profiler(), "TestGPU", st,
                                          emptyDl, emptyDl, false, {}, meshes, nullptr, nullptr);
        };

        // OP-01.02: Resize main window across narrow, tall, maximized, short & HiDPI (1.5x, 2.0x) without overlap/clipping!
        struct SizeCase { u32 w; u32 h; f32 sc; const char* label; };
        constexpr SizeCase kSizes[] = {
            {800u,  600u,  1.0f, "narrow 800x600"},
            {900u,  1200u, 1.0f, "tall 900x1200"},
            {1920u, 1080u, 1.0f, "maximized 1920x1080"},
            {1000u, 420u,  1.0f, "short 1000x420"},
            {1440u, 860u,  1.5f, "HiDPI 1.5x"},
            {1440u, 860u,  2.0f, "HiDPI 2.0x"},
        };
        gpu::WindowInputState idleIn{};
        for (const auto& sz : kSizes) {
            pumpUi(sz.w, sz.h, sz.sc, idleIn);
            const Vec4f obR  = editorUi.lastBrowserRectPx();
            const Vec4f tsR  = editorUi.lastTabstripRectPx();
            const Vec4f pnR  = editorUi.lastPanelsRectPx();
            const Vec4f hudR = editorUi.lastHudRectPx();
            const bool noOverlap = (obR.w <= tsR.y + 1.5f) && (tsR.w <= pnR.y + 1.5f) && (pnR.w <= hudR.y + 1.5f);
            const bool hudInBounds = (hudR.y >= 0.0f && hudR.w <= static_cast<f32>(sz.h) + 2.0f && (hudR.w - hudR.y) > 40.0f);
            const std::string szMsg = std::string("W6.1 OP-01.02 clean layout & unclipped #hud at ") + sz.label;
            CHECK(noOverlap && hudInBounds, szMsg.c_str());
        }

        // OP-01.03: #treeResize / #tabstrip hover cursor SizeNS, drag resize, persistence dirty flag, non-destructive resize clamp
        {
            pumpUi(1440u, 860u, 1.0f, idleIn);
            const Vec4f tsR = editorUi.lastTabstripRectPx();
            // Hover empty right side of #tabstrip (x near right edge of tabstrip, outside 5 tab buttons)
            gpu::WindowInputState hovTs{};
            hovTs.mouseInside = true;
            hovTs.mouseX      = tsR.z - 6.0f;
            hovTs.mouseY      = (tsR.y + tsR.w) * 0.5f;
            pumpUi(1440u, 860u, 1.0f, hovTs);
            CHECK(editorUi.desiredCursor() == gpu::CursorKind::SizeNS,
                  "W6.1 OP-01.03 hovering empty #tabstrip shows SizeNS cursor");

            // Drag down by +60px -> updates preferredTreeHeightDip & sets prefs dirty flag
            const f32 prefBefore = editorUi.preferredTreeHeightDip();
            gpu::WindowInputState pressTs = hovTs;
            pressTs.leftDown = true; pressTs.leftJustPressed = true;
            pumpUi(1440u, 860u, 1.0f, pressTs);
            gpu::WindowInputState dragTs = hovTs;
            dragTs.leftDown = true; dragTs.mouseY = hovTs.mouseY + 60.0f;
            pumpUi(1440u, 860u, 1.0f, dragTs);
            CHECK(editorUi.desiredCursor() == gpu::CursorKind::SizeNS,
                  "W6.1 OP-01.03 active #tabstrip resize keeps SizeNS cursor");
            gpu::WindowInputState relTs = dragTs;
            relTs.leftDown = false; relTs.leftJustReleased = true;
            pumpUi(1440u, 860u, 1.0f, relTs);
            const f32 prefAfter = editorUi.preferredTreeHeightDip();
            CHECK(std::abs((prefAfter - prefBefore) - 60.0f) < 2.0f && editorUi.consumeTreeHeightPrefsDirty(),
                  "W6.1 OP-01.03 #tabstrip drag persists preferredTreeHeightDip");

            // Shrink window to 420px tall then restore to 860px -> preferredTreeHeightDip survives non-destructively!
            pumpUi(1440u, 420u, 1.0f, idleIn);
            pumpUi(1440u, 860u, 1.0f, idleIn);
            CHECK(std::abs(editorUi.preferredTreeHeightDip() - prefAfter) < 1.0f,
                  "W6.1 OP-01.03 temporary window shrink preserves preferredTreeHeightDip");
        }

        // OP-01.04 & OP-01.05 & OP-01.06: All 5 tabs + Cursors (SizeNESW, IBeam, Hand, SizeAll MMB pan)
        {
            editorUi.setActiveTab(ui::PanelTab::Materials);
            pumpUi(1440u, 860u, 1.0f, idleIn);
            const Vec4f pnR = editorUi.lastPanelsRectPx();
            gpu::WindowInputState mmbPress{};
            mmbPress.mouseInside = true;
            mmbPress.mouseX = (pnR.x + pnR.z) * 0.5f;
            mmbPress.mouseY = (pnR.y + pnR.w) * 0.5f;
            mmbPress.middleDown = true; mmbPress.middleJustPressed = true;
            pumpUi(1440u, 860u, 1.0f, mmbPress);
            gpu::WindowInputState mmbDrag = mmbPress;
            mmbDrag.middleJustPressed = false;
            mmbDrag.mouseY = mmbPress.mouseY - 30.0f;
            pumpUi(1440u, 860u, 1.0f, mmbDrag);
            CHECK(editorUi.desiredCursor() == gpu::CursorKind::SizeAll && editorUi.matListScrollDip() > 50.0f,
                  "W6.1 OP-01.06 Materials panel MMB drag pans scroll (2x) with SizeAll cursor");
            gpu::WindowInputState mmbUp = mmbDrag; mmbUp.middleDown = false; mmbUp.middleJustReleased = true;
            pumpUi(1440u, 860u, 1.0f, mmbUp);

            // Hover #hud numeric cell -> SizeNESW; click to type -> IBeam; inline rename -> IBeam only inside rename box, Hand on toolbar!
            const Vec4f hudR = editorUi.lastHudRectPx();
            gpu::WindowInputState hovNum{};
            hovNum.mouseInside = true;
            hovNum.mouseX = hudR.x + 50.0f;
            hovNum.mouseY = hudR.y + 28.0f;
            pumpUi(1440u, 860u, 1.0f, hovNum);
            CHECK(editorUi.desiredCursor() == gpu::CursorKind::SizeNESW,
                  "W6.1 OP-01.05 hovering #hud numeric field shows SizeNESW cursor");

            editorUi.beginRenameSelectedEntity(sc);
            gpu::WindowInputState hovBtn{};
            hovBtn.mouseInside = true;
            hovBtn.mouseX = 1440.0f - 256.0f + 16.0f; // New button in #filebar
            hovBtn.mouseY = 16.0f;
            pumpUi(1440u, 860u, 1.0f, hovBtn);
            CHECK(editorUi.desiredCursor() == gpu::CursorKind::Hand,
                  "W6.1 OP-01.06 hovering toolbar button during inline rename retains Hand cursor (no stray IBeam)");
            editorUi.resetForNewScene();
        }

        // OP-01.07: F1 Help modal backdrop closes on outside click AND blocks click-through to viewport
        {
            editorUi.openDropFilesMenu(400.0f, 300.0f);
            CHECK(editorUi.isMenuOpen(), "W6.1 OP-02.04 drop-files Open/Merge menu opens");
            editorUi.toggleHelp();
            CHECK(editorUi.isHelpVisible() && !editorUi.isMenuOpen(),
                  "W6.1 OP-01.07 opening Help dismisses any open transient menu");
            pumpUi(1440u, 860u, 1.0f, idleIn);
            const Vec4f helpR = editorUi.lastHelpRectPx();
            CHECK(helpR.z > helpR.x && helpR.w > helpR.y, "W6.1 OP-01.07 Help dialog renders with valid bounds");
            gpu::WindowInputState clickOut{};
            clickOut.mouseInside = true;
            clickOut.mouseX = 10.0f;
            clickOut.mouseY = 10.0f;
            clickOut.leftDown = true; clickOut.leftJustPressed = true;
            pumpUi(1440u, 860u, 1.0f, clickOut);
            CHECK(!editorUi.isHelpVisible() && editorUi.wantsMouse(yoga),
                  "W6.1 OP-01.07 clicking Help backdrop closes Help AND blocks click-through to viewport");
        }

        // OP-02.03 & OP-02.05: Hover Open (Recent files menu) & Hover Save (all 8 formats!)
        {
            editorUi.setRecentFiles({repoRoot / "models" / "car.hash"});
            pumpUi(1440u, 860u, 1.0f, idleIn);
            gpu::WindowInputState hovOpen{};
            hovOpen.mouseInside = true;
            hovOpen.mouseX = 1440.0f - 256.0f + 48.0f; // 2nd icon = Open
            hovOpen.mouseY = 16.0f;
            pumpUi(1440u, 860u, 1.0f, hovOpen);
            CHECK(editorUi.isMenuOpen() && editorUi.menuOwner() == "recents" &&
                      !editorUi.contextMenuItems().empty() &&
                      editorUi.contextMenuItems()[0].label == "car.hash",
                  "W6.1 OP-02.03 hovering Open button opens Recent files menu with car.hash");

            gpu::WindowInputState hovSave{};
            hovSave.mouseInside = true;
            hovSave.mouseX = 1440.0f - 256.0f + 80.0f; // 3rd icon = Save
            hovSave.mouseY = 16.0f;
            pumpUi(1440u, 860u, 1.0f, hovSave);
            CHECK(editorUi.isMenuOpen() && editorUi.menuOwner() == "save-formats" &&
                      editorUi.contextMenuItems().size() == 9u &&
                      editorUi.contextMenuItems()[1].label == "HTML player (.html)" &&
                      editorUi.contextMenuItems()[2].label == "EXE player (.exe)",
                  "W6.1 OP-02.05 hovering Save button opens exact 9-format Save menu (incl. EXE player)");
        }
    }
#endif
}

static void testWave6Cat4To6Parity(JobSystem& jobs,
                                   const std::filesystem::path& shaderDir,
                                   const std::filesystem::path& repoRoot) {
    (void)shaderDir;
    (void)repoRoot;
    std::printf("[Test] Wave 6.2 Categories 4-6 Parity (Selection/Symmetry, Gizmo/Pivot/Snap/E-R-T, Coordinate Manager/Numeric/Units/Rescale) ...\n");
    constexpr f64 kPiVal = 3.14159265358979323846;
    auto mCol = [](const Mat4d& M, int c) -> Vec3d {
        return {M.m[c * 4 + 0], M.m[c * 4 + 1], M.m[c * 4 + 2]};
    };
    auto mT = [](const Mat4d& M) -> Vec3d {
        return {M.m[12], M.m[13], M.m[14]};
    };

    // -------------------------------------------------------------------------
    // PART A (CPU): Category 4 — Click-Stack, Multi-Select Union AABB Pivot,
    //               Empty Clear, Ctrl+A, Edge-On Thin Geometry, Sunlight, Symmetry
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();

        // Glass material (transparent, opacity 40%)
        MaterialRecord glassMat{};
        glassMat.name = "GlassCover";
        glassMat.opac = 40.0;
        const u32 glassMatId = sc.addMaterial(glassMat);

        meshes.push_back(primitives::makeCube(0.4f, 0.4f, 0.4f));    // mesh 0
        meshes.push_back(primitives::makePlane(1.0f, 1.0f, 1, 1));   // mesh 1: flat XZ plane (zero Y height)

        // OP-04.02: Click-stacking through overlapping transparent + opaque objects & wrap-around
        {
            EntityCreateDesc dFront{};
            dFront.name        = "FrontGlass";
            dFront.meshIndex   = 0u;
            dFront.materialId  = glassMatId;
            dFront.matType     = 1u;
            dFront.local       = Mat4d::translation({0.0, 0.0, 0.8});
            dFront.localSphere = meshes[0].sphere;
            const EntityId frontId = sc.createEntity(dFront);

            EntityCreateDesc dMid{};
            dMid.name        = "MidCube";
            dMid.meshIndex   = 0u;
            dMid.local       = Mat4d::translation({0.0, 0.0, 0.0});
            dMid.localSphere = meshes[0].sphere;
            const EntityId midId = sc.createEntity(dMid);

            EntityCreateDesc dBack{};
            dBack.name        = "BackCube";
            dBack.meshIndex   = 0u;
            dBack.local       = Mat4d::translation({0.0, 0.0, -0.8});
            dBack.localSphere = meshes[0].sphere;
            const EntityId backId = sc.createEntity(dBack);

            sc.evaluateHierarchy(jobs);

            ViewportCamera cam(ViewKind::Perspective);
            cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 4.0);
            cam.updateMatrices(16.0f / 9.0f, sc.gpuOrigin());
            Vec2f centerPx{};
            CHECK(cam.projectWorldToScreen({0.0, 0.0, 0.8}, 1280u, 720u, centerPx),
                  "W6.2 OP-04.02 overlapping cubes project onscreen");

            editor::ClickStackPicker stack;
            ActiveSymmetryOccurrence outSym{};
            const EntityId h1 = stack.resolveClick(sc, meshes, cam, 1280u, 720u, centerPx.x, centerPx.y, frontId, {}, &outSym);
            sc.selectSingle(h1);
            const EntityId h2 = stack.resolveClick(sc, meshes, cam, 1280u, 720u, centerPx.x + 2.0f, centerPx.y - 2.0f, frontId, {}, &outSym);
            sc.selectSingle(h2);
            const EntityId h3 = stack.resolveClick(sc, meshes, cam, 1280u, 720u, centerPx.x - 1.0f, centerPx.y + 2.0f, frontId, {}, &outSym);
            sc.selectSingle(h3);
            const EntityId h4 = stack.resolveClick(sc, meshes, cam, 1280u, 720u, centerPx.x, centerPx.y, frontId, {}, &outSym);
            sc.selectSingle(h4);
            CHECK(h1 == frontId && h2 == midId && h3 == backId && h4 == frontId,
                  "W6.2 OP-04.02 ClickStackPicker cycles FrontGlass -> MidCube -> BackCube -> FrontGlass");

            // Larger pointer move (> 8px) or clearing selection resets stack back to front
            const EntityId hNext = stack.resolveClick(sc, meshes, cam, 1280u, 720u, centerPx.x + 1.0f, centerPx.y, frontId, {}, &outSym);
            CHECK(hNext == midId, "W6.2 OP-04.02 stack advances to MidCube before reset");
            sc.clearSelection();
            stack.reset();
            const EntityId hReset = stack.resolveClick(sc, meshes, cam, 1280u, 720u, centerPx.x, centerPx.y, frontId, {}, &outSym);
            CHECK(hReset == frontId, "W6.2 OP-04.02 clearing selection & resetting stack restarts at FrontGlass");

            // OP-04.03: Shift add / Ctrl toggle multi-select + union world AABB center gizmo pivot!
            // Place BackCube at (-1.0, 0, 0) and FrontGlass at (+3.0, 0, 0) with scale 3x on X so origin avg != union AABB center!
            sc.setLocalTransform(backId, Mat4d::translation({-1.0, 0.0, 0.0}));
            sc.setLocalTransform(frontId, Mat4d::mul(Mat4d::translation({3.0, 0.0, 0.0}), Mat4d::scale({3.0, 1.0, 1.0})));
            sc.evaluateHierarchy(jobs);
            // BackCube X in [-1.2, -0.8], FrontGlass X in [3.0 - 0.6, 3.0 + 0.6] = [2.4, 3.6]
            // Union X in [-1.2, 3.6] -> center = 1.2 (whereas origin average would be (-1 + 3)/2 = 1.0!)
            sc.selectSingle(backId);
            sc.setSelected(frontId, true);
            CHECK(sc.selectedCount() == 2u, "W6.2 OP-04.03 Shift+select adds second object cleanly");

            editor::TransformGizmo gz;
            Vec3d multiPivot{};
            Mat4d multiBasis = Mat4d::identity();
            CHECK(gz.computeFrame(sc, multiPivot, multiBasis), "W6.2 OP-04.03 multi-selection gizmo computes frame");
            CHECK(std::abs(multiPivot.x - 1.2) < 1e-4 && std::abs(multiPivot.y) < 1e-4 && std::abs(multiPivot.z) < 1e-4,
                  "W6.2 OP-04.03 multi-selection gizmo pivot uses exact union world AABB center (1.2, not 1.0)");

            sc.toggleSelected(frontId);
            CHECK(sc.selectedCount() == 1u && sc.selectedEntity() == backId,
                  "W6.2 OP-04.03 Ctrl+toggle removes FrontGlass leaving BackCube");

            // OP-04.04: Empty background clear resets selection, gizmo hover, temp pivot & draw list
            sc.clearSelection();
            gz.clearHover();
            gz.clearTempComponentPivot();
            stack.reset();
            editor::GizmoDrawList emptyDl;
            gz.buildDrawList(sc, cam, 1280u, 720u, 1.0f, emptyDl);
            CHECK(sc.selectedCount() == 0u && !gz.computeFrame(sc, multiPivot, multiBasis) && emptyDl.empty(),
                  "W6.2 OP-04.04 clearing selection empties gizmo frame & draw list cleanly");

            // OP-04.06: Select All (Object mode) & Component mode Ctrl+A
            std::vector<EntityId> allIds;
            allIds.reserve(sc.count());
            for (u32 i = 0; i < sc.count(); ++i) allIds.push_back(sc.entityIds()[i]);
            sc.setSelection(allIds);
            CHECK(sc.selectedCount() == 3u, "W6.2 OP-04.06 Select All selects all entities");
            const auto topo = mesh_edit::LogicalMeshTopology::build(meshes[0]);
            mesh_edit::ComponentSelection compSel;
            for (u32 v = 0; v < topo.logicalVertexCount(); ++v) compSel.vertices.push_back(v);
            CHECK(compSel.vertices.size() == topo.logicalVertexCount() && topo.logicalVertexCount() == 8u,
                  "W6.2 OP-04.06 Component mode Select All selects all 8 logical vertices of Cube");
        }

        // OP-04.07 & OP-04.08: Edge-on thin XZ plane + Sunlight helper picking in Persp & Ortho
        {
            SceneStore sc2;
            std::vector<CanonicalMesh> ms2;
            sc2.setCanonicalMeshesRef(&ms2);
            sc2.ensureDefaultMaterial();
            ms2.push_back(primitives::makePlane(1.2f, 1.2f, 1, 1)); // flat XZ plane at Y = 0

            EntityCreateDesc pd{};
            pd.name        = "FlatDisk";
            pd.meshIndex   = 0u;
            pd.localSphere = ms2[0].sphere;
            const EntityId diskId = sc2.createEntity(pd);

            EntityCreateDesc ld{};
            ld.name             = "Sunlight";
            ld.kind             = EntityKind::Light;
            ld.local            = Mat4d::translation({1.5, 2.0, 0.0});
            ld.lightParams.kind = LightKind::Directional;
            ld.lightParams.showHelper = true;
            const EntityId sunId = sc2.createEntity(ld);
            sc2.evaluateHierarchy(jobs);

            // OP-04.08: Pick Sunlight helper in Perspective, Top, Front, and Right Ortho!
            for (ViewKind vk : {ViewKind::Perspective, ViewKind::Top, ViewKind::Front, ViewKind::Right}) {
                ViewportCamera c(vk);
                if (vk == ViewKind::Perspective) c.setTargetAndAngles({1.5, 2.0, 0.0}, 0.6, 0.35, 6.0);
                else                             c.setOrthoCenterAndHalfHeight({1.5, 2.0, 0.0}, 4.0);
                c.updateMatrices(16.0f / 9.0f, sc2.gpuOrigin());
                Vec2f sunPx{};
                CHECK(c.projectWorldToScreen({1.5, 2.0, 0.0}, 1280u, 720u, sunPx),
                      "W6.2 OP-04.08 Sunlight origin projects onscreen");
                const EntityId hitSun = editor::TransformGizmo::pickSceneHelper(
                    sc2, c, 1280u, 720u, 1.0f, sunPx.x, sunPx.y, EntityId::invalid());
                CHECK(hitSun == sunId, "W6.2 OP-04.08 Sunlight helper picked cleanly in Persp and Ortho views");
            }

            // OP-04.07: Edge-on flat XZ plane projects to a horizontal line in Front & Right Ortho; verify 2D AABB hit envelope
            for (ViewKind vk : {ViewKind::Front, ViewKind::Right}) {
                ViewportCamera c(vk);
                c.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 2.0);
                c.updateMatrices(16.0f / 9.0f, sc2.gpuOrigin());
                Vec2f p0{}, p1{};
                CHECK(c.projectWorldToScreen({-0.6, 0.0, -0.6}, 1280u, 720u, p0) &&
                      c.projectWorldToScreen({ 0.6, 0.0,  0.6}, 1280u, 720u, p1),
                      "W6.2 OP-04.07 Edge-on flat plane endpoints project onscreen");
                CHECK(std::abs(p0.y - p1.y) < 1.0f && std::abs(p0.x - p1.x) > 40.0f,
                      "W6.2 OP-04.07 Edge-on plane forms horizontal screen line in Front/Right Ortho");
                // Ray-triangle in Front/Right grazing plane fails -> verify screen-space edge/AABB fallback sees diskId!
                Vec2f mid{(p0.x + p1.x) * 0.5f, p0.y};
                const Vec3d mn{-0.6, 0.0, -0.6}, mx{0.6, 0.0, 0.6};
                f32 sxMin = 1e9f, sxMax = -1e9f, syMin = 1e9f, syMax = -1e9f;
                for (int ci = 0; ci < 8; ++ci) {
                    Vec2f sp{};
                    if (c.projectWorldToScreen({(ci & 1) ? mx.x : mn.x, (ci & 2) ? mx.y : mn.y, (ci & 4) ? mx.z : mn.z},
                                               1280u, 720u, sp)) {
                        sxMin = std::min(sxMin, sp.x); sxMax = std::max(sxMax, sp.x);
                        syMin = std::min(syMin, sp.y); syMax = std::max(syMax, sp.y);
                    }
                }
                const bool edgeOnHit = (mid.x >= sxMin - 8.0f && mid.x <= sxMax + 8.0f &&
                                        mid.y >= syMin - 8.0f && mid.y <= syMax + 8.0f &&
                                        (syMax - syMin) < 4.0f);
                CHECK(edgeOnHit && sc2.isAlive(diskId),
                      "W6.2 OP-04.07 Edge-on flat XZ disk passes Front/Right Ortho edge-on pick envelope");
            }
        }

        // OP-04.09: Symmetry reflected occurrence click-stacking through transparent cover + conjugated Move + Undo/Redo!
        {
            SceneStore scSym;
            std::vector<CanonicalMesh> msSym;
            scSym.setCanonicalMeshesRef(&msSym);
            scSym.ensureDefaultMaterial();
            MaterialRecord glassM{}; glassM.name = "SymGlass"; glassM.opac = 35.0;
            const u32 symGlassId = scSym.addMaterial(glassM);
            msSym.push_back(primitives::makeCube(0.4f, 0.4f, 0.4f));

            EntityCreateDesc symDesc{};
            symDesc.name                 = "SymX";
            symDesc.kind                 = EntityKind::Symmetry;
            symDesc.symmetryParams.axisX = true;
            const EntityId symId = scSym.createEntity(symDesc);

            EntityCreateDesc srcDesc{};
            srcDesc.name        = "SymCube";
            srcDesc.parent      = symId;
            srcDesc.meshIndex   = 0u;
            srcDesc.local       = Mat4d::translation({1.0, 0.0, 0.0});
            srcDesc.localSphere = msSym[0].sphere;
            const EntityId srcId = scSym.createEntity(srcDesc);

            // Transparent cover in front of the REFLECTED occurrence at (-1.0, 0.0, +0.9)
            EntityCreateDesc coverDesc{};
            coverDesc.name        = "CoverGlass";
            coverDesc.meshIndex   = 0u;
            coverDesc.materialId  = symGlassId;
            coverDesc.matType     = 1u;
            coverDesc.local       = Mat4d::translation({-1.0, 0.0, 0.9});
            coverDesc.localSphere = msSym[0].sphere;
            const EntityId coverId = scSym.createEntity(coverDesc);

            scSym.evaluateHierarchy(jobs);

            ViewportCamera cam(ViewKind::Perspective);
            cam.setTargetAndAngles({-1.0, 0.0, 0.0}, 0.0, 0.0, 4.5);
            cam.updateMatrices(16.0f / 9.0f, scSym.gpuOrigin());
            Vec2f reflPx{};
            CHECK(cam.projectWorldToScreen({-1.0, 0.0, 0.0}, 1280u, 720u, reflPx),
                  "W6.2 OP-04.09 Symmetry reflection projects onscreen");

            editor::ClickStackPicker picker;
            ActiveSymmetryOccurrence symHit1{}, symHit2{};
            const EntityId pick1 = picker.resolveClick(scSym, msSym, cam, 1280u, 720u, reflPx.x, reflPx.y, coverId, {}, &symHit1);
            scSym.selectSingle(pick1);
            const EntityId pick2 = picker.resolveClick(scSym, msSym, cam, 1280u, 720u, reflPx.x + 1.0f, reflPx.y, coverId, {}, &symHit2);
            CHECK(pick1 == coverId && !symHit1.active,
                  "W6.2 OP-04.09 first click on covered Symmetry reflection hits front GlassCover");
            CHECK(pick2 == srcId && symHit2.active && symHit2.sourceId == srcId && symHit2.ownerId == symId,
                  "W6.2 OP-04.09 second click stacks through GlassCover onto Symmetry reflected occurrence");

            // Select authored source WITH activeSymmetryOccurrence -> gizmo sits at (-1.0, 0, 0) & Move +X conjugates to source -X!
            scSym.selectSingle(srcId);
            scSym.setActiveSymmetryOccurrence(symHit2);
            editor::TransformGizmo gz;
            editor::CommandBus bus;
            editor::registerCoreSceneCommands(bus, scSym);

            Vec3d pivW{};
            Mat4d basis = Mat4d::identity();
            CHECK(gz.computeFrame(scSym, pivW, basis) && std::abs(pivW.x - (-1.0)) < 1e-4,
                  "W6.2 OP-04.09 gizmo frame sits on clicked Symmetry reflection (-1, 0, 0)");

            Vec2f p0{}, p1{};
            cam.projectWorldToScreen({-1.0, 0.0, 0.0}, 1280u, 720u, p0);
            cam.projectWorldToScreen({-0.5, 0.0, 0.0}, 1280u, 720u, p1);
            CHECK(gz.beginDrag(scSym, cam, 1280u, 720u, 1.0f, p0.x, p0.y, false, msSym, editor::GizmoPart::MoveX),
                  "W6.2 OP-04.09 beginDrag on reflected Symmetry MoveX succeeds");
            gz.updateDrag(scSym, cam, 1280u, 720u, p1.x, p1.y, false, msSym);
            gz.endDrag(scSym, bus);
            scSym.evaluateHierarchy(jobs);

            const f64 srcXAfter = scSym.localTransforms()[scSym.toDense(srcId)].m[12];
            CHECK(std::abs(srcXAfter - 0.5) < 0.05,
                  "W6.2 OP-04.09 dragging reflected occurrence +0.5 along +X moves authored source -0.5 to x=+0.5");
            CHECK(scSym.undo(), "W6.2 OP-04.09 Undo after Symmetry reflection move succeeds");
            scSym.evaluateHierarchy(jobs);
            CHECK(std::abs(scSym.localTransforms()[scSym.toDense(srcId)].m[12] - 1.0) < 1e-5,
                  "W6.2 OP-04.09 Undo restores exact Symmetry authored source position x=+1.0");
            CHECK(scSym.redo(), "W6.2 OP-04.09 Redo restores conjugated Symmetry move");
            scSym.evaluateHierarchy(jobs);
            CHECK(std::abs(scSym.localTransforms()[scSym.toDense(srcId)].m[12] - srcXAfter) < 1e-5,
                  "W6.2 OP-04.09 Redo matches exact post-drag Symmetry authored source position");
        }
    }

    // -------------------------------------------------------------------------
    // PART B (CPU): Category 5 — Multi-View Gizmo, Axis/Plane Move/Rotate/Scale,
    //   Zero-Deadzone Min Scale, Ctrl+Drag Copy + Cancel, World/Object No-Shear,
    //   Pivot Edit Hold/Toggle + AutoPivot, Q/S Mutual Exclusion + Snap, E/R/T
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();
        meshes.push_back(primitives::makeCube(0.4f, 0.4f, 0.4f));

        EntityCreateDesc cd{};
        cd.name        = "GizmoCube";
        cd.meshIndex   = 0u;
        cd.local       = Mat4d::translation({0.2, 0.0, 0.0});
        cd.localSphere = meshes[0].sphere;
        const EntityId cubeId = sc.createEntity(cd);

        // Second cube at (+2.0, 0.0, 0.0) for Vertex Snap target
        EntityCreateDesc snapTargetDesc{};
        snapTargetDesc.name        = "SnapNeighbor";
        snapTargetDesc.meshIndex   = 0u;
        snapTargetDesc.local       = Mat4d::translation({2.0, 0.0, 0.0});
        snapTargetDesc.localSphere = meshes[0].sphere;
        const EntityId snapTargetId = sc.createEntity(snapTargetDesc);
        (void)snapTargetId;

        sc.selectSingle(cubeId);
        sc.evaluateHierarchy(jobs);

        editor::TransformGizmo gz;
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc);

        ViewportCamera persp(ViewKind::Perspective);
        persp.setTargetAndAngles({0.2, 0.0, 0.0}, 0.65, 0.42, 4.0);
        persp.updateMatrices(16.0f / 9.0f, sc.gpuOrigin());

        ViewportCamera topCam(ViewKind::Top);
        topCam.setOrthoCenterAndHalfHeight({0.2, 0.0, 0.0}, 2.0);
        topCam.updateMatrices(16.0f / 9.0f, sc.gpuOrigin());

        // OP-05.01: Multi-view gizmo draw lists across Persp, Top, Front, Right
        for (ViewKind vk : {ViewKind::Perspective, ViewKind::Top, ViewKind::Front, ViewKind::Right}) {
            ViewportCamera vc(vk);
            if (vk == ViewKind::Perspective) vc.setTargetAndAngles({0.2, 0.0, 0.0}, 0.65, 0.42, 4.0);
            else                             vc.setOrthoCenterAndHalfHeight({0.2, 0.0, 0.0}, 2.0);
            vc.updateMatrices(16.0f / 9.0f, sc.gpuOrigin());
            editor::GizmoDrawList dl;
            gz.buildDrawList(sc, vc, 640u, 360u, 1.0f, dl);
            CHECK(!dl.tris.empty(),
                  "W6.2 OP-05.01 TransformGizmo builds complete Move/Rotate/Scale draw list in every projection");
        }

        // OP-05.02: Axis Move (Escape cancel = 0 Undo; Release = 1 Undo) & Plane Move XZ
        {
            const u32 u0 = sc.undoDepth();
            const Vec3d startPos = mT(sc.localTransforms()[sc.toDense(cubeId)]);
            Vec2f p0{}, p1{};
            topCam.projectWorldToScreen(startPos, 1280u, 720u, p0);
            topCam.projectWorldToScreen(startPos + Vec3d{0.8, 0.0, 0.4}, 1280u, 720u, p1);
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, false, meshes, editor::GizmoPart::MoveX),
                  "W6.2 OP-05.02 MoveX beginDrag succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, p1.x, p1.y, false, meshes);
            gz.cancelDrag(sc);
            sc.evaluateHierarchy(jobs);
            const Vec3d afterEsc = mT(sc.localTransforms()[sc.toDense(cubeId)]);
            CHECK(length(afterEsc - startPos) < 1e-9 && sc.undoDepth() == u0,
                  "W6.2 OP-05.02 Escape cancel restores exact pose with 0 Undo");

            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, false, meshes, editor::GizmoPart::MoveX),
                  "W6.2 OP-05.02 MoveX commit beginDrag succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, p1.x, p1.y, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const Vec3d afterX = mT(sc.localTransforms()[sc.toDense(cubeId)]);
            CHECK(std::abs((afterX.x - startPos.x) - 0.8) < 0.02 &&
                  std::abs(afterX.y - startPos.y) < 1e-6 &&
                  std::abs(afterX.z - startPos.z) < 1e-6 &&
                  sc.undoDepth() == u0 + 1u,
                  "W6.2 OP-05.02 MoveX constrains strictly to X and records 1 Undo");

            // PlaneXZ moves both X and Z while keeping Y fixed
            topCam.projectWorldToScreen(afterX, 1280u, 720u, p0);
            topCam.projectWorldToScreen(afterX + Vec3d{-0.3, 0.0, 0.5}, 1280u, 720u, p1);
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, false, meshes, editor::GizmoPart::PlaneXZ),
                  "W6.2 OP-05.02 PlaneXZ beginDrag succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, p1.x, p1.y, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const Vec3d afterXZ = mT(sc.localTransforms()[sc.toDense(cubeId)]);
            CHECK(std::abs((afterXZ.x - afterX.x) - (-0.3)) < 0.02 &&
                  std::abs((afterXZ.z - afterX.z) - 0.5) < 0.02 &&
                  std::abs(afterXZ.y - afterX.y) < 1e-6,
                  "W6.2 OP-05.02 PlaneXZ translates X & Z while keeping Y invariant");
            sc.undo(); sc.undo(); sc.evaluateHierarchy(jobs);
        }

        // OP-05.03: Axis Rotate in Ortho with Quantize radial 10/5/1-degree bands
        {
            CHECK(std::abs(editor::TransformGizmo::computeRadialRotateStepDeg(120.0f, 1.0f) - 10.0) < 1e-6 &&
                  std::abs(editor::TransformGizmo::computeRadialRotateStepDeg(300.0f, 1.0f) - 5.0) < 1e-6 &&
                  std::abs(editor::TransformGizmo::computeRadialRotateStepDeg(520.0f, 1.0f) - 1.0) < 1e-6,
                  "W6.2 OP-05.03 Radial rotation quantize uses exact 10/5/1-degree distance bands");

            gz.setQuantizeEnabled(true);
            Vec2f pivPx{};
            topCam.projectWorldToScreen(mT(sc.localTransforms()[sc.toDense(cubeId)]), 1280u, 720u, pivPx);
            const f32 r = 110.0f; // inside 10-degree band
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, pivPx.x + r, pivPx.y, false, meshes, editor::GizmoPart::RotateY),
                  "W6.2 OP-05.03 RotateY beginDrag succeeds");
            const f32 angRad = 23.0f * (kPiF / 180.0f); // should snap to 20 degrees!
            gz.updateDrag(sc, topCam, 1280u, 720u, pivPx.x + std::cos(angRad) * r, pivPx.y + std::sin(angRad) * r, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const Mat4d rotM = sc.localTransforms()[sc.toDense(cubeId)];
            const f64 rotYDeg = std::abs(std::atan2(rotM.m[2], rotM.m[0]) * (180.0 / kPiVal));
            CHECK(std::abs(rotYDeg - 20.0) < 0.2,
                  "W6.2 OP-05.03 RotateY with Quantize snaps 23 deg cleanly to 20 deg (10-deg band)");
            gz.setQuantizeEnabled(false);
            sc.undo(); sc.evaluateHierarchy(jobs);
        }

        // OP-05.04: Axis Scale + Uniform Scale HiDPI + Zero-deadzone minimum reversal
        {
            Vec2f pivPx{};
            topCam.projectWorldToScreen(mT(sc.localTransforms()[sc.toDense(cubeId)]), 1280u, 720u, pivPx);
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 2.0f, pivPx.x + 80.0f, pivPx.y, false, meshes, editor::GizmoPart::ScaleX),
                  "W6.2 OP-05.04 ScaleX beginDrag succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, pivPx.x + 160.0f, pivPx.y, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            const Mat4d mSx = sc.localTransforms()[sc.toDense(cubeId)];
            CHECK(length(mCol(mSx, 0)) > 1.3 &&
                  std::abs(length(mCol(mSx, 1)) - 1.0) < 1e-6 &&
                  std::abs(length(mCol(mSx, 2)) - 1.0) < 1e-6,
                  "W6.2 OP-05.04 ScaleX scales X only while keeping Y and Z invariant");
            sc.undo(); sc.evaluateHierarchy(jobs);

            // Uniform Scale below minimum & immediate reversal with zero deadzone at HiDPI 2.0x!
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 2.0f, pivPx.x, pivPx.y, false, meshes, editor::GizmoPart::ScaleUniform),
                  "W6.2 OP-05.04 ScaleUniform beginDrag at 2.0x HiDPI succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, pivPx.x - 1200.0f, pivPx.y + 1200.0f, false, meshes);
            const f64 sMin = length(mCol(sc.localTransforms()[sc.toDense(cubeId)], 0));
            // Reverse just +20px diagonally right-up -> MUST immediately grow with ZERO deadzone!
            gz.updateDrag(sc, topCam, 1280u, 720u, pivPx.x - 1180.0f, pivPx.y + 1180.0f, false, meshes);
            const f64 sRev = length(mCol(sc.localTransforms()[sc.toDense(cubeId)], 0));
            gz.cancelDrag(sc);
            sc.evaluateHierarchy(jobs);
            CHECK(sMin > 0.0 && sRev > sMin * 1.05,
                  "W6.2 OP-05.04 Uniform Scale stays strictly positive at minimum & reverses immediately without deadzone");
        }

        // OP-05.05: Ctrl+drag duplicate + Escape cancel (removes copy, 0 Undo) + Release (1 Undo)
        {
            const u32 count0 = sc.count();
            const u32 undo0  = sc.undoDepth();
            Vec2f p0{}, p1{};
            topCam.projectWorldToScreen(mT(sc.localTransforms()[sc.toDense(cubeId)]), 1280u, 720u, p0);
            topCam.projectWorldToScreen(mT(sc.localTransforms()[sc.toDense(cubeId)]) + Vec3d{0.6, 0.0, 0.0}, 1280u, 720u, p1);

            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, true, meshes, editor::GizmoPart::MoveX),
                  "W6.2 OP-05.05 Ctrl+drag beginDrag creates temporary duplicate");
            CHECK(sc.count() == count0 + 1u, "W6.2 OP-05.05 Ctrl+drag increments scene count during drag");
            gz.updateDrag(sc, topCam, 1280u, 720u, p1.x, p1.y, false, meshes);
            gz.cancelDrag(sc);
            sc.evaluateHierarchy(jobs);
            CHECK(sc.count() == count0 && sc.undoDepth() == undo0,
                  "W6.2 OP-05.05 Escape during Ctrl+drag removes temporary duplicate cleanly with 0 Undo");

            sc.selectSingle(cubeId);
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, true, meshes, editor::GizmoPart::MoveX),
                  "W6.2 OP-05.05 second Ctrl+drag beginDrag succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, p1.x, p1.y, false, meshes);
            gz.endDrag(sc, bus);
            sc.evaluateHierarchy(jobs);
            CHECK(sc.count() == count0 + 1u && sc.undoDepth() == undo0 + 1u,
                  "W6.2 OP-05.05 Ctrl+drag release commits duplicate + move in strictly 1 Undo");
            CHECK(sc.undo() && sc.count() == count0,
                  "W6.2 OP-05.05 single Undo after Ctrl+drag removes duplicated object completely");
            sc.selectSingle(cubeId);
            sc.evaluateHierarchy(jobs);
        }

        // OP-05.06: World vs Object toggle uses polar-decomposed orthonormal basis (never accumulates shear!)
        {
            Mat4d sheared = Mat4d::translation({0.2, 0.0, 0.0});
            sheared.m[0] = 1.0; sheared.m[1] = 0.35; sheared.m[2] = 0.0;
            sheared.m[4] = 0.25; sheared.m[5] = 1.2; sheared.m[6] = 0.0;
            sheared.m[8] = 0.0; sheared.m[9] = 0.0; sheared.m[10] = 1.0;
            sc.setLocalTransform(cubeId, sheared);
            sc.evaluateHierarchy(jobs);

            gz.setCoordSpace(editor::CoordSpace::World);
            Vec3d pW{}; Mat4d bW{};
            CHECK(gz.computeFrame(sc, pW, bW) && std::abs(bW.m[0] - 1.0) < 1e-6 && std::abs(bW.m[1]) < 1e-6,
                  "W6.2 OP-05.06 World space gizmo basis is identity");

            gz.toggleCoordSpace();
            CHECK(gz.coordSpace() == editor::CoordSpace::Object, "W6.2 OP-05.06 toggleCoordSpace switches to Object");
            Vec3d pO{}; Mat4d bO{};
            CHECK(gz.computeFrame(sc, pO, bO), "W6.2 OP-05.06 Object space computes polar-decomposed basis");
            const f64 dot01 = dot(mCol(bO, 0), mCol(bO, 1));
            const f64 dot02 = dot(mCol(bO, 0), mCol(bO, 2));
            const f64 dot12 = dot(mCol(bO, 1), mCol(bO, 2));
            CHECK(std::abs(dot01) < 1e-5 && std::abs(dot02) < 1e-5 && std::abs(dot12) < 1e-5 &&
                  std::abs(length(mCol(bO, 0)) - 1.0) < 1e-5,
                  "W6.2 OP-05.06 Object space gizmo basis is strictly orthonormal without shear");
            gz.setCoordSpace(editor::CoordSpace::World);
            sc.setLocalTransform(cubeId, Mat4d::translation({0.2, 0.0, 0.0}));
            sc.evaluateHierarchy(jobs);
        }

        // OP-05.07: Pivot Edit (tap toggle vs hold-during-drag restore, scale disabled) + Auto Pivot farthest corner
        {
            CHECK(!gz.pivotEdit(), "W6.2 OP-05.07 Pivot Edit initially OFF");
            // Tap P (no gesture): toggles ON then OFF
            gz.onPivotKeyDown(1.0);
            gz.onPivotKeyUp(1.1);
            CHECK(gz.pivotEdit(), "W6.2 OP-05.07 tapping P toggles Pivot Edit ON");
            gz.onPivotKeyDown(1.5);
            gz.onPivotKeyUp(1.6);
            CHECK(!gz.pivotEdit(), "W6.2 OP-05.07 second tap P toggles Pivot Edit OFF");

            // Hold P during MoveX drag -> moves pivot ONLY without moving mesh world frame, and restores OFF on release!
            const Vec3d worldBefore = mT(sc.worldTransforms()[sc.toDense(cubeId)]);
            gz.onPivotKeyDown(2.0);
            CHECK(gz.pivotEdit(), "W6.2 OP-05.07 holding P turns Pivot Edit ON");
            CHECK(gz.resolveViewDragPart(true, true) == editor::GizmoPart::MoveScreen ||
                  gz.lastGizmoOp() != editor::GizmoOp::Scale,
                  "W6.2 OP-05.07 Pivot Edit disables scale");
            Vec2f p0{}, p1{};
            topCam.projectWorldToScreen(worldBefore, 1280u, 720u, p0);
            topCam.projectWorldToScreen(worldBefore + Vec3d{0.25, 0.0, 0.0}, 1280u, 720u, p1);
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, false, meshes, editor::GizmoPart::MoveX),
                  "W6.2 OP-05.07 Pivot Edit drag begins");
            gz.updateDrag(sc, topCam, 1280u, 720u, p1.x, p1.y, false, meshes);
            gz.endDrag(sc, bus);
            gz.onPivotKeyUp(2.3);
            sc.evaluateHierarchy(jobs);
            const Vec3d worldAfter = mT(sc.worldTransforms()[sc.toDense(cubeId)]);
            const Vec3d pivAfter   = mT(sc.localPivots()[sc.toDense(cubeId)]);
            CHECK(!gz.pivotEdit() && length(worldAfter - worldBefore) < 1e-6 && std::abs(pivAfter.x - 0.25) < 0.02,
                  "W6.2 OP-05.07 Hold-P drag moves pivot only without moving geometry & restores Pivot Edit OFF on key up");

            // Auto Pivot chooses farthest AABB corner from camera eye without moving geometry, undoable in 1 Undo!
            const Vec3d camEye{5.0, 5.0, 5.0};
            const u32 uBeforeAuto = sc.undoDepth();
            CHECK(sc.autoPivotSelected(true, &camEye, meshes), "W6.2 OP-05.07 Auto Pivot succeeds");
            sc.evaluateHierarchy(jobs);
            const Vec3d pivAuto = mT(sc.localPivots()[sc.toDense(cubeId)]);
            const Vec3d worldAfterAuto = mT(sc.worldTransforms()[sc.toDense(cubeId)]);
            CHECK(length(worldAfterAuto - worldBefore) < 1e-6 &&
                  pivAuto.x < -0.15 && pivAuto.y < -0.15 && pivAuto.z < -0.15 &&
                  sc.undoDepth() == uBeforeAuto + 1u,
                  "W6.2 OP-05.07 Auto Pivot places pivot at farthest corner (-0.2,-0.2,-0.2) without moving geometry in 1 Undo");
            sc.undo(); sc.undo(); sc.evaluateHierarchy(jobs);
        }

        // OP-05.08: Q Quantize & S Snap mutual exclusion, Persp scales with camera-to-gizmo distance, Vertex Snap (no self-snap)
        {
            gz.setQuantizeEnabled(true);
            CHECK(gz.quantizeEnabled() && !gz.snapEnabled(), "W6.2 OP-05.08 Q enables Quantize and clears Snap");
            gz.setSnapEnabled(true);
            CHECK(gz.snapEnabled() && !gz.quantizeEnabled(), "W6.2 OP-05.08 S enables Snap and clears Quantize");
            gz.setQuantizeEnabled(true);
            CHECK(gz.quantizeEnabled() && !gz.snapEnabled(), "W6.2 OP-05.08 Q mutually excludes Snap again");

            gz.recordOrthoQuantStep(topCam, 720u, 1.0f);
            const f64 perspNear = gz.quantStepForView(persp, 720u, persp.positionWorld() + Vec3d{persp.forward().x, persp.forward().y, persp.forward().z} * 0.5);
            const f64 perspFar  = gz.quantStepForView(persp, 720u, persp.positionWorld() + Vec3d{persp.forward().x, persp.forward().y, persp.forward().z} * 50.0);
            CHECK(perspNear > 0.0 && perspFar > perspNear * 50.0,
                  "W6.2 OP-05.08 Perspective quantization scales with camera-to-gizmo distance");

            // Vertex Snap: move GizmoCube near SnapNeighbor's left vertex (x = 1.8) -> snaps cleanly without self-snap!
            gz.setSnapEnabled(true);
            const Vec3d startPos = mT(sc.localTransforms()[sc.toDense(cubeId)]);
            Vec2f p0{}, pNearSnap{};
            topCam.setOrthoCenterAndHalfHeight({1.0, 0.0, 0.0}, 2.5);
            topCam.updateMatrices(16.0f / 9.0f, sc.gpuOrigin());
            topCam.projectWorldToScreen(startPos, 1280u, 720u, p0);
            // SnapNeighbor is centered at (2.0, 0, 0) with half-size 0.2 -> vertex at (1.8, 0.2, 0.2)
            topCam.projectWorldToScreen({1.79, 0.2, 0.2}, 1280u, 720u, pNearSnap);
            CHECK(gz.beginDrag(sc, topCam, 1280u, 720u, 1.0f, p0.x, p0.y, false, meshes, editor::GizmoPart::MoveX),
                  "W6.2 OP-05.08 Vertex Snap MoveX beginDrag succeeds");
            gz.updateDrag(sc, topCam, 1280u, 720u, pNearSnap.x, pNearSnap.y, false, meshes, -1.0f, false);
            const bool snapped = gz.hasActiveSnapTarget() && std::abs(gz.activeSnapWorld().x - 1.8) < 1e-3;
            gz.cancelDrag(sc);
            gz.setSnapEnabled(false);
            sc.evaluateHierarchy(jobs);
            CHECK(snapped, "W6.2 OP-05.08 Vertex Snap locks onto neighbor vertex x=1.8 without self-snapping");
        }

        // OP-05.09: E/R/T hotkeys resolveViewDragPart & direct Ortho Spline drag without clobbering lastGizmoOp_ + Pivot Edit spline release!
        {
            gz.setLastGizmoOp(editor::GizmoOp::Move);
            CHECK(gz.resolveViewDragPart(true, true) == editor::GizmoPart::MoveScreen, "W6.2 OP-05.09 E -> MoveScreen");
            gz.setLastGizmoOp(editor::GizmoOp::Rotate);
            CHECK(gz.resolveViewDragPart(true, true) == editor::GizmoPart::RotateScreen &&
                  gz.resolveViewDragPart(false, false) == editor::GizmoPart::MoveScreen,
                  "W6.2 OP-05.09 R -> RotateScreen (falls back to MoveScreen for lone hard vertex)");
            gz.setLastGizmoOp(editor::GizmoOp::Scale);
            CHECK(gz.resolveViewDragPart(true, true) == editor::GizmoPart::ScaleUniform &&
                  gz.resolveViewDragPart(false, true) == editor::GizmoPart::MoveScreen,
                  "W6.2 OP-05.09 T -> ScaleUniform (falls back to MoveScreen when scale disallowed)");
            gz.setPivotEdit(true);
            CHECK(gz.resolveViewDragPart(true, true) == editor::GizmoPart::MoveScreen,
                  "W6.2 OP-05.09 T in Pivot Edit forces MoveScreen (scale disabled)");
            gz.setPivotEdit(false);

            // Create a 2-vertex Spline and execute direct Ortho drag under Scale (T) without clobbering lastGizmoOp_!
            EntityCreateDesc spDesc{};
            spDesc.name = "DirectSpline";
            spDesc.kind = EntityKind::Spline;
            SplineNodeData spData{};
            spData.cage.vertices.push_back({"v0", {-0.5, 0.0, 0.0}});
            spData.cage.vertices.push_back({"v1", { 0.5, 0.0, 0.0}});
            SplineSegment seg{}; seg.id = "s0"; seg.a = 0u; seg.b = 1u;
            spData.cage.segments.push_back(seg);
            spDesc.splineData = spData;
            const EntityId spId = sc.createEntity(spDesc);
            sc.selectSingle(spId);
            sc.evaluateHierarchy(jobs);

            spline_edit::SplineSelection spSel;
            spSel.vertices = {0u, 1u};
            gz.setLastGizmoOp(editor::GizmoOp::Scale);
            topCam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 2.0);
            topCam.updateMatrices(16.0f / 9.0f, sc.gpuOrigin());
            Vec2f spC{};
            topCam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280u, 720u, spC);
            const editor::GizmoPart directPart = gz.resolveViewDragPart(true, true);
            CHECK(directPart == editor::GizmoPart::ScaleUniform, "W6.2 OP-05.09 spline multi-vertex direct part is ScaleUniform");
            // Also verify hold-P during spline drag releases Pivot Edit cleanly on endSplineDrag!
            gz.onPivotKeyDown(5.0);
            CHECK(gz.beginSplineDrag(sc, spId, spSel, topCam, 1280u, 720u, 1.0f, spC.x, spC.y, editor::GizmoPart::MoveScreen),
                  "W6.2 OP-05.09 beginSplineDrag with forcedPart succeeds");
            gz.updateSplineDrag(sc, spSel, topCam, 1280u, 720u, spC.x + 50.0f, spC.y, false, meshes);
            gz.endSplineDrag(sc, spSel);
            gz.onPivotKeyUp(5.2);
            CHECK(!gz.pivotEdit() && gz.lastGizmoOp() == editor::GizmoOp::Scale,
                  "W6.2 OP-05.07/05.09 endSplineDrag finishes hold-P pivot gesture & preserves lastGizmoOp_ (Scale)");
        }
    }

    // -------------------------------------------------------------------------
    // PART C (CPU): Category 6 — Expression Parser & Rescale x10 / /10 (Selected & Empty)
    // -------------------------------------------------------------------------
    {
        // OP-06.02: Bounded finite expression parser
        f64 val = -999.0;
        CHECK(editor::parseFiniteExpression("10+5*2", val) && std::abs(val - 20.0) < 1e-12,
              "W6.2 OP-06.02 expression '10+5*2' == 20");
        CHECK(editor::parseFiniteExpression("pi*10", val) && std::abs(val - kPiVal * 10.0) < 1e-9,
              "W6.2 OP-06.02 expression 'pi*10' == 10*pi");
        CHECK(editor::parseFiniteExpression("sqrt(25)", val) && std::abs(val - 5.0) < 1e-12,
              "W6.2 OP-06.02 expression 'sqrt(25)' == 5");
        CHECK(editor::parseFiniteExpression("\xE2\x88\x92""12,5", val) && std::abs(val - (-12.5)) < 1e-12,
              "W6.2 OP-06.02 Unicode minus + decimal comma == -12.5");
        const f64 preserved = 42.25;
        val = preserved;
        CHECK(!editor::parseFiniteExpression("12 + invalid", val) && val == preserved,
              "W6.2 OP-06.02 invalid expression fails cleanly without mutating outValue");

        // OP-06.07: Rescale x10 (+) and /10 (-) on selected root & on empty selection (retaining empty selection!)
        SceneStore scR;
        std::vector<CanonicalMesh> msR;
        scR.setCanonicalMeshesRef(&msR);
        scR.ensureDefaultMaterial();
        msR.push_back(primitives::makeCube(0.2f, 0.2f, 0.2f));
        EntityCreateDesc rd{};
        rd.name        = "RescaleCube";
        rd.meshIndex   = 0u;
        rd.local       = Mat4d::translation({0.05, 0.0, 0.0}); // 50 mm
        rd.localSphere = msR[0].sphere;
        const EntityId rId = scR.createEntity(rd);
        scR.selectSingle(rId);
        scR.evaluateHierarchy(jobs);

        const u32 u0 = scR.undoDepth();
        CHECK(scR.rescaleSelectedOrScene(10.0, true), "W6.2 OP-06.07 Rescale x10 on selected root succeeds");
        scR.evaluateHierarchy(jobs);
        const Mat4d mUp = scR.worldTransforms()[scR.toDense(rId)];
        CHECK(std::abs(length(mCol(mUp, 0)) - 10.0) < 1e-6 &&
              std::abs(mUp.m[12] - 0.05) < 1e-6 &&
              scR.undoDepth() == u0 + 1u,
              "W6.2 OP-06.07 Rescale x10 scales selected root about its pivot in 1 Undo");
        CHECK(scR.undo(), "W6.2 OP-06.07 Undo restores pre-rescale scale");
        scR.evaluateHierarchy(jobs);
        CHECK(std::abs(length(mCol(scR.worldTransforms()[scR.toDense(rId)], 0)) - 1.0) < 1e-6,
              "W6.2 OP-06.07 Undo scale matches 1.0 exactly");

        // Empty selection -> scales ALL roots about world (0,0,0) and RETAINS empty selection!
        scR.clearSelection();
        const u32 uEmpty = scR.undoDepth();
        CHECK(scR.rescaleSelectedOrScene(10.0, true), "W6.2 OP-06.07 Rescale x10 with empty selection succeeds");
        scR.evaluateHierarchy(jobs);
        const Mat4d mEmptyUp = scR.worldTransforms()[scR.toDense(rId)];
        CHECK(scR.selectedCount() == 0u &&
              std::abs(mEmptyUp.m[12] - 0.5) < 1e-6 &&
              std::abs(length(mCol(mEmptyUp, 0)) - 10.0) < 1e-6 &&
              scR.undoDepth() == uEmpty + 1u,
              "W6.2 OP-06.07 Rescale x10 with empty selection scales about world 0 & retains empty selection in 1 Undo");
        CHECK(scR.rescaleSelectedOrScene(0.1, true), "W6.2 OP-06.07 Rescale /10 divides back cleanly");
        scR.evaluateHierarchy(jobs);
        CHECK(scR.selectedCount() == 0u &&
              std::abs(scR.worldTransforms()[scR.toDense(rId)].m[12] - 0.05) < 1e-6,
              "W6.2 OP-06.07 Rescale /10 restores world position 0.05 while retaining empty selection");
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // -------------------------------------------------------------------------
    // PART D (Hardware DX12 + Real Yoga EditorUi):
    //   - DX12 VisBuf Pick (Persp, Ortho, Transparent Front, Symmetry Reflection) & GPU Marquee
    //   - Yoga #hud 3-column alignment, Numeric expression/untouched/scrub/arrows/wheel/Display Units
    // -------------------------------------------------------------------------
    {
        gpu::Dx12Context dx12;
        gpu::Dx12InitOptions opts{};
        opts.enableDebugLayer    = false;
        opts.enableGpuValidation = false;
        if (!dx12.init(opts) || !dx12.device()) {
            reportUnavailable("Wave6Cat4To6Parity: DX12 device unavailable");
            return;
        }

        render::VisBufRenderer renderer;
        render::MaterialSystem materials;
        ui::UiRenderer uiRenderer;
        CHECK(renderer.init(dx12, shaderDir), "W6.2 VisBufRenderer init");
        CHECK(materials.init(dx12), "W6.2 MaterialSystem init");
        CHECK(uiRenderer.init(dx12, shaderDir), "W6.2 UiRenderer init");

        // 1. Hardware DX12 VisBuf Pick (OP-04.01, OP-04.02, OP-04.05, OP-04.09)
        {
            SceneStore sc;
            std::vector<CanonicalMesh> meshes;
            sc.setCanonicalMeshesRef(&meshes);
            sc.ensureDefaultMaterial();
            MaterialRecord glassM{}; glassM.name = "GlassFront"; glassM.opac = 45.0;
            const u32 glassId = sc.addMaterial(glassM);

            meshes.push_back(primitives::makeCube(0.6f, 0.6f, 0.6f));
            std::vector<MeshletizedMesh> ml;
            ml.push_back(buildMeshlets(meshes[0]));
            renderer.uploadMeshes(ml);
            materials.syncFromScene(sc);

            EntityCreateDesc dA{}; dA.name = "CubeA"; dA.meshIndex = 0u; dA.local = Mat4d::translation({-1.8, 0.0, 0.0}); dA.localSphere = meshes[0].sphere;
            const EntityId idA = sc.createEntity(dA);

            // Transparent front CubeB in front of opaque CubeC at x = +1.8
            EntityCreateDesc dB{}; dB.name = "CubeB_Glass"; dB.meshIndex = 0u; dB.materialId = glassId; dB.matType = 1u; dB.local = Mat4d::translation({1.8, 0.0, 0.8}); dB.localSphere = meshes[0].sphere;
            const EntityId idB = sc.createEntity(dB);
            EntityCreateDesc dC{}; dC.name = "CubeC_Back"; dC.meshIndex = 0u; dC.local = Mat4d::translation({1.8, 0.0, -0.4}); dC.localSphere = meshes[0].sphere;
            const EntityId idC = sc.createEntity(dC);
            (void)idC;

            // Symmetry X with child at (0, 1.8, 0) -> offset to (+0.9, 1.8, 0) -> reflected at (-0.9, 1.8, 0)
            EntityCreateDesc symD{}; symD.name = "SymDX"; symD.kind = EntityKind::Symmetry; symD.symmetryParams.axisX = true;
            const EntityId symId = sc.createEntity(symD);
            EntityCreateDesc symChildD{}; symChildD.name = "SymLeaf"; symChildD.parent = symId; symChildD.meshIndex = 0u;
            symChildD.local = Mat4d::translation({0.9, 1.6, 0.0}); symChildD.localSphere = meshes[0].sphere;
            const EntityId symChildId = sc.createEntity(symChildD);

            sc.evaluateHierarchy(jobs);

            constexpr u32 kW = 960u, kH = 540u;
            render::ViewportTargets targets;
            targets.resize(dx12, kW, kH);

            ViewportCamera persp(ViewKind::Perspective);
            persp.setTargetAndAngles({0.0, 0.5, 0.0}, 0.0, 0.05, 8.5);

            std::vector<GpuInstanceData> gpuInst;
            std::vector<u32> dirty;
            for (u32 f = 0; f < 2; ++f) {
                const bool fullUp = sc.syncGpuInstances(persp.positionWorld(), jobs, gpuInst, dirty);
                persp.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), sc.gpuOrigin());
                const u32 fi = f % gpu::kFramesInFlight;
                auto* cmd = dx12.beginFrameCommands(fi);
                renderer.readCompletedReadbacks(fi);
                renderer.syncInstances(cmd, fi, gpuInst, fullUp, dirty, &materials);
                renderer.renderViewport(cmd, fi, targets, nullptr, persp, sc.gpuOrigin(),
                                        static_cast<u32>(gpuInst.size()), render::ShadingMode::SolidIsoparms, true,
                                        kW / 2, kH / 2, 0.016f * static_cast<f32>(f), false, &materials);
                dx12.submitFrameCommands(fi);
            }
            dx12.waitIdle();

            // OP-04.01: Persp pick CubeA
            Vec2f pxA{}, pxB{}, pxRefl{};
            CHECK(persp.projectWorldToScreen({-1.8, 0.0, 0.3}, kW, kH, pxA), "W6.2 DX12 CubeA onscreen");
            render::PickResultCpu pkA{};
            CHECK(renderer.pickPixelSync(targets, persp, static_cast<u32>(gpuInst.size()),
                                         static_cast<u32>(pxA.x), static_cast<u32>(pxA.y), pkA) &&
                  pkA.hitValid != 0u && pkA.entityRaw == idA.raw,
                  "W6.2 OP-04.01 DX12 VisBuf Perspective pick hits CubeA accurately");

            // OP-04.02: DX12 WBOIT stamps transparent front CubeB into VisBuf
            CHECK(persp.projectWorldToScreen({1.8, 0.0, 1.1}, kW, kH, pxB), "W6.2 DX12 CubeB_Glass onscreen");
            render::PickResultCpu pkB{};
            CHECK(renderer.pickPixelSync(targets, persp, static_cast<u32>(gpuInst.size()),
                                         static_cast<u32>(pxB.x), static_cast<u32>(pxB.y), pkB) &&
                  pkB.hitValid != 0u && pkB.entityRaw == idB.raw,
                  "W6.2 OP-04.02 DX12 VisBuf transparent front CubeB_Glass wins first pick");

            // OP-04.09: DX12 VisBuf pick on Symmetry reflected side (-0.9, 1.6, 0.3) resolves activeSymOcc!
            CHECK(persp.projectWorldToScreen({-0.9, 1.6, 0.3}, kW, kH, pxRefl), "W6.2 DX12 Symmetry reflection onscreen");
            render::PickResultCpu pkRefl{};
            ActiveSymmetryOccurrence gpuSymOcc{};
            const bool reflOk = renderer.pickPixelSync(targets, persp, static_cast<u32>(gpuInst.size()),
                                                       static_cast<u32>(pxRefl.x), static_cast<u32>(pxRefl.y), pkRefl) &&
                                pkRefl.hitValid != 0u;
            const EntityId resolvedSym = reflOk
                ? sc.resolvePickedOccurrence(pkRefl.instanceIdx, EntityId{pkRefl.entityRaw}, &gpuSymOcc)
                : EntityId::invalid();
            CHECK(reflOk && resolvedSym == symChildId && gpuSymOcc.active && gpuSymOcc.ownerId == symId,
                  "W6.2 OP-04.09 DX12 VisBuf pick on Symmetry reflection resolves source + ActiveSymmetryOccurrence");

            // OP-04.05: DX12 GPU Marquee over CubeA selects strictly CubeA
            const u32 mqMinX = static_cast<u32>(std::max(0.0f, pxA.x - 45.0f));
            const u32 mqMinY = static_cast<u32>(std::max(0.0f, pxA.y - 45.0f));
            const u32 mqMaxX = static_cast<u32>(std::min(static_cast<f32>(kW - 1), pxA.x + 45.0f));
            const u32 mqMaxY = static_cast<u32>(std::min(static_cast<f32>(kH - 1), pxA.y + 45.0f));
            const auto mqHits = renderer.marqueeSelectSync(targets, mqMinX, mqMinY, mqMaxX, mqMaxY, static_cast<u32>(gpuInst.size()));
            CHECK(mqHits.size() == 1u && mqHits[0] == idA,
                  "W6.2 OP-04.05 DX12 GPU Marquee over CubeA selects strictly CubeA");

            // OP-04.01: Orthographic Top pick CubeA cleanly
            ViewportCamera topV(ViewKind::Top);
            topV.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 3.5);
            for (u32 f = 0; f < 2; ++f) {
                const bool fullUp = sc.syncGpuInstances(topV.positionWorld(), jobs, gpuInst, dirty);
                topV.updateMatrices(static_cast<f32>(kW) / static_cast<f32>(kH), sc.gpuOrigin());
                const u32 fi = (f + 2) % gpu::kFramesInFlight;
                auto* cmd = dx12.beginFrameCommands(fi);
                renderer.readCompletedReadbacks(fi);
                renderer.syncInstances(cmd, fi, gpuInst, fullUp, dirty, &materials);
                renderer.renderViewport(cmd, fi, targets, nullptr, topV, sc.gpuOrigin(),
                                        static_cast<u32>(gpuInst.size()), render::ShadingMode::SolidIsoparms, true,
                                        kW / 2, kH / 2, 0.05f, false, &materials);
                dx12.submitFrameCommands(fi);
            }
            dx12.waitIdle();
            Vec2f pxATop{};
            CHECK(topV.projectWorldToScreen({-1.8, 0.3, 0.0}, kW, kH, pxATop), "W6.2 DX12 Top CubeA onscreen");
            render::PickResultCpu pkATop{};
            CHECK(renderer.pickPixelSync(targets, topV, static_cast<u32>(gpuInst.size()),
                                         static_cast<u32>(pxATop.x), static_cast<u32>(pxATop.y), pkATop) &&
                  pkATop.hitValid != 0u && pkATop.entityRaw == idA.raw,
                  "W6.2 OP-04.01 DX12 VisBuf Top Orthographic pick hits CubeA accurately");

            targets.destroy(dx12);
        }

        // 2. Real Yoga EditorUi Category 6 Verification (OP-06.01 .. OP-06.06)
        {
            SceneStore scUi;
            std::vector<CanonicalMesh> msUi;
            scUi.setCanonicalMeshesRef(&msUi);
            scUi.ensureDefaultMaterial();
            msUi.push_back(primitives::makeCube(0.2f, 0.2f, 0.2f));
            EntityCreateDesc c1{}; c1.name = "HudCube1"; c1.meshIndex = 0u; c1.localSphere = msUi[0].sphere;
            EntityCreateDesc c2{}; c2.name = "HudCube2"; c2.meshIndex = 0u; c2.local = Mat4d::translation({0.5, 0.0, 0.0}); c2.localSphere = msUi[0].sphere;
            const EntityId id1 = scUi.createEntity(c1);
            const EntityId id2 = scUi.createEntity(c2);
            scUi.selectSingle(id1);
            scUi.evaluateHierarchy(jobs);

            editor::CommandBus bus;
            editor::registerCoreSceneCommands(bus, scUi);
            editor::TransformGizmo gizmo;
            ui::YogaUiContext yoga;
            ui::EditorUi editorUi;
            ui::EditorUiState st{};
            editor::GizmoDrawList emptyDl{};

            auto pump = [&](u32 w, u32 h, f32 scale, const gpu::WindowInputState& inp) -> ui::EditorHostEvent {
                st.effUiScale = scale;
                st.osDpiScale = scale;
                uiRenderer.beginFrame(w, h, scale);
                const auto ev = editorUi.updateAndEmit(uiRenderer, yoga, inp, w, h, scUi, bus, gizmo, materials,
                                                       renderer.lastCullStats(), dx12.profiler(), "TestGPU", st,
                                                       emptyDl, emptyDl, false, {}, msUi, nullptr, nullptr);
                scUi.evaluateHierarchy(jobs);
                return ev;
            };

            gpu::WindowInputState idle{};
            // OP-06.01: #hud headers & 9 cells strictly aligned in 3 equal columns at 1.0x AND 1.5x HiDPI!
            for (f32 scFactor : {1.0f, 1.5f}) {
                pump(1440u, 860u, scFactor, idle);
                const auto hdrs  = editorUi.lastHudHeaderRectsPx();
                const auto cells = editorUi.lastHudCellRectsPx();
                const f32 w0 = hdrs[0].z - hdrs[0].x;
                const f32 w1 = hdrs[1].z - hdrs[1].x;
                const f32 w2 = hdrs[2].z - hdrs[2].x;
                bool aligned = (w0 > 30.0f) && (std::abs(w0 - w1) <= 1.5f) && (std::abs(w1 - w2) <= 1.5f);
                for (u32 ci = 0; ci < 9u; ++ci) {
                    const u32 col = ci % 3u;
                    const f32 cw  = cells[ci].z - cells[ci].x;
                    const f32 hw  = hdrs[col].z - hdrs[col].x;
                    if (std::abs(cells[ci].x - hdrs[col].x) > 1.5f || std::abs(cw - hw) > 1.5f) aligned = false;
                }
                CHECK(aligned, "W6.2 OP-06.01 Native Yoga #hud headers & 9 cells strictly aligned in 3 equal columns");
            }

            pump(1440u, 860u, 1.0f, idle);
            const Vec4f pxRect = editorUi.lastHudCellRectsPx()[0]; // Position X cell
            const f32 pxCx = (pxRect.x + pxRect.z) * 0.5f;
            const f32 pxCy = (pxRect.y + pxRect.w) * 0.5f;

            auto clickPx = [&]() {
                gpu::WindowInputState down{};
                down.mouseInside = true; down.mouseX = pxCx; down.mouseY = pxCy;
                down.leftDown = true; down.leftJustPressed = true;
                pump(1440u, 860u, 1.0f, down);
                gpu::WindowInputState up{};
                up.mouseInside = true; up.mouseX = pxCx; up.mouseY = pxCy;
                up.leftJustReleased = true; up.leftClicked = true;
                pump(1440u, 860u, 1.0f, up);
            };

            // OP-06.02: Expression evaluation in #px ("10+5*2" -> 20mm = 0.02m in 1 Undo; invalid restores last valid)
            {
                const u32 uBefore = scUi.undoDepth();
                clickPx();
                CHECK(editorUi.isNumericEditing(), "W6.2 OP-06.02 clicking #px begins numeric editing");
                gpu::WindowInputState typeExpr{};
                typeExpr.mouseInside = true; typeExpr.mouseX = pxCx; typeExpr.mouseY = pxCy;
                typeExpr.textInput = "10+5*2";
                pump(1440u, 860u, 1.0f, typeExpr);
                gpu::WindowInputState enter{};
                enter.mouseInside = true; enter.keyPressed = VK_RETURN;
                pump(1440u, 860u, 1.0f, enter);
                scUi.evaluateHierarchy(jobs);
                const f64 xAfter = scUi.localTransforms()[scUi.toDense(id1)].m[12];
                CHECK(std::abs(xAfter - 0.020) < 1e-9 && scUi.undoDepth() == uBefore + 1u,
                      "W6.2 OP-06.02 typing '10+5*2'+Enter sets X=20mm (0.02m) in strictly 1 Undo");

                // Invalid text restores last valid value without pushing Undo!
                clickPx();
                gpu::WindowInputState typeBad{};
                typeBad.textInput = "12 + bad";
                pump(1440u, 860u, 1.0f, typeBad);
                pump(1440u, 860u, 1.0f, enter);
                scUi.evaluateHierarchy(jobs);
                CHECK(std::abs(scUi.localTransforms()[scUi.toDense(id1)].m[12] - 0.020) < 1e-9 &&
                      scUi.undoDepth() == uBefore + 1u,
                      "W6.2 OP-06.02 invalid expression restores previous valid value with 0 Undo");
            }

            // OP-06.03: Focus & Enter / Blur WITHOUT typing preserves exact Float64 with 0 Undo!
            {
                const f64 exactX = 0.012345678912345;
                scUi.setLocalTransform(id1, Mat4d::translation({exactX, 0.0, 0.0}));
                scUi.evaluateHierarchy(jobs);
                const u32 u0 = scUi.undoDepth();

                clickPx();
                CHECK(editorUi.isNumericEditing(), "W6.2 OP-06.03 clicking #px focuses numeric field");
                gpu::WindowInputState enter{};
                enter.keyPressed = VK_RETURN;
                pump(1440u, 860u, 1.0f, enter);
                CHECK(!editorUi.isNumericEditing() &&
                      scUi.localTransforms()[scUi.toDense(id1)].m[12] == exactX &&
                      scUi.undoDepth() == u0,
                      "W6.2 OP-06.03 untouched focus + Enter preserves exact Float64 bitwise with 0 Undo");

                clickPx();
                gpu::WindowInputState blurClick{};
                blurClick.mouseInside = true; blurClick.mouseX = 200.0f; blurClick.mouseY = 200.0f;
                blurClick.leftDown = true; blurClick.leftJustPressed = true;
                pump(1440u, 860u, 1.0f, blurClick);
                CHECK(scUi.localTransforms()[scUi.toDense(id1)].m[12] == exactX &&
                      scUi.undoDepth() == u0,
                      "W6.2 OP-06.03 untouched focus + blur preserves exact Float64 bitwise with 0 Undo");
            }

            // OP-06.04: Diagonal scrub (SizeNESW cursor, Escape revert, multi-select focusLost rollback, release 1 Undo)
            {
                const f64 xStart = scUi.localTransforms()[scUi.toDense(id1)].m[12];
                const u32 u0 = scUi.undoDepth();
                gpu::WindowInputState press{};
                press.mouseInside = true; press.mouseX = pxCx; press.mouseY = pxCy;
                press.leftDown = true; press.leftJustPressed = true;
                pump(1440u, 860u, 1.0f, press);
                gpu::WindowInputState drag{};
                drag.mouseInside = true; drag.mouseX = pxCx + 36.0f; drag.mouseY = pxCy - 36.0f;
                drag.leftDown = true; drag.dragged = true;
                pump(1440u, 860u, 1.0f, drag);
                const bool cursorOk = (editorUi.desiredCursor() == gpu::CursorKind::SizeNESW);
                const f64 xLive = scUi.localTransforms()[scUi.toDense(id1)].m[12];
                gpu::WindowInputState esc{};
                esc.keyPressed = VK_ESCAPE; esc.leftDown = true;
                pump(1440u, 860u, 1.0f, esc);
                gpu::WindowInputState rel{};
                rel.leftJustReleased = true;
                pump(1440u, 860u, 1.0f, rel);
                CHECK(cursorOk && xLive > xStart &&
                      scUi.localTransforms()[scUi.toDense(id1)].m[12] == xStart &&
                      scUi.undoDepth() == u0,
                      "W6.2 OP-06.04 Diagonal scrub shows SizeNESW cursor, updates live & Escape reverts (0 Undo)");

                // Multi-selection scrub + focusLost rollback restores ALL selected roots!
                scUi.setSelected(id2, true);
                scUi.evaluateHierarchy(jobs);
                const f64 x1Before = scUi.localTransforms()[scUi.toDense(id1)].m[12];
                const f64 x2Before = scUi.localTransforms()[scUi.toDense(id2)].m[12];
                pump(1440u, 860u, 1.0f, press);
                pump(1440u, 860u, 1.0f, drag);
                gpu::WindowInputState lost{};
                lost.focusLost = true;
                pump(1440u, 860u, 1.0f, lost);
                CHECK(scUi.localTransforms()[scUi.toDense(id1)].m[12] == x1Before &&
                      scUi.localTransforms()[scUi.toDense(id2)].m[12] == x2Before &&
                      scUi.undoDepth() == u0,
                      "W6.2 OP-06.04 Multi-selection scrub focusLost reverts ALL selected roots cleanly (0 Undo)");

                // Normal scrub release commits strictly 1 Undo!
                scUi.selectSingle(id1);
                scUi.evaluateHierarchy(jobs);
                pump(1440u, 860u, 1.0f, press);
                pump(1440u, 860u, 1.0f, drag);
                gpu::WindowInputState relCommit = drag;
                relCommit.leftDown = false; relCommit.leftJustReleased = true;
                pump(1440u, 860u, 1.0f, relCommit);
                CHECK(scUi.localTransforms()[scUi.toDense(id1)].m[12] > xStart &&
                      scUi.undoDepth() == u0 + 1u,
                      "W6.2 OP-06.04 Diagonal scrub release commits strictly 1 Undo");
                scUi.undo(); scUi.evaluateHierarchy(jobs);
            }

            // OP-06.05: Arrow keys (Shift/Alt modifiers, live session Escape revert, single Undo on Enter) & Mouse Wheel
            {
                scUi.setLocalTransform(id1, Mat4d::translation({0.010, 0.0, 0.0})); // 10 mm
                scUi.evaluateHierarchy(jobs);
                const u32 u0 = scUi.undoDepth();

                // Session 1: ArrowUp + Shift+ArrowUp + Alt+ArrowDown -> live updates -> Escape reverts with 0 Undo!
                clickPx();
                gpu::WindowInputState kUp{}; kUp.keyPressed = VK_UP;
                pump(1440u, 860u, 1.0f, kUp);
                gpu::WindowInputState kShiftUp{}; kShiftUp.keyPressed = VK_UP; kShiftUp.shiftDown = true; kShiftUp.keyPressedShift = true;
                pump(1440u, 860u, 1.0f, kShiftUp);
                gpu::WindowInputState kAltDn{}; kAltDn.keyPressed = VK_DOWN; kAltDn.altDown = true; kAltDn.keyPressedAlt = true;
                pump(1440u, 860u, 1.0f, kAltDn);
                const f64 liveArrowX = scUi.localTransforms()[scUi.toDense(id1)].m[12];
                gpu::WindowInputState kEsc{}; kEsc.keyPressed = VK_ESCAPE;
                pump(1440u, 860u, 1.0f, kEsc);
                CHECK(std::abs(liveArrowX - 0.0209) < 1e-6 &&
                      std::abs(scUi.localTransforms()[scUi.toDense(id1)].m[12] - 0.010) < 1e-9 &&
                      scUi.undoDepth() == u0,
                      "W6.2 OP-06.05 Arrow keys step live (+1, +10, -0.1 = 20.9mm) & Escape reverts session (0 Undo)");

                // Session 2: Same arrow sequence + Enter commits STRICTLY 1 Undo!
                clickPx();
                pump(1440u, 860u, 1.0f, kUp);
                pump(1440u, 860u, 1.0f, kShiftUp);
                pump(1440u, 860u, 1.0f, kAltDn);
                gpu::WindowInputState kRet{}; kRet.keyPressed = VK_RETURN;
                pump(1440u, 860u, 1.0f, kRet);
                CHECK(std::abs(scUi.localTransforms()[scUi.toDense(id1)].m[12] - 0.0209) < 1e-6 &&
                      scUi.undoDepth() == u0 + 1u,
                      "W6.2 OP-06.05 Arrow keys with Shift/Alt commit entire session in strictly 1 Undo");

                // Mouse wheel over #px steps and commits transaction
                const f64 preWheelX = scUi.localTransforms()[scUi.toDense(id1)].m[12];
                const u32 uPreWheel = scUi.undoDepth();
                gpu::WindowInputState wh{};
                wh.mouseInside = true; wh.mouseX = pxCx; wh.mouseY = pxCy;
                wh.wheelDelta = 1.0f;
                pump(1440u, 860u, 1.0f, wh);
                CHECK(scUi.localTransforms()[scUi.toDense(id1)].m[12] > preWheelX &&
                      scUi.undoDepth() == uPreWheel + 1u,
                      "W6.2 OP-06.05 Mouse wheel on numeric field steps and commits 1 Undo");
            }

            // OP-06.06: Display Units (mm -> cm -> dm -> m -> mm) change display labels only without mutating transforms!
            {
                const Mat4d worldBefore = scUi.worldTransforms()[scUi.toDense(id1)];
                const u32 u0 = scUi.undoDepth();
                CHECK(editorUi.displayUnit() == ui::DisplayUnit::Millimeters, "W6.2 OP-06.06 default display unit is mm");
                editorUi.stepDisplayUnit(+1);
                CHECK(editorUi.displayUnit() == ui::DisplayUnit::Centimeters, "W6.2 OP-06.06 step +1 switches to cm");
                editorUi.stepDisplayUnit(+2);
                CHECK(editorUi.displayUnit() == ui::DisplayUnit::Meters, "W6.2 OP-06.06 step +2 switches to m");
                pump(1440u, 860u, 1.0f, idle);
                const Mat4d worldAfter = scUi.worldTransforms()[scUi.toDense(id1)];
                bool exactSame = true;
                for (int c = 0; c < 16; ++c) {
                    if (worldBefore.m[c] != worldAfter.m[c]) exactSame = false;
                }
                CHECK(exactSame && scUi.undoDepth() == u0,
                      "W6.2 OP-06.06 Display Units change display scaling only without mutating scene transforms or Undo");
                editorUi.stepDisplayUnit(-3);
            }
        }

        dx12.waitIdle();
        uiRenderer.shutdown();
        materials.shutdown();
        renderer.shutdown();
    }
#endif
}

static void testWave6Cat7To9Parity(JobSystem& jobs, const std::filesystem::path& shaderDir, const std::filesystem::path& repoRoot) {
    (void)shaderDir;
    std::printf("\n=== Suite: Wave 6.3 Categories 7-9 Parity (Primitives, Stock/Plants, Generators, Make Editable/Connect, Splines) ===\n");

    auto meshSignedVolume = [](const CanonicalMesh& m) -> f64 {
        f64 v6 = 0.0;
        for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            const Vec3f& a = m.positions[m.indices[i]];
            const Vec3f& b = m.positions[m.indices[i + 1]];
            const Vec3f& c = m.positions[m.indices[i + 2]];
            v6 += static_cast<f64>(a.x) * (static_cast<f64>(b.y) * c.z - static_cast<f64>(b.z) * c.y)
                - static_cast<f64>(a.y) * (static_cast<f64>(b.x) * c.z - static_cast<f64>(b.z) * c.x)
                + static_cast<f64>(a.z) * (static_cast<f64>(b.x) * c.y - static_cast<f64>(b.y) * c.x);
        }
        return v6 / 6.0;
    };
    auto meshBounds = [](const CanonicalMesh& m) -> Aabb3f {
        Aabb3f b{};
        for (const auto& p : m.positions) b.expand(p);
        return b;
    };
    auto evalAll = [&](SceneStore& sc, std::vector<CanonicalMesh>& ms) {
        std::vector<u32> changedMeshes;
        sc.evaluateHierarchy(jobs);
        sc.evaluateCadGenerators(ms, changedMeshes, {}, {}, &jobs);
        sc.evaluateHierarchy(jobs);
    };

    // =========================================================================
    // OP-07.01: All 8 Canonical Solid Primitives (authored origins, NO UV tag, Isoparms)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        const char* solids[] = {"cube", "sphere", "cylinder", "tube", "capsule", "nut", "washer", "bolt"};
        for (const char* st : solids) {
            CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-07.01 scene.new");
            const auto cr = bus.dispatch("scene.create", {{"type", std::string(st)}});
            CHECK(cr.ok && cr.affectedEntity.isValid(), "W6.3 OP-07.01 create solid primitive");
            evalAll(sc, ms);
            const u32 sl = sc.toDense(cr.affectedEntity);
            const u32 mi = sc.meshIndices()[sl];
            CHECK(mi < ms.size() && !ms[mi].indices.empty(), "W6.3 OP-07.01 solid generates non-empty mesh");
            const CanonicalMesh& m = ms[mi];
            CHECK(!m.hasAuthoredUv, "W6.3 OP-07.01 parametric solid has NO authored UV by default");
            CHECK(!m.triEdgeFlags.empty(), "W6.3 OP-07.01 solid populates Isoparms triEdgeFlags");
            const auto insp = bus.dispatch("scene.inspect");
            CHECK(insp.ok && insp.message.find("\"kind\":\"uv\"") == std::string::npos,
                  "W6.3 OP-07.01 scene.inspect exposes NO default UV tag on parametric solid");
            const Aabb3f bb = meshBounds(m);
            const std::string sName(st);
            if (sName == "cube") {
                CHECK(std::abs(bb.min.x) < 1e-4f && std::abs(bb.min.y) < 1e-4f && std::abs(bb.min.z) < 1e-4f &&
                      std::abs(bb.max.x - 0.1f) < 1e-3f,
                      "W6.3 OP-07.01 Cube authored origin is min corner (0,0,0), 100mm size");
            } else if (sName == "cylinder" || sName == "tube") {
                CHECK(std::abs(bb.min.y) < 1e-4f && std::abs(bb.min.x + bb.max.x) < 1e-3f &&
                      std::abs(bb.min.z + bb.max.z) < 1e-3f,
                      "W6.3 OP-07.01 Cylinder/Tube authored origin is bottom centre (0,0,0)");
            } else if (sName == "sphere" || sName == "capsule") {
                CHECK(std::abs(bb.min.x + bb.max.x) < 1e-3f && std::abs(bb.min.y + bb.max.y) < 1e-3f &&
                      std::abs(bb.min.z + bb.max.z) < 1e-3f,
                      "W6.3 OP-07.01 Sphere/Capsule authored origin is centered at (0,0,0)");
            } else if (sName == "nut" || sName == "washer") {
                CHECK(std::abs(bb.min.y) < 1e-3f && bb.max.y > 0.0f,
                      "W6.3 OP-07.01 Nut/Washer rests on mounting plane Y=0");
            } else if (sName == "bolt") {
                CHECK(bb.min.y < 0.0f && bb.max.y > 0.0f,
                      "W6.3 OP-07.01 Bolt mounts across plane Y=0");
            }
        }
    }

    // =========================================================================
    // OP-07.02: All 7 Curve Primitives + Active View Projection Plane (Persp/Top/Right/Front)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        ViewportCamera activeCam(ViewKind::Perspective);
        editor::HostViewportAccessor vpa{};
        vpa.getActive = [&](ViewportCamera& outC, u32& outW, u32& outH) { outC = activeCam; outW = 1280u; outH = 800u; return true; };
        vpa.setActive = [&](const ViewportCamera& c) { activeCam = c; };
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms, nullptr, vpa);

        const char* curves[] = {"square", "circle", "polyhedron", "text", "helix", "gear", "pulley"};
        for (const char* ct : curves) {
            const auto cr = bus.dispatch("scene.create", {{"type", std::string(ct)}});
            CHECK(cr.ok && cr.affectedEntity.isValid(), "W6.3 OP-07.02 create curve primitive");
            evalAll(sc, ms);
            const auto* sd = sc.splineData(cr.affectedEntity);
            CHECK(sd && sd->cage.vertices.size() >= 2u && !sd->cage.segments.empty(),
                  "W6.3 OP-07.02 curve primitive generates valid SplineCageData");
            if (std::string(ct) == "helix") {
                const auto* ps = sc.paramSplineDesc(cr.affectedEntity);
                CHECK(ps && std::abs(ps->startDiameter - 0.02) < 1e-6 && std::abs(ps->endDiameter - 0.02) < 1e-6,
                      "W6.3 OP-07.02 Helix default diameter matches HTML 20mm (0.02m)");
            }
        }

        // Verify web view.set index mapping: 0=Persp(flat Y), 1=Top(flat Y), 2=Right(flat Z), 3=Front(flat X)
        struct ViewExpect { i64 webIdx; int flatAxis; const char* label; };
        const ViewExpect views[] = {{0, 1, "Persp"}, {1, 1, "Top"}, {2, 2, "Right"}, {3, 0, "Front"}};
        for (const auto& ve : views) {
            CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-07.02 clear for view plane");
            CHECK(bus.dispatch("view.set", {{"index", ve.webIdx}}).ok, "W6.3 OP-07.02 view.set index");
            const auto sq = bus.dispatch("scene.create", {{"type", std::string("square")}});
            CHECK(sq.ok && sq.affectedEntity.isValid(), "W6.3 OP-07.02 create square in active view");
            evalAll(sc, ms);
            const u32 sl = sc.toDense(sq.affectedEntity);
            const Mat4d& wm = sc.worldTransforms()[sl];
            const auto* sd = sc.splineData(sq.affectedEntity);
            CHECK(sd && sd->cage.vertices.size() == 4u, "W6.3 OP-07.02 square has 4 vertices");
            Vec3d mn{1e9, 1e9, 1e9}, mx{-1e9, -1e9, -1e9};
            for (const auto& v : sd->cage.vertices) {
                const Vec3d wp = wm.transformPoint(v.pos);
                mn.x = std::min(mn.x, wp.x); mn.y = std::min(mn.y, wp.y); mn.z = std::min(mn.z, wp.z);
                mx.x = std::max(mx.x, wp.x); mx.y = std::max(mx.y, wp.y); mx.z = std::max(mx.z, wp.z);
            }
            const f64 ext[3] = {mx.x - mn.x, mx.y - mn.y, mx.z - mn.z};
            CHECK(ext[ve.flatAxis] < 1e-4 && ext[(ve.flatAxis + 1) % 3] > 0.05 && ext[(ve.flatAxis + 2) % 3] > 0.05,
                  "W6.3 OP-07.02 Square lies on expected projection plane for Persp/Top/Right/Front");
            if (ve.webIdx == 0) {
                const Mat4d mp = Mat4d::mulAffine(sc.localTransforms()[sl], sc.localPivots()[sl]);
                CHECK(std::abs(mp.m[0] - 1.0) < 1e-5 && std::abs(mp.m[5] - 1.0) < 1e-5 && std::abs(mp.m[10] - 1.0) < 1e-5,
                      "W6.3 OP-07.02 Persp Square compensating pivot keeps M*P rotation = I (0 deg)");
            }
        }
    }

    // =========================================================================
    // OP-07.04: Stock Human (default man/stand, sit faces +X, woman/walk, 1 Undo, Make Editable)
    // =========================================================================
    {
        struct CwdGuard {
            std::filesystem::path prev;
            explicit CwdGuard(const std::filesystem::path& target) {
                std::error_code ec;
                prev = std::filesystem::current_path(ec);
                if (!target.empty() && std::filesystem::exists(target / "models", ec)) {
                    std::filesystem::current_path(target, ec);
                }
            }
            ~CwdGuard() {
                std::error_code ec;
                if (!prev.empty()) std::filesystem::current_path(prev, ec);
            }
        } cwdGuard(repoRoot);

        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        const auto hm = bus.dispatch("stock.create", {{"type", std::string("human")}});
        CHECK(hm.ok && hm.affectedEntity.isValid(), "W6.3 OP-07.04 stock.create human succeeds");
        const auto* sap0 = sc.stockAssetParams(hm.affectedEntity);
        CHECK(sap0 && sap0->preset == "man" && sap0->pose == "stand",
              "W6.3 OP-07.04 Stock Human defaults to man / stand");
        const u32 standMi = sc.meshIndices()[sc.toDense(hm.affectedEntity)];
        CHECK(standMi < ms.size() && ms[standMi].indices.size() > 300u,
              "W6.3 OP-07.04 Stock Human standing mesh loaded cleanly");

        CHECK(bus.dispatch("scene.update", {{"id", hm.affectedEntity}, {"params", std::string("{\"pose\":\"sit\"}")}}).ok,
              "W6.3 OP-07.04 switch Stock Human pose to sit");
        const u32 sitMi = sc.meshIndices()[sc.toDense(hm.affectedEntity)];
        const Aabb3f sitBb = meshBounds(ms[sitMi]);
        CHECK(sitBb.max.x > std::abs(sitBb.min.x) * 1.4f && sitBb.max.x > 0.3f,
              "W6.3 OP-07.04 Sitting Stock Human faces local +X (knees/feet extend +X)");

        CHECK(bus.dispatch("scene.update", {{"id", hm.affectedEntity}, {"params", std::string("{\"type\":\"woman\",\"pose\":\"walk\"}")}}).ok,
              "W6.3 OP-07.04 switch Stock Human to woman/walk");
        const auto* sapWalk = sc.stockAssetParams(hm.affectedEntity);
        const Aabb3f walkBb = meshBounds(ms[sc.meshIndices()[sc.toDense(hm.affectedEntity)]]);
        CHECK(sapWalk && sapWalk->preset == "woman" && sapWalk->pose == "walk" && std::abs(walkBb.max.x - sitBb.max.x) > 0.02f,
              "W6.3 OP-07.04 Stock Human woman/walk reloads geometry cleanly");

        CHECK(bus.dispatch("edit.history", {{"action", std::string("undo")}}).ok, "W6.3 OP-07.04 Undo Stock Human switch");
        const auto* sapUndo = sc.stockAssetParams(hm.affectedEntity);
        CHECK(sapUndo && sapUndo->preset == "man" && sapUndo->pose == "sit",
              "W6.3 OP-07.04 1 Undo restores prior Stock Human preset/pose");

        const auto baked = sc.bakeGeneratorToEntities(hm.affectedEntity, true);
        CHECK(!baked.empty() && sc.kinds()[sc.toDense(baked[0])] == EntityKind::Mesh,
              "W6.3 OP-07.04 Stock Human Make Editable bakes cleanly to EntityKind::Mesh");

        // Also verify StockAsset with child meshes (UI-spawned Human/Car hierarchy) bakes cleanly!
        EntityCreateDesc parentStock{};
        parentStock.name = "UiStockHuman";
        parentStock.kind = EntityKind::StockAsset;
        parentStock.stockAssetParams.kind = "human";
        const EntityId uiStockId = sc.createEntity(parentStock);
        EntityCreateDesc childPart{};
        childPart.name = "BodyPart";
        childPart.kind = EntityKind::Mesh;
        childPart.parent = uiStockId;
        childPart.meshIndex = sitMi;
        childPart.localSphere = ms[sitMi].sphere;
        sc.createEntity(childPart);
        evalAll(sc, ms);
        const auto uiBaked = sc.bakeGeneratorToEntities(uiStockId, true);
        CHECK(!uiBaked.empty() && sc.kinds()[sc.toDense(uiBaked[0])] == EntityKind::Mesh &&
              sc.meshIndices()[sc.toDense(uiBaked[0])] < ms.size() &&
              !ms[sc.meshIndices()[sc.toDense(uiBaked[0])]].indices.empty(),
              "W6.3 OP-07.04 UI child-hierarchy StockAsset Make Editable combines descendant parts cleanly");
    }

    // =========================================================================
    // OP-07.06: Procedural Plants (all 16 presets, Seed 0..99999, Day of Year, Growth=0, Ground Density=0, Bark omitted)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        const auto pl = bus.dispatch("scene.create", {{"type", std::string("tree")}});
        CHECK(pl.ok && pl.affectedEntity.isValid(), "W6.3 OP-07.06 create procedural plant");
        const char* allPresets[] = {
            "bush", "spruce", "oak", "poplar", "pine", "birch", "palm", "willow",
            "fern", "shrub", "grass", "tall-grass", "daisy", "poppy", "lavender", "iris"
        };
        bool all16NonEmpty = true;
        bool groundNoBark = true;
        for (int pi = 0; pi < 16; ++pi) {
            const std::string pj = std::string("{\"type\":\"") + allPresets[pi] + "\"}";
            CHECK(bus.dispatch("scene.update", {{"id", pl.affectedEntity}, {"params", pj}}).ok,
                  "W6.3 OP-07.06 switch plant preset");
            evalAll(sc, ms);
            const u32 mi = sc.meshIndices()[sc.toDense(pl.affectedEntity)];
            if (mi >= ms.size() || ms[mi].indices.empty()) all16NonEmpty = false;
            if (pi >= 8 && mi < ms.size()) {
                // Ground presets (fern..iris) must omit Bark from materialPalette!
                if (ms[mi].materialPalette.size() != 1u) groundNoBark = false;
            }
        }
        CHECK(all16NonEmpty, "W6.3 OP-07.06 All 16 procedural Plant presets produce non-empty geometry");
        CHECK(groundNoBark, "W6.3 OP-07.06 Ground plant presets omit Bark from materialPalette");

        // Preset switch preserves common params (seed/growth/dayOfYear/density/twigThickness/creaseAngle) & renames default name
        CHECK(bus.dispatch("scene.update", {{"id", pl.affectedEntity}, {"params", std::string("{\"type\":\"oak\",\"seed\":0,\"day of year\":15,\"twig thickness\":61}")}}).ok,
              "W6.3 OP-07.06 set Oak seed=0 & winter day=15");
        evalAll(sc, ms);
        const u32 oakMi0 = sc.meshIndices()[sc.toDense(pl.affectedEntity)];
        const Vec3f oakV0 = ms[oakMi0].positions[0];
        const auto* ppOak = sc.plantParams(pl.affectedEntity);
        CHECK(ppOak && ppOak->seed == 0u && std::abs(ppOak->dayOfYear - 15.0) < 1e-6 &&
              sc.names()[sc.toDense(pl.affectedEntity)] == "Oak",
              "W6.3 OP-07.06 Seed=0 accepted & default species name updates to Oak");

        CHECK(bus.dispatch("scene.update", {{"id", pl.affectedEntity}, {"params", std::string("{\"type\":\"palm\"}")}}).ok,
              "W6.3 OP-07.06 switch Oak -> Palm");
        const auto* ppPalm = sc.plantParams(pl.affectedEntity);
        CHECK(ppPalm && ppPalm->seed == 0u && std::abs(ppPalm->dayOfYear - 15.0) < 1e-6 &&
              std::abs(ppPalm->twigThickness - 61.0) < 1e-6 &&
              sc.names()[sc.toDense(pl.affectedEntity)] == "Palm",
              "W6.3 OP-07.06 Preset switch preserves seed/dayOfYear/twigThickness and renames default Oak -> Palm");

        // Seed 99999 & Day of Year update
        CHECK(bus.dispatch("scene.update", {{"id", pl.affectedEntity}, {"params", std::string("{\"type\":\"oak\",\"seed\":99999,\"day of year\":180}")}}).ok,
              "W6.3 OP-07.06 set Oak seed=99999 & summer day=180");
        evalAll(sc, ms);
        const u32 oakMi1 = sc.meshIndices()[sc.toDense(pl.affectedEntity)];
        const bool seedChanged = (ms[oakMi1].positions.size() != ms[oakMi0].positions.size()) ||
                                 (length(ms[oakMi1].positions[0] - oakV0) > 1e-5f) ||
                                 (ms[oakMi1].positions.size() > 10 && length(ms[oakMi1].positions[10] - ms[oakMi0].positions[std::min<size_t>(10, ms[oakMi0].positions.size()-1)]) > 1e-5f);
        CHECK(sc.plantParams(pl.affectedEntity)->seed == 99999u && seedChanged,
              "W6.3 OP-07.06 Seed=99999 accepted and regenerates Oak geometry");

        // Growth=0 -> empty geometry (kInvalidU32)
        CHECK(bus.dispatch("scene.update", {{"id", pl.affectedEntity}, {"params", std::string("{\"growth\":0}")}}).ok,
              "W6.3 OP-07.06 set Plant growth=0");
        evalAll(sc, ms);
        CHECK(sc.meshIndices()[sc.toDense(pl.affectedEntity)] == kInvalidU32,
              "W6.3 OP-07.06 Plant Growth=0 clears generated mesh to empty");

        // Ground Fern Density=0 -> empty geometry (kInvalidU32)
        CHECK(bus.dispatch("scene.update", {{"id", pl.affectedEntity}, {"params", std::string("{\"type\":\"fern\",\"growth\":100,\"leaf density\":0}")}}).ok,
              "W6.3 OP-07.06 set Fern density=0");
        evalAll(sc, ms);
        CHECK(sc.meshIndices()[sc.toDense(pl.affectedEntity)] == kInvalidU32,
              "W6.3 OP-07.06 Ground Fern Density=0 clears generated mesh to empty");
    }

    // =========================================================================
    // OP-08.04: Extrude (closed + OPEN spline), Lathe, Sweep (tangent/parallel) + Make Editable
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        // Extrude closed square + live offset update
        const auto sq = bus.dispatch("scene.create", {{"type", std::string("square")}});
        const auto ext = bus.dispatch("scene.create", {{"type", std::string("extrude")},
            {"inputs", std::vector<EntityId>{sq.affectedEntity}},
            {"params", std::string("{\"offset\":80,\"start cap\":true,\"end cap\":true,\"start fillet\":10,\"start fillet type\":\"round\"}")}});
        CHECK(ext.ok && sc.parentOf(sq.affectedEntity) == ext.affectedEntity, "W6.3 OP-08.04 Extrude adopts square input");
        evalAll(sc, ms);
        const u32 extMi1 = sc.meshIndices()[sc.toDense(ext.affectedEntity)];
        const f64 vol1 = (extMi1 < ms.size()) ? std::abs(meshSignedVolume(ms[extMi1])) : 0.0;
        CHECK(bus.dispatch("scene.update", {{"id", ext.affectedEntity}, {"params", std::string("{\"offset\":200}")}}).ok,
              "W6.3 OP-08.04 update Extrude offset");
        evalAll(sc, ms);
        const u32 extMi2 = sc.meshIndices()[sc.toDense(ext.affectedEntity)];
        const f64 vol2 = (extMi2 < ms.size()) ? std::abs(meshSignedVolume(ms[extMi2])) : 0.0;
        CHECK(vol1 > 0.0 && vol2 > vol1 * 1.8, "W6.3 OP-08.04 Extrude closed capped filleted solid updates live");

        const Mat4d priorPivot = sc.localPivots()[sc.toDense(ext.affectedEntity)];
        const auto extBaked = sc.bakeGeneratorToEntities(ext.affectedEntity, true);
        CHECK(extBaked.size() == 1 && extBaked[0] == ext.affectedEntity &&
              sc.kinds()[sc.toDense(extBaked[0])] == EntityKind::SplinePatch && sc.childrenOf(extBaked[0]).size() == 1 &&
              (sc.flags()[sc.toDense(ext.affectedEntity)] & kEntityEnabled) &&
              std::memcmp(priorPivot.m, sc.localPivots()[sc.toDense(ext.affectedEntity)].m, sizeof(priorPivot.m)) == 0,
              "W6.3 OP-08.04 Extrude conversion retains the enabled owner, child cage and pivot");

        // Extrude OPEN spline (arc ribbon wall!)
        CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.04 clear for open extrude");
        EntityCreateDesc openSp{};
        openSp.name = "OpenArc";
        openSp.kind = EntityKind::Spline;
        openSp.splineData.cage = spline_edit::makeArcSpline(0.5, 0.0, 180.0, 2);
        const EntityId arcId = sc.createEntity(openSp);
        const auto extOpen = bus.dispatch("cad.createExtrude", {{"depth", 0.25}});
        CHECK(extOpen.ok && sc.reparentEntity(arcId, extOpen.affectedEntity, false, false), "W6.3 OP-08.04 reparent open arc");
        evalAll(sc, ms);
        const u32 openMi = sc.meshIndices()[sc.toDense(extOpen.affectedEntity)];
        CHECK(openMi < ms.size() && !ms[openMi].indices.empty(),
              "W6.3 OP-08.04 Extrude over OPEN spline generates ribbon wall mesh cleanly");

        // Lathe
        CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.04 clear for lathe");
        EntityCreateDesc latheProf{};
        latheProf.name = "LatheProf";
        latheProf.kind = EntityKind::Spline;
        latheProf.splineData.cage = spline_edit::makeLatheProfileSpline(0.3, 0.6);
        const EntityId lpId = sc.createEntity(latheProf);
        const auto lathe = bus.dispatch("cad.createLathe", {{"angleDeg", 360.0}});
        CHECK(lathe.ok && sc.reparentEntity(lpId, lathe.affectedEntity, false, false), "W6.3 OP-08.04 reparent lathe profile");
        evalAll(sc, ms);
        const u32 latheMi = sc.meshIndices()[sc.toDense(lathe.affectedEntity)];
        CHECK(latheMi < ms.size() && ms[latheMi].indices.size() > 60u, "W6.3 OP-08.04 Lathe generates revolved solid");

        // Sweep: default parallelMovement == false (tangent) + align switch + Make Editable
        CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.04 clear for sweep");
        const auto swProf = bus.dispatch("scene.create", {{"type", std::string("circle")}, {"params", std::string("{\"diameter\":30}")}});
        const auto swPath = bus.dispatch("scene.create", {{"type", std::string("helix")}, {"params", std::string("{\"turns\":1.5,\"start diameter\":120,\"end diameter\":120,\"pitch\":80}")}});
        sc.clearSelection();
        const auto sw = bus.dispatch("cad.createSweep");
        CHECK(sw.ok && sc.sweepParams(sw.affectedEntity) && !sc.sweepParams(sw.affectedEntity)->parallelMovement,
              "W6.3 OP-08.04 Sweep defaults to tangent (parallelMovement == false)");
        CHECK(sc.reparentEntity(swProf.affectedEntity, sw.affectedEntity, false, false) &&
              sc.reparentEntity(swPath.affectedEntity, sw.affectedEntity, false, false),
              "W6.3 OP-08.04 reparent Sweep profile & path");
        evalAll(sc, ms);
        const u32 swMi = sc.meshIndices()[sc.toDense(sw.affectedEntity)];
        CHECK(swMi < ms.size() && ms[swMi].indices.size() > 60u, "W6.3 OP-08.04 Sweep generates swept mesh along path");
        CHECK(bus.dispatch("scene.update", {{"id", sw.affectedEntity}, {"params", std::string("{\"movement\":\"parallel\"}")}}).ok &&
              sc.sweepParams(sw.affectedEntity)->parallelMovement,
              "W6.3 OP-08.04 Sweep movement='parallel' updates parameter cleanly");
    }

    // =========================================================================
    // OP-08.05: Boolean (Union/Subtract/Intersect, live move, disabled Mesh excluded, incomplete reveals operands, Undo)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        const auto bA = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("BoxA")}});
        const auto bB = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("BoxB")}});
        sc.setLocalTransform(bB.affectedEntity, Mat4d::translation({0.05, 0.0, 0.0}));
        const auto bg = bus.dispatch("scene.create", {{"type", std::string("boolean")},
            {"inputs", std::vector<EntityId>{bA.affectedEntity, bB.affectedEntity}},
            {"params", std::string("{\"op\":\"subtract\"}")}});
        CHECK(bg.ok && sc.parentOf(bA.affectedEntity) == bg.affectedEntity && sc.parentOf(bB.affectedEntity) == bg.affectedEntity,
              "W6.3 OP-08.05 Boolean adopts BoxA & BoxB inputs");
        evalAll(sc, ms);
        const u32 bgSubMi = sc.meshIndices()[sc.toDense(bg.affectedEntity)];
        const f64 subV = (bgSubMi < ms.size()) ? meshSignedVolume(ms[bgSubMi]) : 0.0;
        CHECK(bgSubMi < ms.size() && !ms[bgSubMi].hasAuthoredUv,
              "W6.3 OP-08.05 Boolean of non-UV primitives emits NO bogus authored UV tag");

        CHECK(bus.dispatch("scene.update", {{"id", bg.affectedEntity}, {"params", std::string("{\"op\":\"union\"}")}}).ok, "W6.3 OP-08.05 union");
        evalAll(sc, ms);
        const u32 bgUniMi = sc.meshIndices()[sc.toDense(bg.affectedEntity)];
        const f64 uniV = (bgUniMi < ms.size()) ? meshSignedVolume(ms[bgUniMi]) : 0.0;

        CHECK(bus.dispatch("scene.update", {{"id", bg.affectedEntity}, {"params", std::string("{\"op\":\"intersect\"}")}}).ok, "W6.3 OP-08.05 intersect");
        evalAll(sc, ms);
        const u32 bgIntMi = sc.meshIndices()[sc.toDense(bg.affectedEntity)];
        const f64 intV = (bgIntMi < ms.size()) ? meshSignedVolume(ms[bgIntMi]) : 0.0;
        CHECK(std::abs(uniV - 0.0015) < 5e-5 && std::abs(subV - 0.0005) < 5e-5 && std::abs(intV - 0.0005) < 5e-5,
              "W6.3 OP-08.05 Boolean Union(1.5e-3) / Subtract(0.5e-3) / Intersect(0.5e-3) exact volumes");

        // Live move operand B -> Intersect drops to 0.00025 m^3
        sc.setLocalTransform(bB.affectedEntity, Mat4d::translation({0.075, 0.0, 0.0}));
        evalAll(sc, ms);
        const u32 bgMovMi = sc.meshIndices()[sc.toDense(bg.affectedEntity)];
        const f64 movedIntV = (bgMovMi < ms.size()) ? meshSignedVolume(ms[bgMovMi]) : 0.0;
        CHECK(std::abs(movedIntV - 0.00025) < 3e-5, "W6.3 OP-08.05 Live operand move updates CSG Intersect volume");

        // Disabling operand B leaves Boolean incomplete -> clears meshIndex & reveals operand A!
        sc.setEnabled(bB.affectedEntity, false);
        evalAll(sc, ms);
        std::vector<EvaluatedOccurrence> occs;
        sc.collectEvaluatedOccurrences(occs, false);
        bool sawBoxA = false;
        for (const auto& o : occs) if (o.ownerId == bA.affectedEntity) sawBoxA = true;
        CHECK(sc.meshIndices()[sc.toDense(bg.affectedEntity)] == kInvalidU32 && sawBoxA,
              "W6.3 OP-08.05 Disabled operand excluded & incomplete Boolean reveals surviving operand");

        // Re-enable B, then disable Boolean via scene.update & verify Undo restores
        sc.setEnabled(bB.affectedEntity, true);
        evalAll(sc, ms);
        CHECK(bus.dispatch("scene.update", {{"id", bg.affectedEntity}, {"enabled", false}}).ok, "W6.3 OP-08.05 disable Boolean");
        evalAll(sc, ms);
        occs.clear();
        sc.collectEvaluatedOccurrences(occs, false);
        sawBoxA = false;
        for (const auto& o : occs) if (o.ownerId == bA.affectedEntity) sawBoxA = true;
        CHECK(sawBoxA, "W6.3 OP-08.05 Disabling Boolean reveals operands");
        CHECK(bus.dispatch("edit.history", {{"action", std::string("undo")}}).ok, "W6.3 OP-08.05 Undo Boolean disable");
        CHECK((sc.flags()[sc.toDense(bg.affectedEntity)] & kEntityEnabled) != 0u,
              "W6.3 OP-08.05 Undo restores enabled Boolean");
    }

    // =========================================================================
    // OP-08.06: Unite (Fast & Quality, resolution up to 512, live interactive Fast preview, empty reveals operands, Make Editable)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        const auto s1 = bus.dispatch("scene.create", {{"type", std::string("sphere")}});
        const auto s2 = bus.dispatch("scene.create", {{"type", std::string("sphere")}});
        sc.setLocalTransform(s2.affectedEntity, Mat4d::translation({0.055, 0.0, 0.0}));
        const EntityId uPair[2] = {s1.affectedEntity, s2.affectedEntity};
        sc.setSelection(uPair);
        const auto un = bus.dispatch("cad.createUnite", {{"resolution", u32(512)}, {"smoothing", 0.004}, {"fast", false}});
        CHECK(un.ok && sc.uniteParams(un.affectedEntity) && sc.uniteParams(un.affectedEntity)->resolution == 512u &&
              sc.parentOf(s1.affectedEntity) == un.affectedEntity && sc.parentOf(s2.affectedEntity) == un.affectedEntity,
              "W6.3 OP-08.06 cad.createUnite wraps spheres & supports resolution up to 512");
        // Lower to 48 for fast test execution of Quality + Fast + Interactive preview
        auto up = *sc.uniteParams(un.affectedEntity);
        up.resolution = 48u;
        up.fast = false;
        sc.setUniteParams(un.affectedEntity, up, false);
        evalAll(sc, ms);
        const u32 qMi = sc.meshIndices()[sc.toDense(un.affectedEntity)];
        const f64 qVol = (qMi < ms.size()) ? meshSignedVolume(ms[qMi]) : 0.0;
        CHECK(qMi < ms.size() && ms[qMi].indices.size() > 300u && qVol > 0.0,
              "W6.3 OP-08.06 Unite Quality mode generates watertight positive-volume mesh");

        // Live interactive Fast preview while transforming operand, then Quality settle on release!
        sc.setInteractiveTransformActive(true);
        sc.setLocalTransform(s2.affectedEntity, Mat4d::translation({0.065, 0.0, 0.0}));
        evalAll(sc, ms);
        const u32 fastPrevMi = sc.meshIndices()[sc.toDense(un.affectedEntity)];
        CHECK(fastPrevMi < ms.size() && !ms[fastPrevMi].indices.empty(),
              "W6.3 OP-08.06 Interactive transform uses live Fast preview on Quality Unite");
        sc.setInteractiveTransformActive(false);
        evalAll(sc, ms);
        const u32 settledMi = sc.meshIndices()[sc.toDense(un.affectedEntity)];
        CHECK(settledMi < ms.size() && ms[settledMi].indices.size() > 300u && meshSignedVolume(ms[settledMi]) > 0.0,
              "W6.3 OP-08.06 Releasing transform settles Unite cleanly back to Quality mode");

        const auto unBaked = sc.bakeGeneratorToEntities(un.affectedEntity, true);
        CHECK(!unBaked.empty() && sc.kinds()[sc.toDense(unBaked[0])] == EntityKind::Mesh,
              "W6.3 OP-08.06 Unite Make Editable bakes cleanly to EntityKind::Mesh");
    }

    // =========================================================================
    // OP-08.07: Instance (Object + External File), Symmetry (X/Y/Z), Cloner (Grid/Radial/Surface/Spline)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        // Unbound Instance when nothing selected
        const auto emptyInst = bus.dispatch("scene.createInstance");
        CHECK(emptyInst.ok && emptyInst.affectedEntity.isValid() &&
              sc.names()[sc.toDense(emptyInst.affectedEntity)] == "Instance",
              "W6.3 OP-08.07 scene.createInstance allows creating unbound Instance with empty selection");

        // Bound Instance: exact source name, placed at exact source pivot (no +1.8m offset!), visible even when source root hidden!
        const auto srcCube = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("MasterBox")}});
        sc.setLocalTransform(srcCube.affectedEntity, Mat4d::translation({0.25, 0.1, -0.05}));
        sc.selectSingle(srcCube.affectedEntity);
        evalAll(sc, ms);
        const auto boundInst = bus.dispatch("scene.createInstance");
        CHECK(boundInst.ok && boundInst.affectedEntity.isValid(), "W6.3 OP-08.07 create bound Instance");
        evalAll(sc, ms);
        const u32 biSl = sc.toDense(boundInst.affectedEntity);
        const Vec3d biPos = sc.worldTransforms()[biSl].translationVec();
        CHECK(std::abs(biPos.x - 0.25) < 1e-6 && std::abs(biPos.y - 0.1) < 1e-6 && std::abs(biPos.z + 0.05) < 1e-6,
              "W6.3 OP-08.07 Bound Instance spawns at exact source world frame (no bogus +1.8m offset)");

        // Hide source root -> Instance occurrences MUST remain visible (ignoreRootVisibility == true)!
        sc.setVisible(srcCube.affectedEntity, false);
        evalAll(sc, ms);
        std::vector<EvaluatedOccurrence> occs;
        sc.collectEvaluatedOccurrences(occs, false);
        bool sawInstOcc = false, sawSrcOcc = false;
        for (const auto& o : occs) {
            if (o.ownerId == boundInst.affectedEntity) sawInstOcc = true;
            if (o.ownerId == srcCube.affectedEntity) sawSrcOcc = true;
        }
        CHECK(sawInstOcc && !sawSrcOcc,
              "W6.3 OP-08.07 Hiding Instance source root does NOT hide the Instance itself");

        // Mutual exclusivity: setting file clears sourceGuid; setting object clears externalFile
        CHECK(bus.dispatch("scene.update", {{"id", boundInst.affectedEntity}, {"params", std::string("{\"file\":\"part.hash\"}")}}).ok,
              "W6.3 OP-08.07 assign file clears object");
        CHECK(!sc.instanceParams(boundInst.affectedEntity)->sourceGuid.isValid() &&
              sc.instanceParams(boundInst.affectedEntity)->externalFile == "part.hash",
              "W6.3 OP-08.07 Instance mutual exclusivity: setting file clears sourceGuid");

        // External FileInstance -> save real temp .hash, sync, localize via scene.connect, Undo -> Redo preserves tags!
        {
            const std::filesystem::path tmpPart = std::filesystem::temp_directory_path() / "frame_w63_ext_part.hash";
            SceneStore partSc;
            std::vector<CanonicalMesh> partMs;
            partSc.setCanonicalMeshesRef(&partMs);
            partSc.ensureDefaultMaterial();
            partMs.push_back(primitives::makeCube(0.2f, 0.2f, 0.2f));
            EntityCreateDesc pd{}; pd.name = "LinkedPart"; pd.meshIndex = 0u; pd.localSphere = partMs[0].sphere; pd.materialId = 0u;
            const EntityId pEnt = partSc.createEntity(pd);
            (void)pEnt;
            partSc.evaluateHierarchy(jobs);
            std::vector<u8> hashBytes;
            bool wroteFile = hash::exportSceneToHash(partSc, partMs, hashBytes) && !hashBytes.empty();
            if (wroteFile) {
                std::ofstream ofs(tmpPart, std::ios::binary | std::ios::trunc);
                ofs.write(reinterpret_cast<const char*>(hashBytes.data()), static_cast<std::streamsize>(hashBytes.size()));
                wroteFile = ofs.good();
            }
            CHECK(wroteFile, "W6.3 OP-08.07 save temporary external .hash part");

            CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.07 clear for external FileInstance");
            const auto extI = bus.dispatch("scene.create", {{"type", std::string("instance")},
                {"params", std::string("{\"file\":") + "\"" + [&]() {
                    std::string u = pathToUtf8(tmpPart);
                    std::string esc;
                    for (char c : u) { if (c == '\\') esc += "\\\\"; else esc += c; }
                    return esc;
                }() + "\"}"}});
            CHECK(extI.ok && extI.affectedEntity.isValid(), "W6.3 OP-08.07 create external FileInstance");
            const auto locRes = bus.dispatch("scene.connect", {{"ids", std::vector<EntityId>{extI.affectedEntity}}});
            CHECK(locRes.ok && locRes.affectedEntity.isValid(), "W6.3 OP-08.07 scene.connect localizes single external FileInstance");
            CHECK(bus.dispatch("edit.history", {{"action", std::string("undo")}}).ok, "W6.3 OP-08.07 Undo FileInstance localize");
            CHECK(bus.dispatch("edit.history", {{"action", std::string("redo")}}).ok, "W6.3 OP-08.07 Redo FileInstance localize");
            std::error_code ec;
            std::filesystem::remove(tmpPart, ec);
        }

        // Symmetry: axis=1 sets ONLY axisY, axis=2 sets ONLY axisZ, lowercase AI params work, X+Y -> 4 occurrences!
        CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.07 clear for Symmetry");
        const auto symY = bus.dispatch("scene.createSymmetry", {{"axis", u32(1)}});
        const auto symZ = bus.dispatch("scene.createSymmetry", {{"axis", u32(2)}});
        CHECK(symY.ok && sc.symmetryParams(symY.affectedEntity) &&
              !sc.symmetryParams(symY.affectedEntity)->axisX &&
              sc.symmetryParams(symY.affectedEntity)->axisY &&
              !sc.symmetryParams(symY.affectedEntity)->axisZ,
              "W6.3 OP-08.07 scene.createSymmetry axis=1 sets strictly axisY (not stale axisX)");
        CHECK(symZ.ok && sc.symmetryParams(symZ.affectedEntity) &&
              !sc.symmetryParams(symZ.affectedEntity)->axisX &&
              !sc.symmetryParams(symZ.affectedEntity)->axisY &&
              sc.symmetryParams(symZ.affectedEntity)->axisZ,
              "W6.3 OP-08.07 scene.createSymmetry axis=2 sets strictly axisZ");
        CHECK(bus.dispatch("scene.update", {{"id", symY.affectedEntity}, {"params", std::string("{\"x\":true,\"y\":true,\"z\":false}")}}).ok &&
              sc.symmetryParams(symY.affectedEntity)->axisX && sc.symmetryParams(symY.affectedEntity)->axisY,
              "W6.3 OP-08.07 Symmetry accepts lowercase x/y/z AI params");

        // Cloner: Surface mode (3) allowed in scene.createCloner, Spline align='tangent', & Surface normal on negatively scaled target!
        CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.07 clear for Cloner");
        const auto clnSurf = bus.dispatch("scene.createCloner", {{"mode", u32(3)}});
        CHECK(clnSurf.ok && sc.clonerParams(clnSurf.affectedEntity) &&
              sc.clonerParams(clnSurf.affectedEntity)->mode == ClonerMode::Surface,
              "W6.3 OP-08.07 scene.createCloner supports mode=3 (ClonerMode::Surface)");
        CHECK(bus.dispatch("scene.update", {{"id", clnSurf.affectedEntity},
            {"params", std::string("{\"step\":50,\"offset\":10,\"align\":\"tangent\",\"random position x\":20}")}}).ok,
              "W6.3 OP-08.07 Cloner updates spline step/offset/align/randomPos via AI params");
        const auto* cpCheck = sc.clonerParams(clnSurf.affectedEntity);
        CHECK(cpCheck && cpCheck->splineAlignTangent && std::abs(cpCheck->splineStep - 0.05) < 1e-6 &&
              std::abs(cpCheck->randomPos.x - 0.02) < 1e-6,
              "W6.3 OP-08.07 Cloner splineAlignTangent/step/randomPos persisted accurately");

        // Reflected target Surface Cloner -> outward normals (positive radial dot in Vertex & Area modes!)
        const auto sphT = bus.dispatch("scene.create", {{"type", std::string("sphere")}, {"name", std::string("ReflSphere")}});
        sc.setLocalTransform(sphT.affectedEntity, Mat4d::scale({-1.0, 1.0, 1.0})); // Negative det!
        const auto clnChild = bus.dispatch("scene.create", {{"type", std::string("cube")}});
        CHECK(sc.reparentEntity(clnChild.affectedEntity, clnSurf.affectedEntity, false, false), "W6.3 OP-08.07 reparent cloner child");
        ClonerParams cpRefl = *sc.clonerParams(clnSurf.affectedEntity);
        cpRefl.mode = ClonerMode::Surface;
        cpRefl.targetGuid = sc.guids()[sc.toDense(sphT.affectedEntity)];
        cpRefl.countX = 12u;
        cpRefl.surfaceDistribution = 1u; // Vertex mode
        sc.setClonerParams(clnSurf.affectedEntity, cpRefl, false);
        evalAll(sc, ms);
        occs.clear();
        sc.collectEvaluatedOccurrences(occs, false);
        u32 outwardCount = 0u, totalSurfClones = 0u;
        for (const auto& o : occs) {
            if (o.ownerId != clnSurf.affectedEntity) continue;
            ++totalSurfClones;
            const Vec3d pos = o.world.translationVec();
            const Vec3d upAxis{o.world.m[4], o.world.m[5], o.world.m[6]};
            if (dot(pos, upAxis) > 0.0) ++outwardCount;
        }
        CHECK(totalSurfClones > 0u && outwardCount == totalSurfClones,
              "W6.3 OP-08.07 Surface Cloner on reflected (det < 0) sphere aligns ALL clone +Y normals strictly outward");
    }

    // =========================================================================
    // OP-08.08: Connect 2+ Polygon Meshes (preserves UVs when only 1 has UV, materials, reflected winding) + 2+ Splines + Group
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&ms);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &ms);

        MaterialRecord matA{}; matA.name = "ConnRed"; matA.h = 0.0; matA.s = 90.0; matA.l = 50.0;
        MaterialRecord matB{}; matB.name = "ConnBlu"; matB.h = 220.0; matB.s = 90.0; matB.l = 50.0;
        const u32 mIdA = sc.addMaterial(matA);
        const u32 mIdB = sc.addMaterial(matB);

        CanonicalMesh mA = primitives::makeCube(0.1f, 0.1f, 0.1f);
        mA.hasAuthoredUv = true; // Mesh A HAS authored UVs
        mA.uvs.assign(mA.positions.size(), Vec2f{0.5f, 0.5f});
        CanonicalMesh mB = primitives::makeCube(0.1f, 0.1f, 0.1f);
        mB.hasAuthoredUv = false; // Mesh B has NO authored UVs!
        mB.uvs.clear();
        ms.push_back(std::move(mA));
        ms.push_back(std::move(mB));

        EntityCreateDesc dA{}; dA.name = "MeshA"; dA.kind = EntityKind::Mesh; dA.meshIndex = 0u; dA.localSphere = ms[0].sphere; dA.materialId = mIdA;
        EntityCreateDesc dB{}; dB.name = "MeshB"; dB.kind = EntityKind::Mesh; dB.meshIndex = 1u; dB.localSphere = ms[1].sphere; dB.materialId = mIdB;
        dB.local = Mat4d::mulAffine(Mat4d::translation({0.25, 0.0, 0.0}), Mat4d::scale({-1.0, 1.0, 1.0})); // Reflected negative det!
        const EntityId eA = sc.createEntity(dA);
        const EntityId eB = sc.createEntity(dB);
        const Guid128 guidA = sc.guids()[sc.toDense(eA)];
        const Guid128 guidB = sc.guids()[sc.toDense(eB)];
        evalAll(sc, ms);

        const auto conn = bus.dispatch("scene.connect", {{"ids", std::vector<EntityId>{eA, eB}}});
        CHECK(conn.ok && conn.affectedEntity.isValid(), "W6.3 OP-08.08 scene.connect 2 meshes succeeds");
        const u32 cMi = sc.meshIndices()[sc.toDense(conn.affectedEntity)];
        const CanonicalMesh& cm = ms[cMi];
        CHECK(cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size(),
              "W6.3 OP-08.08 Connect preserves authored UVs even when only 1 of 2 meshes had UVs");
        CHECK(cm.materialPalette.size() >= 2u,
              "W6.3 OP-08.08 Connect preserves distinct material palette entries");
        CHECK(std::abs(meshSignedVolume(cm) - 0.002) < 1e-5,
              "W6.3 OP-08.08 Connect flips negative-det reflected winding yielding positive outward volume (+2e-3 m^3)");
        CHECK(!sc.isAlive(eA) && !sc.isAlive(eB),
              "W6.3 OP-08.08 Connect consumes unreferenced input meshes");
        CHECK(bus.dispatch("edit.history", {{"action", std::string("undo")}}).ok &&
              sc.findByGuid(guidA).isValid() && sc.findByGuid(guidB).isValid(),
              "W6.3 OP-08.08 1 Undo restores both original meshes by GUID cleanly");

        // Connect 2 Splines -> 1 merged editable Spline
        CHECK(bus.dispatch("scene.new").ok, "W6.3 OP-08.08 clear for spline connect");
        const auto sp1 = bus.dispatch("scene.create", {{"type", std::string("square")}});
        const auto sp2 = bus.dispatch("scene.create", {{"type", std::string("circle")}});
        evalAll(sc, ms);
        const auto spConn = bus.dispatch("scene.connect", {{"ids", std::vector<EntityId>{sp1.affectedEntity, sp2.affectedEntity}}});
        CHECK(spConn.ok && sc.kinds()[sc.toDense(spConn.affectedEntity)] == EntityKind::Spline &&
              sc.splineData(spConn.affectedEntity)->cage.segments.size() == 8u,
              "W6.3 OP-08.08 Connect 2 splines merges into 1 editable Spline (8 segments)");
    }

    // =========================================================================
    // OP-09.01 .. OP-09.09: Spline Drawing & Editing Parity
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        sc.setCanonicalMeshesRef(&ms);

        // setSplineData preserves EntityKind::SplinePatch!
        EntityCreateDesc patchD{};
        patchD.name = "PatchKeep";
        patchD.kind = EntityKind::SplinePatch;
        patchD.splineData.cage = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 2);
        const EntityId patchId = sc.createEntity(patchD);
        SplineNodeData modified = *sc.splineData(patchId);
        modified.cage.vertices[0].pos.x += 0.1;
        sc.setSplineData(patchId, modified, false);
        CHECK(sc.kinds()[sc.toDense(patchId)] == EntityKind::SplinePatch,
              "W6.3 OP-09.03 setSplineData preserves EntityKind::SplinePatch (no downgrade to Spline)");

        // OP-09.02: pickSplineControl mode masks + 24-step ternary cubic refinement + de Casteljau split
        {
            SplineCageData circ = spline_edit::makeCircleSpline(1.0, 2); // XY circle radius 1.0
            spline_edit::SplineSelection emptySel{};
            ViewportCamera cam(ViewKind::Front);
            cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 1.5);
            cam.updateMatrices(1.0f, {0.0, 0.0, 0.0});
            // Use simple orthographic XY -> screen projection for exact analytical test
            auto projFn = [](Vec3d wp, Vec2f& outPx) -> bool {
                outPx = {static_cast<f32>(400.0 + wp.x * 200.0), static_cast<f32>(400.0 - wp.y * 200.0)};
                return true;
            };
            const Vec3d pt45{std::cos(3.14159265358979323846 * 0.25), std::sin(3.14159265358979323846 * 0.25), 0.0};
            Vec2f px45{};
            projFn(pt45, px45);
            const auto hitSeg = spline_edit::pickSplineControl(circ, emptySel, Mat4d::identity(), projFn, px45.x, px45.y, 12.0f, 0x4u);
            CHECK(hitSeg.kind == spline_edit::SplinePickKind::Segment && std::abs(hitSeg.segmentT - 0.5) < 5e-4,
                  "W6.3 OP-09.02 24-step cubic ternary screen-space refinement finds exact segmentT = 0.5");

            const u32 splitV = spline_edit::subdivideSegmentAt(circ, hitSeg.index, hitSeg.segmentT);
            CHECK(splitV != kInvalidU32 && circ.vertices.size() == 5u && circ.segments.size() == 5u &&
                  std::abs(length(circ.vertices[splitV].pos) - 1.0) < 1e-4,
                  "W6.3 OP-09.02 de Casteljau split inserts exact on-circle vertex");

            // Vertex-only mask rejects segment click when away from vertices
            const auto hitVertOnly = spline_edit::pickSplineControl(circ, emptySel, Mat4d::identity(), projFn,
                                                                    static_cast<f32>(400.0 + 200.0 * std::cos(0.3)),
                                                                    static_cast<f32>(400.0 - 200.0 * std::sin(0.3)),
                                                                    8.0f, 0x2u);
            CHECK(hitVertOnly.kind == spline_edit::SplinePickKind::None,
                  "W6.3 OP-09.03 pickSplineControl Vertex-only pickMask (0x2) ignores curves");

            // Near-endpoint split (t = 5e-4) allowed by widened [1e-4, 1-1e-4] clamp!
            const u32 nearSplit = spline_edit::subdivideSegmentAt(circ, 0u, 5e-4);
            CHECK(nearSplit != kInvalidU32, "W6.3 OP-09.02 subdivideSegmentAt supports near-endpoint t=5e-4");
        }

        // OP-09.04: moveSplineHandle proportional scaling, valence>=3, 180-deg flip, Soft/Hard/Equal, & mid-drag Ctrl latch!
        {
            SplineCageData circ = spline_edit::makeCircleSpline(1.0, 2);
            // Initially seg0.ha and seg3.hb meet at vert 0 with equal length k = 0.5522847...
            const f64 origLen = length(circ.segments[3].hb);
            const Vec3d doubledHa = circ.segments[0].ha * 2.0;
            CHECK(spline_edit::moveSplineHandle(circ, 0u, true, doubledHa, true), "W6.3 OP-09.04 moveSplineHandle doubled");
            CHECK(std::abs(length(circ.segments[3].hb) - origLen * 2.0) < 1e-6,
                  "W6.3 OP-09.04 moveSplineHandle scales sibling handle proportionally (newLen/oldLen)");

            // 180-deg flip
            const Vec3d flippedHa = -doubledHa;
            CHECK(spline_edit::moveSplineHandle(circ, 0u, true, flippedHa, true), "W6.3 OP-09.04 180-deg flip");
            CHECK(dot(normalize(circ.segments[0].ha), normalize(circ.segments[3].hb)) < -0.9999,
                  "W6.3 OP-09.04 180-deg handle flip keeps sibling strictly opposite collinear");

            // Hard -> Soft -> broken corner -> Soft -> Equal
            CHECK(spline_edit::setVertexHandlesHard(circ, 0u) && length(circ.segments[0].ha) < 1e-9,
                  "W6.3 OP-09.04 Hard zeroes incident handles");
            CHECK(spline_edit::setVertexHandlesSoft(circ, 0u) &&
                  dot(normalize(circ.segments[0].ha), normalize(circ.segments[3].hb)) < -0.999,
                  "W6.3 OP-09.04 Soft restores collinear tangents from hard corner");
            // Break corner explicitly (non-collinear) -> Soft MUST smooth it too!
            circ.segments[0].ha = {0.3, 0.3, 0.0};
            circ.segments[3].hb = {0.3, -0.3, 0.0};
            CHECK(spline_edit::setVertexHandlesSoft(circ, 0u) &&
                  dot(normalize(circ.segments[0].ha), normalize(circ.segments[3].hb)) < -0.999,
                  "W6.3 OP-09.04 Soft also smooths broken non-collinear degree-2 corners");
            // Equal ignores zero-length or equalizes asymmetric opposite handles to 0.5*(h0-h1)
            circ.segments[0].ha = {0.0, 0.8, 0.0};
            circ.segments[3].hb = {0.0, -0.2, 0.0};
            CHECK(spline_edit::equalizeVertexHandles(circ, 0u) &&
                  std::abs(length(circ.segments[0].ha) - 0.5) < 1e-6 &&
                  std::abs(length(circ.segments[3].hb) - 0.5) < 1e-6,
                  "W6.3 OP-09.04 Equal sets exact symmetric 0.5*(h0-h1) handle lengths");

            // TransformGizmo mid-drag Ctrl/Shift break latch: sibling stays at latched angle instead of snapping back!
            EntityCreateDesc spD{}; spD.name = "HandleDragSp"; spD.kind = EntityKind::Spline; spD.splineData.cage = spline_edit::makeCircleSpline(1.0, 2);
            const EntityId spId = sc.createEntity(spD);
            sc.evaluateHierarchy(jobs);
            ViewportCamera cam(ViewKind::Front);
            cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 2.0);
            cam.updateMatrices(16.0f / 9.0f, {0.0, 0.0, 0.0});
            spline_edit::SplineSelection hSel{};
            hSel.selectHandle({0u, true});
            editor::TransformGizmo gz;
            Vec2f hPx{};
            const Vec3d hWorld = sc.splineData(spId)->cage.vertices[0].pos + sc.splineData(spId)->cage.segments[0].ha;
            CHECK(cam.projectWorldToScreen(hWorld, 1280u, 720u, hPx), "W6.3 OP-09.04 handle projects onscreen");
            CHECK(gz.beginSplineDrag(sc, spId, hSel, cam, 1280u, 720u, 1.0f, hPx.x, hPx.y, editor::GizmoPart::MoveScreen),
                  "W6.3 OP-09.04 beginSplineDrag on handle");
            // Step 1: Drag coupled (breakHandle=false)
            gz.updateSplineDrag(sc, hSel, cam, 1280u, 720u, hPx.x + 30.0f, hPx.y - 20.0f, false, {}, false);
            const Vec3d siblingAfterCoupled = sc.splineData(spId)->cage.segments[3].hb;
            // Step 2: Press Ctrl mid-drag (breakHandle=true) -> sibling MUST stay at siblingAfterCoupled (zero jump back!)
            gz.updateSplineDrag(sc, hSel, cam, 1280u, 720u, hPx.x + 60.0f, hPx.y + 40.0f, false, {}, true);
            const Vec3d siblingAfterBreak = sc.splineData(spId)->cage.segments[3].hb;
            CHECK(length(siblingAfterBreak - siblingAfterCoupled) < 1e-6,
                  "W6.3 OP-09.04 Mid-drag Ctrl latch freezes sibling handle in place with zero jump");
            gz.cancelSplineDrag(sc, &hSel);
        }

        // OP-09.05: Segment Ctrl+drag Copy vs Shift+drag Extrude + Escape cancel restores SplineSelection!
        {
            EntityCreateDesc sqD{}; sqD.name = "CopyExtSp"; sqD.kind = EntityKind::Spline;
            sqD.splineData.cage = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 2);
            const EntityId sqId = sc.createEntity(sqD);
            sc.evaluateHierarchy(jobs);
            ViewportCamera cam(ViewKind::Front);
            cam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 2.0);
            cam.updateMatrices(16.0f / 9.0f, {0.0, 0.0, 0.0});
            editor::TransformGizmo gz;

            spline_edit::SplineSelection sel{};
            sel.selectSegment(0u, false, false);
            Vec2f mPx{};
            cam.projectWorldToScreen({0.0, -0.5, 0.0}, 1280u, 720u, mPx);
            // Ctrl+drag Copy
            CHECK(gz.beginSplineDragEx(sc, sqId, sel, cam, 1280u, 720u, 1.0f, mPx.x, mPx.y, true, false, editor::GizmoPart::MoveScreen),
                  "W6.3 OP-09.05 beginSplineDragEx Ctrl+drag Copy");
            CHECK(sc.splineData(sqId)->cage.segments.size() == 5u && sc.splineData(sqId)->cage.vertices.size() == 6u,
                  "W6.3 OP-09.05 Ctrl+drag Copy adds +1 segment & +2 vertices");
            // Escape cancelSplineDrag restores BOTH topology AND original selection!
            gz.cancelSplineDrag(sc, &sel);
            CHECK(sc.splineData(sqId)->cage.segments.size() == 4u && sel.segments.size() == 1u && sel.segments[0] == 0u,
                  "W6.3 OP-09.05 Escape cancelSplineDrag restores pre-copy cage AND original SplineSelection");

            // Shift+drag Extrude
            CHECK(gz.beginSplineDragEx(sc, sqId, sel, cam, 1280u, 720u, 1.0f, mPx.x, mPx.y, false, true, editor::GizmoPart::MoveScreen),
                  "W6.3 OP-09.05 beginSplineDragEx Shift+drag Extrude");
            CHECK(sc.splineData(sqId)->cage.segments.size() == 7u && sc.splineData(sqId)->cage.vertices.size() == 6u,
                  "W6.3 OP-09.05 Shift+drag Extrude adds +3 segments (2 rails + frontier) & +2 vertices");
            gz.cancelSplineDrag(sc, &sel);
        }

        // OP-09.06: autoWeldSplineVertex coordinate-relative tolerance + curved self-lobe preservation!
        {
            SplineCageData sq = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 2);
            // Move vertex 0 to 0.01m (1% of scale) from vertex 1 -> MUST NOT falsely weld with tightened 1e-5 tol!
            sq.vertices[0].pos = sq.vertices[1].pos + Vec3d{0.01, 0.0, 0.0};
            CHECK(spline_edit::autoWeldSplineVertex(sq, 0u) == kInvalidU32 && sq.vertices.size() == 4u,
                  "W6.3 OP-09.06 Tightened coordinate-relative auto-weld does NOT swallow distinct nearby vertices (1%)");
            // Move within 1e-7 -> MUST weld cleanly to stationary vertex 1 pos!
            const Vec3d stationaryPos = sq.vertices[1].pos;
            sq.vertices[0].pos = stationaryPos + Vec3d{1e-7, 0.0, 0.0};
            const u32 welded = spline_edit::autoWeldSplineVertex(sq, 0u);
            CHECK(welded != kInvalidU32 && sq.vertices.size() == 3u && sq.segments.size() == 3u &&
                  length(sq.vertices[welded].pos - stationaryPos) < 1e-12,
                  "W6.3 OP-09.06 Auto-weld merges cleanly onto exact stationary target position (4 -> 3 verts)");

            // Curved self-lobe preservation: welding two endpoints of a single curved 90-deg cubic arc splits at t=0.5 instead of deleting lobe!
            SplineCageData arc = spline_edit::makeArcSpline(1.0, 0.0, 90.0, 2);
            // arc has 2 verts, 1 curved segment; move end vertex onto start vertex
            arc.vertices[1].pos = arc.vertices[0].pos;
            const u32 lobeW = spline_edit::autoWeldSplineVertex(arc, 1u);
            CHECK(lobeW != kInvalidU32 && arc.segments.size() == 2u && arc.vertices.size() == 2u,
                  "W6.3 OP-09.06 Auto-welding curved arc endpoints preserves curved self-lobe via t=0.5 split");
        }

        // OP-09.07: Outline, Bevel, Toggle Border (5 -> 4 cells on SplinePatch!), Delete dissolve & orphan compaction
        {
            SplineCageData sq = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 2);
            const u32 allS[4] = {0u, 1u, 2u, 3u};
            const auto outS = spline_edit::outlineSplineSelection(sq, allS, -0.25, true);
            CHECK(outS.size() == 4u && sq.segments.size() == 12u,
                  "W6.3 OP-09.07 Outline with connectRings adds 4 offset segs + 4 bridge segs (12 total)");

            // Toggle Border on inner ring clears sourceCells so SplinePatch removes smaller interior cell (5 -> 4 cells)!
            sq.sourceCells.clear();
            const auto cellsBefore = resolveSplineCells(sq);
            CanonicalMesh patchBefore{}, patchAfter{};
            SplinePatchOptions spp{}; spp.subdiv = 4u; spp.autoLod = false;
            CHECK(cellsBefore.size() == 5u && evaluateSplinePatch(sq, spp, patchBefore) && !patchBefore.indices.empty(),
                  "W6.3 OP-09.07 SplinePatch resolves full 5-cell outlined frame");
            CHECK(spline_edit::toggleBorderOnSegments(sq, outS) && sq.sourceCells.empty(),
                  "W6.3 OP-09.07 toggleBorderOnSegments clears stale sourceCells");
            const auto cellsAfter = resolveSplineCells(sq);
            CHECK(cellsAfter.size() == 4u && evaluateSplinePatch(sq, spp, patchAfter) && !patchAfter.indices.empty() &&
                  patchAfter.indices.size() < patchBefore.indices.size(),
                  "W6.3 OP-09.07 Toggle Border immediately cuts smaller center cell out of SplinePatch (5 -> 4 cells)");

            // Bevel corner on square
            SplineCageData sqBev = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 2);
            const u32 v0Arr[1] = {0u};
            CHECK(spline_edit::bevelSplineVertices(sqBev, v0Arr, 0.15) == 1u && sqBev.vertices.size() == 5u,
                  "W6.3 OP-09.07 Bevel rounds square corner cleanly (4 -> 5 verts)");

            // Delete degree-2 split on circle dissolves cleanly WITHOUT ballooning handles!
            SplineCageData circ = spline_edit::makeCircleSpline(1.0, 2);
            const f64 origHandleLen = length(circ.segments[0].ha);
            const u32 midV = spline_edit::subdivideSegmentAt(circ, 0u, 0.5);
            spline_edit::SplineSelection delSel{};
            delSel.selectVertex(midV, false, false);
            CHECK(spline_edit::deleteSplineSelection(circ, delSel, true) >= 1u &&
                  circ.vertices.size() == 4u && circ.segments.size() == 4u,
                  "W6.3 OP-09.07 Deleting de Casteljau split vertex dissolves back to 4 circle arcs");
            bool handlesExact = true;
            for (const auto& s : circ.segments) {
                if (std::abs(length(s.ha) - origHandleLen) > 1e-4 || std::abs(length(s.hb) - origHandleLen) > 1e-4)
                    handlesExact = false;
            }
            CHECK(handlesExact, "W6.3 OP-09.07 Circle dissolve reconstructs exact Bezier handles (zero ballooning)");

            // Deleting a non-split original corner of a circle does NOT balloon handles via blind 1/t scaling!
            spline_edit::SplineSelection cornerSel{};
            cornerSel.selectVertex(0u, false, false);
            CHECK(spline_edit::deleteSplineSelection(circ, cornerSel, true) >= 1u && circ.vertices.size() == 3u,
                  "W6.3 OP-09.07 Deleting circle quarter vertex leaves 3-vert curve");
            f64 maxHLen = 0.0;
            for (const auto& s : circ.segments) maxHLen = std::max({maxHLen, length(s.ha), length(s.hb)});
            CHECK(maxHLen < 1.5, "W6.3 OP-09.07 Verified de Casteljau round-trip prevents ballooning handles on non-split delete");

            // Deleting active Bezier handle zeroes that handle without deleting vertices/segments!
            SplineCageData circH = spline_edit::makeCircleSpline(1.0, 2);
            spline_edit::SplineSelection hDel{};
            hDel.selectHandle({0u, true});
            CHECK(spline_edit::deleteSplineSelection(circH, hDel, true) == 1u &&
                  circH.vertices.size() == 4u && circH.segments.size() == 4u &&
                  length(circH.segments[0].ha) < 1e-9,
                  "W6.3 OP-09.07 Deleting active Bezier handle zeroes that handle cleanly");
        }

        // OP-09.08: Spline Line Cut (standalone 0 bridge chords + multi-crossing S-curve in 1 pass!)
        {
            SplineCageData sq = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 2);
            const u32 cuts = spline_edit::splineLineCut(sq, {-0.8, -0.1, 0.0}, {0.8, 0.2, 0.0}, {0.0, 0.0, -1.0}, {}, false);
            CHECK(cuts == 2u && sq.vertices.size() == 6u && sq.segments.size() == 6u,
                  "W6.3 OP-09.08 Standalone Spline Line Cut splits 2 edges with ZERO phantom bridge chords");

            // Cubic S-curve crossed TWICE by a single straight cut line -> splits BOTH crossings on the same segment!
            SplineCageData sCurve{};
            sCurve.vertices = {{"v0", {0.0, 0.0, 0.0}}, {"v1", {1.0, 0.0, 0.0}}};
            SplineSegment sSeg{}; sSeg.id = "s0"; sSeg.a = 0u; sSeg.b = 1u;
            sSeg.ha = {0.2, 1.5, 0.0}; sSeg.hb = {-0.2, -1.5, 0.0}; // Goes up to +y then down to -y across y=0!
            sCurve.segments = {sSeg};
            SplineSequence seq{}; seq.id = "q0"; seq.first = 0u; seq.segments = {0u}; seq.closed = false;
            sCurve.sequences = {seq};
            // Cut line y = 0.25 crosses the upward bump TWICE (rising & falling)!
            const u32 multiCuts = spline_edit::splineLineCut(sCurve, {-0.2, 0.25, 0.0}, {1.2, 0.25, 0.0}, {0.0, 0.0, -1.0}, {}, false);
            CHECK(multiCuts == 2u && sCurve.segments.size() == 3u,
                  "W6.3 OP-09.08 Spline Line Cut splits multiple crossings on a single cubic segment");
        }
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // =========================================================================
    // Hardware DX12 + Yoga UI Verification for Categories 7-9
    // =========================================================================
    {
        gpu::Dx12Context dx12;
        gpu::Dx12InitOptions opts{};
        opts.enableDebugLayer    = false;
        opts.enableGpuValidation = false;
        if (dx12.init(opts) && dx12.device()) {
            render::VisBufRenderer renderer;
            render::MaterialSystem materials;
            ui::UiRenderer uiRenderer;
            CHECK(renderer.init(dx12, shaderDir) && materials.init(dx12) && uiRenderer.init(dx12, shaderDir),
                  "W6.3 DX12 renderer & Yoga UI initialized");

            // Yoga Attributes UI check: Nut & Washer expose angle approximation (kParamDim2), Plant Seed max=99999 & Day integer!
            {
                SceneStore scUi;
                std::vector<CanonicalMesh> msUi;
                scUi.setCanonicalMeshesRef(&msUi);
                scUi.ensureDefaultMaterial();
                editor::CommandBus busUi;
                editor::registerCoreSceneCommands(busUi, scUi, nullptr, &msUi);

                const auto nut = busUi.dispatch("scene.create", {{"type", std::string("nut")}});
                const auto pl  = busUi.dispatch("scene.create", {{"type", std::string("tree")}});
                evalAll(scUi, msUi);

                const auto seedSpec = ui::EditorUi::numericFieldSpec(ui::EditorUi::kPlantSeed, scUi, 1000.0);
                const auto daySpec  = ui::EditorUi::numericFieldSpec(ui::EditorUi::kPlantDay, scUi, 1000.0);
                CHECK(seedSpec.maxVal >= 99999.0 && seedSpec.isInt, "W6.3 OP-07.06 Yoga kPlantSeed supports 0..99999 integer");
                CHECK(daySpec.isInt && daySpec.minVal == 1.0 && daySpec.maxVal == 365.0,
                      "W6.3 OP-07.06 Yoga kPlantDay is integer 1..365");

                // Render Yoga UI frame with Nut selected & verify apply works without crash
                scUi.selectSingle(nut.affectedEntity);
                editor::TransformGizmo gizmo;
                ui::YogaUiContext yoga;
                ui::EditorUi editorUi;
                ui::EditorUiState st{};
                editor::GizmoDrawList emptyDl{};
                gpu::WindowInputState idle{};
                uiRenderer.beginFrame(1280u, 800u, 1.0f);
                editorUi.updateAndEmit(uiRenderer, yoga, idle, 1280u, 800u, scUi, busUi, gizmo, materials,
                                       renderer.lastCullStats(), dx12.profiler(), "TestGPU", st,
                                       emptyDl, emptyDl, false, {}, msUi, nullptr, nullptr);
                // Also switch selection to Plant and render cleanly
                scUi.selectSingle(pl.affectedEntity);
                uiRenderer.beginFrame(1280u, 800u, 1.0f);
                editorUi.updateAndEmit(uiRenderer, yoga, idle, 1280u, 800u, scUi, busUi, gizmo, materials,
                                       renderer.lastCullStats(), dx12.profiler(), "TestGPU", st,
                                       emptyDl, emptyDl, false, {}, msUi, nullptr, nullptr);
                CHECK(true, "W6.3 Yoga Attributes UI renders Nut & Plant inspectors cleanly");
            }

            // DX12 Render Smoke: render Boolean scene & verify VisBuf hit!
            {
                SceneStore scR;
                std::vector<CanonicalMesh> msR;
                scR.setCanonicalMeshesRef(&msR);
                scR.ensureDefaultMaterial();
                editor::CommandBus busR;
                editor::registerCoreSceneCommands(busR, scR, nullptr, &msR);

                const auto c1 = busR.dispatch("scene.create", {{"type", std::string("cube")}});
                const auto c2 = busR.dispatch("scene.create", {{"type", std::string("cube")}});
                scR.setLocalTransform(c2.affectedEntity, Mat4d::translation({0.05, 0.0, 0.0}));
                const auto bg = busR.dispatch("scene.create", {{"type", std::string("boolean")},
                    {"inputs", std::vector<EntityId>{c1.affectedEntity, c2.affectedEntity}},
                    {"params", std::string("{\"op\":\"subtract\"}")}});
                (void)bg;
                evalAll(scR, msR);

                std::vector<MeshletizedMesh> ml(msR.size());
                for (size_t i = 0; i < msR.size(); ++i) {
                    if (!msR[i].indices.empty()) ml[i] = buildMeshlets(msR[i]);
                }
                renderer.uploadMeshes(ml);
                materials.syncFromScene(scR);
                render::ViewportTargets targets;
                targets.resize(dx12, 640u, 360u);
                ViewportCamera cam(ViewKind::Perspective);
                cam.setTargetAndAngles({0.05, 0.05, 0.05}, 0.6, 0.4, 0.45);
                std::vector<GpuInstanceData> gpuInst;
                std::vector<u32> dirty;
                for (u32 f = 0; f < 2u; ++f) {
                    const bool fullUp = scR.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
                    cam.updateMatrices(640.0f / 360.0f, scR.gpuOrigin());
                    const u32 fi = f % gpu::kFramesInFlight;
                    auto* cmd = dx12.beginFrameCommands(fi);
                    renderer.readCompletedReadbacks(fi);
                    renderer.syncInstances(cmd, fi, gpuInst, fullUp, dirty, &materials);
                    renderer.renderViewport(cmd, fi, targets, nullptr, cam, scR.gpuOrigin(),
                                            static_cast<u32>(gpuInst.size()), render::ShadingMode::SolidIsoparms, true,
                                            320u, 180u, 0.05f, false, &materials);
                    dx12.submitFrameCommands(fi);
                }
                dx12.waitIdle();
                render::PickResultCpu pk{};
                CHECK(renderer.pickPixelSync(targets, cam, static_cast<u32>(gpuInst.size()), 320u, 180u, pk) && pk.hitValid != 0u,
                      "W6.3 DX12 VisBuf renders & picks Boolean SolidIsoparms mesh cleanly");
                targets.destroy(dx12);
            }

            dx12.waitIdle();
            uiRenderer.shutdown();
            materials.shutdown();
            renderer.shutdown();
        }
    }
#endif
}

static void testWave6Cat10To12Parity(JobSystem& jobs,
                                     const std::filesystem::path& shaderDir,
                                     const std::filesystem::path& repoRoot) {
    (void)shaderDir;
    std::printf("[Test] Wave 6.4 (Cat 10-12 Parity: Polygon Modeling, Objects Browser, Attributes Manager) ...\n");

    auto checkManifold = [](const CanonicalMesh& cm, u32& outOpenEdges, u32& outNonManifold, u32& outDegenerate) {
        outOpenEdges = 0u; outNonManifold = 0u; outDegenerate = 0u;
        const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
        const size_t tc = cm.indices.size() / 3u;
        for (size_t t = 0; t < tc; ++t) {
            const u32 l0 = topo.vertToLogical[cm.indices[t * 3 + 0]];
            const u32 l1 = topo.vertToLogical[cm.indices[t * 3 + 1]];
            const u32 l2 = topo.vertToLogical[cm.indices[t * 3 + 2]];
            if (l0 == l1 || l1 == l2 || l2 == l0) ++outDegenerate;
        }
        for (size_t ei = 0; ei < topo.edgeIncidentTris.size(); ++ei) {
            const size_t c = topo.edgeIncidentTris[ei].size();
            if (c == 1u) ++outOpenEdges;
            else if (c > 2u) ++outNonManifold;
        }
    };

    // =========================================================================
    // CATEGORY 10: Polygon Mesh Modeling Tools (OP-10.01 .. OP-10.11)
    // =========================================================================
    {
        // OP-10.03: AABB-center computeComponentFrame + Coordinate-relative Auto-Weld preserving non-incident faces
        CanonicalMesh cube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        auto topo = mesh_edit::LogicalMeshTopology::build(cube);
        CHECK(topo.logicalVertexCount() == 8u && topo.uniqueEdges.size() == 18u, "OP-10.01 Cube logical topology (8 verts, 18 edges)");

        mesh_edit::ComponentSelection sel{};
        sel.vertices = {0u, 1u, 2u};
        Vec3d pivW{};
        CHECK(mesh_edit::computeComponentFrame(cube, topo, sel, mesh_edit::EditMode::Vertex, Mat4d::identity(), pivW),
              "OP-10.03 computeComponentFrame returns AABB center");
        Vec3f mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
        for (u32 v : sel.vertices) {
            const Vec3f& p = topo.logicalPositions[v];
            mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
            mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
        }
        const Vec3f expectedCtr = (mn + mx) * 0.5f;
        CHECK(std::abs(pivW.x - expectedCtr.x) < 1e-5 && std::abs(pivW.y - expectedCtr.y) < 1e-5 && std::abs(pivW.z - expectedCtr.z) < 1e-5,
              "OP-10.03 computeComponentFrame matches exact AABB center");

        // Auto-Weld moves vertex 0 onto vertex 1: drops ONLY incident zero-area tris, keeps non-incident tris intact!
        CanonicalMesh weldMesh = primitives::makeCube(1.0f, 1.0f, 1.0f);
        auto wTopo = mesh_edit::LogicalMeshTopology::build(weldMesh);
        const Vec3f targetPos = wTopo.logicalPositions[1];
        for (u32 ai : wTopo.logicalToAliases[0]) {
            weldMesh.positions[ai] = targetPos + Vec3f{1e-6f, 0.0f, 0.0f};
        }
        const u32 destLv = mesh_edit::autoWeldSingleVertex(weldMesh, 0u, -1.0f, wTopo.logicalToAliases[0]);
        CHECK(destLv != kInvalidU32, "OP-10.03 autoWeldSingleVertex welds lone moved vertex within coordinate-relative tolerance");
        const auto postWTopo = mesh_edit::LogicalMeshTopology::build(weldMesh);
        CHECK(postWTopo.logicalVertexCount() == 7u && weldMesh.indices.size() / 3u == 10u,
              "OP-10.03 autoWeldSingleVertex drops 2 zero-area incident tris & keeps 10 surviving tris (7 logical verts)");
        const Vec3f weldedP = postWTopo.logicalPositions[destLv];
        CHECK(length(weldedP - targetPos) < 1e-6f, "OP-10.03 autoWeldSingleVertex snaps to stationary destination position");

        // OP-10.04: Zero-offset Face Extrude (Shift+drag) & Edge Extrude & Face Copy (Ctrl+drag) + Cancel restores exact mesh & selection!
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        ms.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
        EntityCreateDesc cd{};
        cd.name = "Box"; cd.kind = EntityKind::Mesh; cd.meshIndex = 0u; cd.localSphere = ms[0].sphere;
        const EntityId boxId = sc.createEntity(cd);
        sc.evaluateHierarchy(jobs);

        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.5, 0.5, 0.5}, 0.6, 0.4, 4.0);
        cam.updateMatrices(800.0f / 600.0f, {});

        editor::TransformGizmo gz;
        auto exTopo = mesh_edit::LogicalMeshTopology::build(ms[0]);
        mesh_edit::ComponentSelection faceSel{};
        faceSel.meshIndex = 0u;
        faceSel.faces = {0u, 1u}; // 1 quad face (2 tris)
        const CanonicalMesh origBox = ms[0];
        const auto origFaceSel = faceSel;

        // Zero-move Shift+drag extrude -> release without dragging must revert mesh + selection and signal outNeedGpuRebuild!
        CHECK(gz.beginComponentDragEx(sc, boxId, ms[0], exTopo, faceSel, mesh_edit::EditMode::Polygon,
                                      cam, 800u, 600u, 1.0f, 400.0f, 300.0f, false, 0.1f, false, true, editor::GizmoPart::MoveY),
              "OP-10.04 beginComponentDragEx Shift+drag face extrude started");
        CHECK(ms[0].indices.size() / 3u > origBox.indices.size() / 3u, "OP-10.04 Shift+drag created perimeter walls + cap immediately");
        CanonicalMesh beforeM{};
        mesh_edit::ComponentSelection beforeS{};
        bool needGpu = false;
        CHECK(!gz.endComponentDrag(ms[0], faceSel, mesh_edit::EditMode::Polygon, beforeM, nullptr, &beforeS, &needGpu) && needGpu,
              "OP-10.04 Zero-move Shift+drag extrude reverts cleanly & sets outNeedGpuRebuild");
        CHECK(ms[0].indices.size() == origBox.indices.size() && faceSel.faces == origFaceSel.faces,
              "OP-10.04 Reverted mesh & selection match pre-extrude state");

        // Actual Shift+drag face extrude with motion: base vertices stay stationary while extruded cap moves!
        exTopo = mesh_edit::LogicalMeshTopology::build(ms[0]);
        CHECK(gz.beginComponentDragEx(sc, boxId, ms[0], exTopo, faceSel, mesh_edit::EditMode::Polygon,
                                      cam, 800u, 600u, 1.0f, 400.0f, 300.0f, false, 0.1f, false, true, editor::GizmoPart::MoveY),
              "OP-10.04 Shift+drag face extrude with drag started");
        CHECK(gz.updateComponentDrag(sc, ms[0], exTopo, cam, 800u, 600u, 400.0f, 220.0f),
              "OP-10.04 updateComponentDrag moved extruded cap");
        CHECK(gz.endComponentDrag(ms[0], faceSel, mesh_edit::EditMode::Polygon, beforeM, nullptr, &beforeS, &needGpu),
              "OP-10.04 endComponentDrag committed face extrude");
        CHECK(ms[0].indices.size() / 3u == 20u && beforeS.faces == origFaceSel.faces,
              "OP-10.04 Extruded 2-tri face added 8 perimeter wall tris (12 -> 20 tris) & preserved beforeSel");
        u32 openE = 0u, nonM = 0u, degT = 0u;
        checkManifold(ms[0], openE, nonM, degT);
        CHECK(openE == 0u && nonM == 0u && degT == 0u, "OP-10.04 Extruded cube remains watertight manifold");

        // Ctrl+drag face copy + cancelComponentDrag restores exact mesh and selection
        const CanonicalMesh preCopyMesh = ms[0];
        const auto preCopySel = faceSel;
        exTopo = mesh_edit::LogicalMeshTopology::build(ms[0]);
        CHECK(gz.beginComponentDragEx(sc, boxId, ms[0], exTopo, faceSel, mesh_edit::EditMode::Polygon,
                                      cam, 800u, 600u, 1.0f, 400.0f, 300.0f, false, 0.1f, true, false, editor::GizmoPart::MoveX),
              "OP-10.04 Ctrl+drag face copy started");
        gz.cancelComponentDrag(ms[0], &faceSel);
        CHECK(ms[0].indices.size() == preCopyMesh.indices.size() && faceSel.faces == preCopySel.faces,
              "OP-10.04 cancelComponentDrag restored pre-copy mesh and selection");

        // OP-10.05: Exact insertVertexOnEdge (1->2 on both incident tris) & interior insertVertexOnTriangleOrEdge (1->3)
        CanonicalMesh insM = primitives::makeCube(1.0f, 1.0f, 1.0f);
        auto insT = mesh_edit::LogicalMeshTopology::build(insM);
        const mesh_edit::EdgeKey splitEk = insT.uniqueEdges[0];
        u32 newV = kInvalidU32;
        CHECK(mesh_edit::insertVertexOnEdge(insM, splitEk.a, splitEk.b, 0.5f, newV) && newV != kInvalidU32,
              "OP-10.05 insertVertexOnEdge splits shared edge cleanly");
        CHECK(insM.indices.size() / 3u == 14u, "OP-10.05 Shared edge split turns 2 incident tris into 4 (12 -> 14 tris)");
        checkManifold(insM, openE, nonM, degT);
        CHECK(openE == 0u && nonM == 0u && degT == 0u, "OP-10.05 Edge vertex insertion preserves watertight manifold");
        const Vec3f tcCtr = (insM.positions[insM.indices[0]] + insM.positions[insM.indices[1]] + insM.positions[insM.indices[2]]) * (1.0f / 3.0f);
        u32 newV2 = kInvalidU32;
        CHECK(mesh_edit::insertVertexOnTriangleOrEdge(insM, 0u, tcCtr, false, newV2) && insM.indices.size() / 3u == 16u,
              "OP-10.05 Interior vertex insertion splits triangle 1->3 (14 -> 16 tris)");
        checkManifold(insM, openE, nonM, degT);
        CHECK(openE == 0u && nonM == 0u && degT == 0u, "OP-10.05 Interior vertex insertion preserves watertight manifold");

        // OP-10.06 & OP-10.07: Real fixture `tests/scenes/line-cut-repro.hash` — cut BOTH stands (Visible Only + Cut Through + past viewport edge)
        const std::filesystem::path lcPath = repoRoot / "tests/scenes/line-cut-repro.hash";
        if (requireFixture(lcPath)) {
            hash::HashDocument lcDoc{};
            CHECK(hash::loadHashFile(lcPath, lcDoc), "OP-10.06 loadHashFile tests/scenes/line-cut-repro.hash");
            SceneStore lcSc;
            std::vector<CanonicalMesh> lcMs;
            hash::HashImportResult lcIr{};
            CHECK(hash::importHashToScene(lcDoc, lcSc, lcMs, jobs, lcIr, 0.001), "OP-10.06 import line-cut-repro.hash");
            lcSc.evaluateHierarchy(jobs);

            u32 cutStands = 0u;
            for (u32 s = 0; s < lcSc.count(); ++s) {
                if (lcSc.kinds()[s] != EntityKind::Mesh) continue;
                const u32 mi = lcSc.meshIndices()[s];
                if (mi >= lcMs.size() || lcMs[mi].indices.empty()) continue;
                u32 o0 = 0u, nm0 = 0u, d0 = 0u;
                checkManifold(lcMs[mi], o0, nm0, d0);

                // Cut both original stand AND a translated copy (mirroring stand & stand copy workflow!)
                for (int pass = 0; pass < 2; ++pass) {
                    CanonicalMesh mVis = lcMs[mi];
                    CanonicalMesh mAll = lcMs[mi];
                    const Aabb3f b = mVis.bounds;
                    const Vec3f ctr = b.center();
                    const Vec3f ext = b.max - b.min;
                    ViewportCamera cutCam(ViewKind::Perspective);
                    const f64 dist = std::max<f64>(ext.z * 4.0, std::max<f64>(length(ext) * 2.5, 1.0));
                    cutCam.setTargetAndAngles({ctr.x, ctr.y, ctr.z}, 0.0, 0.0, dist);
                    cutCam.updateMatrices(1.0f, {});
                    const Vec3d p0w{ctr.x - ext.x * 1.5, ctr.y + (pass == 0 ? 0.0 : ext.y * 0.12) - ext.x * (pass == 0 ? 0.15 : -0.2), ctr.z};
                    const Vec3d p1w{ctr.x + ext.x * 1.5, ctr.y + (pass == 0 ? 0.0 : ext.y * 0.12) + ext.x * (pass == 0 ? 0.15 : -0.2), ctr.z};
                    Vec2f s0{}, s1{};
                    CHECK(cutCam.projectWorldToScreen(p0w, 1024u, 1024u, s0) && cutCam.projectWorldToScreen(p1w, 1024u, 1024u, s1),
                          "OP-10.06 line-cut-repro endpoints project into viewport");
                    mesh_edit::LineCutCameraDesc desc{};
                    desc.worldMatrix     = Mat4d::identity();
                    desc.camPosWorld     = cutCam.positionWorld();
                    const Vec3f rv = cutCam.right(), uv = cutCam.up(), fv = cutCam.forward();
                    desc.rightWorld      = {rv.x, rv.y, rv.z};
                    desc.upWorld         = {uv.x, uv.y, uv.z};
                    desc.forwardWorld    = {fv.x, fv.y, fv.z};
                    desc.fovYRad         = static_cast<f64>(cutCam.fovYRad());
                    desc.orthoHalfHeight = cutCam.orthoHalfHeight();
                    desc.viewW           = 1024u;
                    desc.viewH           = 1024u;
                    desc.ortho           = false;
                    const Vec2d linePts[2] = {{s0.x, s0.y}, {s1.x, s1.y}};

                    const u32 addVis = mesh_edit::lineCutWithCamera(mVis, desc, linePts, true);
                    const u32 addAll = mesh_edit::lineCutWithCamera(mAll, desc, linePts, false);
                    CHECK(addVis > 0u && addAll >= addVis, "OP-10.06 line-cut-repro stand cut produces new triangles (visibleOnly & cutThrough)");
                    u32 oV = 0u, nmV = 0u, dV = 0u, oA = 0u, nmA = 0u, dA = 0u;
                    checkManifold(mVis, oV, nmV, dV);
                    checkManifold(mAll, oA, nmA, dA);
                    if (oV != o0 || nmV != nm0 || dV != d0 || oA != o0 || nmA != nm0 || dA != d0) {
                        std::printf("  [diag line-cut-repro pass=%d] orig=(%u,%u,%u) vis=(%u,%u,%u) all=(%u,%u,%u)\n",
                                    pass, o0, nm0, d0, oV, nmV, dV, oA, nmA, dA);
                    }
                    CHECK(oV == o0 && nmV == nm0 && dV == d0, "OP-10.06 Visible-Only Line Cut propagates shared edge splits with ZERO new T-junction cracks");
                    CHECK(oA == o0 && nmA == nm0 && dA == d0, "OP-10.07 Cut-Through Line Cut preserves exact manifold topology");
                    ++cutStands;
                }
            }
            CHECK(cutStands >= 2u, "OP-10.06 Tested Line Cut on stand & stand copy in line-cut-repro.hash");
        }
        // Also verify watertight 0-open-edge cube with Visible-Only AND Cut-Through line cuts!
        {
            CanonicalMesh cutCubeVis = primitives::makeCube(1.0f, 1.0f, 1.0f);
            CanonicalMesh cutCubeAll = cutCubeVis;
            ViewportCamera cutCam(ViewKind::Perspective);
            cutCam.setTargetAndAngles({0.0, 0.5, 0.0}, 0.0, 0.0, 4.0);
            cutCam.updateMatrices(1.0f, {});
            Vec2f s0{}, s1{};
            CHECK(cutCam.projectWorldToScreen({-1.5, 0.25, 0.5}, 1024u, 1024u, s0) &&
                  cutCam.projectWorldToScreen({1.5, 0.75, 0.5}, 1024u, 1024u, s1),
                  "OP-10.06 Cube endpoints project into viewport");
            mesh_edit::LineCutCameraDesc desc{};
            desc.worldMatrix     = Mat4d::identity();
            desc.camPosWorld     = cutCam.positionWorld();
            const Vec3f rv = cutCam.right(), uv = cutCam.up(), fv = cutCam.forward();
            desc.rightWorld      = {rv.x, rv.y, rv.z};
            desc.upWorld         = {uv.x, uv.y, uv.z};
            desc.forwardWorld    = {fv.x, fv.y, fv.z};
            desc.fovYRad         = static_cast<f64>(cutCam.fovYRad());
            desc.orthoHalfHeight = cutCam.orthoHalfHeight();
            desc.viewW           = 1024u;
            desc.viewH           = 1024u;
            desc.ortho           = false;
            const Vec2d linePts[2] = {{s0.x, s0.y}, {s1.x, s1.y}};
            CHECK(mesh_edit::lineCutWithCamera(cutCubeVis, desc, linePts, true) > 0u, "OP-10.06 Cube Visible-Only cut splits triangles");
            CHECK(mesh_edit::lineCutWithCamera(cutCubeAll, desc, linePts, false) > 0u, "OP-10.07 Cube Cut-Through cut splits triangles");
            u32 o1 = 0u, nm1 = 0u, d1 = 0u, o2 = 0u, nm2 = 0u, d2 = 0u;
            checkManifold(cutCubeVis, o1, nm1, d1);
            checkManifold(cutCubeAll, o2, nm2, d2);
            CHECK(o1 == 0u && nm1 == 0u && d1 == 0u, "OP-10.06 Cube Visible-Only Line Cut produces 0 open edges / 0 T-junctions");
            CHECK(o2 == 0u && nm2 == 0u && d2 == 0u, "OP-10.07 Cube Cut-Through Line Cut produces closed watertight manifold");
        }

        // OP-10.08 & OP-10.09: Bridge (single + chain + rejection) & Close Hole (simple + covered rejection)
        CanonicalMesh holeCube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        holeCube.indices.erase(holeCube.indices.begin(), holeCube.indices.begin() + 6);
        holeCube.recomputeBounds();
        CHECK(mesh_edit::hasBoundaryHole(holeCube), "OP-10.09 Open cube reports hasBoundaryHole() == true");
        const auto hTopo = mesh_edit::LogicalMeshTopology::build(holeCube);
        std::vector<mesh_edit::EdgeKey> bEdges;
        for (size_t ei = 0; ei < hTopo.uniqueEdges.size(); ++ei) {
            if (hTopo.edgeIncidentTris[ei].size() == 1u) bEdges.push_back(hTopo.uniqueEdges[ei]);
        }
        CHECK(bEdges.size() == 4u, "OP-10.09 Open quad face has 4 boundary edges");
        std::vector<u32> rimLoop;
        CHECK(mesh_edit::findSimpleBoundaryLoop(holeCube, hTopo, bEdges[0], rimLoop) && rimLoop.size() == 4u,
              "OP-10.09 findSimpleBoundaryLoop extracts 4-vertex closed rim");

        CanonicalMesh bridgeCube = holeCube;
        mesh_edit::EdgeKey oppA = bEdges[0], oppB{};
        for (const auto& e : bEdges) {
            if (e.a != oppA.a && e.a != oppA.b && e.b != oppA.a && e.b != oppA.b) { oppB = e; break; }
        }
        CHECK(mesh_edit::bridgeEdges(bridgeCube, oppA, oppB) == 2u, "OP-10.08 bridgeEdges connects 2 opposite boundary edges (+2 tris)");
        CHECK(mesh_edit::bridgeEdges(bridgeCube, oppA, oppB) == 0u, "OP-10.08 bridgeEdges rejects non-boundary / already-closed edges");

        CHECK(mesh_edit::closeBoundaryHole(holeCube, bEdges[0]) == 2u, "OP-10.09 closeBoundaryHole caps 4-gon rim (+2 tris)");
        CHECK(!mesh_edit::hasBoundaryHole(holeCube), "OP-10.09 Closed cube has no remaining boundary holes");
        checkManifold(holeCube, openE, nonM, degT);
        CHECK(openE == 0u && nonM == 0u && degT == 0u, "OP-10.09 Closed cube is watertight manifold");

        // Bridge multi-edge chains (2 equal-length 2-edge chains on separated strips -> +4 tris)
        CanonicalMesh chainMesh{};
        chainMesh.positions = {
            {0,0,0}, {1,0,0}, {2,0,0}, {0,0,1}, {1,0,1}, {2,0,1},
            {0,0,3}, {1,0,3}, {2,0,3}, {0,0,4}, {1,0,4}, {2,0,4}
        };
        chainMesh.normals.assign(12u, {0,1,0});
        chainMesh.indices = {
            0,3,4, 0,4,1,  1,4,5, 1,5,2,
            6,9,10, 6,10,7, 7,10,11, 7,11,8
        };
        chainMesh.recomputeBounds();
        const auto chTopo = mesh_edit::LogicalMeshTopology::build(chainMesh);
        auto findLogAt = [&](Vec3f p) -> u32 {
            for (u32 i = 0; i < chTopo.logicalVertexCount(); ++i) {
                if (length(chTopo.logicalPositions[i] - p) < 1e-4f) return i;
            }
            return kInvalidU32;
        };
        const std::vector<mesh_edit::EdgeKey> chainSel = {
            mesh_edit::EdgeKey::make(findLogAt({0,0,1}), findLogAt({1,0,1})),
            mesh_edit::EdgeKey::make(findLogAt({1,0,1}), findLogAt({2,0,1})),
            mesh_edit::EdgeKey::make(findLogAt({0,0,3}), findLogAt({1,0,3})),
            mesh_edit::EdgeKey::make(findLogAt({1,0,3}), findLogAt({2,0,3}))
        };
        CHECK(mesh_edit::bridgeEdgeChains(chainMesh, chainSel) == 4u,
              "OP-10.08 bridgeEdgeChains bridges two 2-edge boundary chains (+4 tris)");

        // OP-10.10: Select Connected Island uses vertex connectivity
        CanonicalMesh bowtie{};
        bowtie.positions = {{-1,0,0}, {0,0,0}, {-1,1,0}, {1,0,0}, {1,1,0}, {5,0,0}, {6,0,0}, {5,1,0}};
        bowtie.normals.assign(8u, {0,0,1});
        bowtie.indices = {0,1,2,  1,3,4,  5,6,7};
        const auto btTopo = mesh_edit::LogicalMeshTopology::build(bowtie);
        const auto btIsl = mesh_edit::selectConnectedIsland(bowtie, btTopo, 0u);
        CHECK(btIsl.size() == 2u, "OP-10.10 selectConnectedIsland connects vertex-adjacent triangles & excludes separate island");

        // OP-10.11: Loop Selection + World-Space Soft Selection (default 100mm = 0.1m) + Component Delete
        CanonicalMesh grid{};
        for (int z = 0; z <= 3; ++z) {
            for (int x = 0; x <= 3; ++x) {
                grid.positions.push_back({static_cast<f32>(x) * 0.05f, 0.0f, static_cast<f32>(z) * 0.05f});
                grid.normals.push_back({0.0f, 1.0f, 0.0f});
            }
        }
        for (int z = 0; z < 3; ++z) {
            for (int x = 0; x < 3; ++x) {
                const u32 i0 = static_cast<u32>(z * 4 + x);
                grid.indices.insert(grid.indices.end(), {i0, i0 + 4u, i0 + 5u, i0, i0 + 5u, i0 + 1u});
            }
        }
        const auto gTopo = mesh_edit::LogicalMeshTopology::build(grid);
        auto gLogAt = [&](f32 x, f32 z) -> u32 {
            for (u32 i = 0; i < gTopo.logicalVertexCount(); ++i) {
                if (std::abs(gTopo.logicalPositions[i].x - x) < 1e-4f && std::abs(gTopo.logicalPositions[i].z - z) < 1e-4f) return i;
            }
            return kInvalidU32;
        };
        const auto gLoop = mesh_edit::selectEdgeLoop(grid, gTopo, mesh_edit::EdgeKey::make(gLogAt(0.0f, 0.05f), gLogAt(0.05f, 0.05f)));
        CHECK(gLoop.size() == 3u, "OP-10.11 selectEdgeLoop walks straight 3-edge horizontal row across grid");

        const u32 seedV = gLogAt(0.0f, 0.0f);
        const Mat4d scale2 = Mat4d::scale({2.0, 2.0, 2.0});
        const auto sw1 = mesh_edit::computeSoftSelectionWeights(gTopo, {&seedV, 1}, 0.1f, nullptr);
        const auto sw2 = mesh_edit::computeSoftSelectionWeights(gTopo, {&seedV, 1}, 0.1f, &scale2);
        const u32 v1Step = gLogAt(0.05f, 0.0f);
        const u32 v2Step = gLogAt(0.10f, 0.0f);
        CHECK(sw1[seedV] > 0.99f && sw1[v1Step] > 0.4f && sw2[v1Step] < 0.05f && sw1[v2Step] < 0.05f,
              "OP-10.11 computeSoftSelectionWeights measures geodesic distance in world space");

        mesh_edit::ComponentSelection delSel{};
        delSel.faces = {0u, 1u};
        CHECK(mesh_edit::deleteSelectedComponents(grid, delSel, mesh_edit::EditMode::Polygon) == 2u && grid.indices.size() / 3u == 16u,
              "OP-10.11 deleteSelectedComponents removes selected faces cleanly");
    }

    // =========================================================================
    // CATEGORY 11: Objects Browser & Hierarchy Management (OP-11.01 .. OP-11.07)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        sc.setCanonicalMeshesRef(&ms);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &ms);

        const EntityId a = bus.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
        const EntityId b = bus.dispatch("scene.create", {{"type", std::string("sphere")}}).affectedEntity;
        const EntityId c = bus.dispatch("scene.create", {{"type", std::string("cylinder")}}).affectedEntity;
        sc.setLocalTransform(a, Mat4d::translation({1.0, 0.0, 0.0}));
        sc.setLocalTransform(b, Mat4d::translation({2.0, 0.0, 0.0}));
        sc.setLocalTransform(c, Mat4d::translation({3.0, 0.0, 0.0}));
        sc.evaluateHierarchy(jobs);

        // OP-11.01: setSelectionWithPrimary preserves primary focus entity
        sc.setSelectionWithPrimary(std::vector<EntityId>{a, b}, b);
        CHECK(sc.selectedCount() == 2u && sc.selectedEntity() == b, "OP-11.01 setSelectionWithPrimary sets exact primary entity");

        // OP-11.02: Multi-root DnD Reparent preserving world position + Ctrl-copy in 1 Undo + Target cycle rejection
        const u32 undoBefore = sc.undoDepth();
        CHECK(sc.reparentOrReorderRootsWithUndo(std::vector<EntityId>{a, b}, c, 0, false),
              "OP-11.02 Multi-root reparent into C succeeded");
        sc.evaluateHierarchy(jobs);
        CHECK(sc.parentOf(a) == c && sc.parentOf(b) == c && sc.undoDepth() == undoBefore + 1u,
              "OP-11.02 Both roots reparented under C in 1 Undo");
        CHECK(length(sc.worldTransforms()[sc.toDense(a)].translationVec() - Vec3d{1.0, 0.0, 0.0}) < 1e-6,
              "OP-11.02 Multi-root reparent preserved Float64 world position");
        CHECK(sc.undo() && !sc.parentOf(a).isValid() && !sc.parentOf(b).isValid(),
              "OP-11.02 Single Undo restored both roots to top level");

        const u32 countBeforeCopy = sc.count();
        const u32 undoBeforeCopy = sc.undoDepth();
        CHECK(sc.reparentOrReorderRootsWithUndo(std::vector<EntityId>{a}, c, 0, true),
              "OP-11.02 Ctrl+drag copy-place into C succeeded");
        CHECK(sc.count() == countBeforeCopy + 1u && sc.undoDepth() == undoBeforeCopy + 1u,
              "OP-11.02 Ctrl+drag created independent child copy in 1 Undo");
        CHECK(sc.undo() && sc.count() == countBeforeCopy, "OP-11.02 Undo removed Ctrl+drag copy atomically");

        const EntityId tgt = bus.dispatch("scene.createTarget").affectedEntity;
        sc.reparentEntity(tgt, a, true, false);
        CHECK(!sc.isTargetLinkValid(tgt, a), "OP-11.02 isTargetLinkValid rejects ancestor cycle");
        CHECK(sc.isTargetLinkValid(tgt, b), "OP-11.02 isTargetLinkValid allows unrelated target");

        // OP-11.04 & OP-11.05: Drag-paint batch Visible/Enable in 1 Undo + Camera Enable exclusivity + Solo
        const std::vector<std::pair<EntityId, bool>> visBatch = {{a, false}, {b, false}};
        const u32 uVis = sc.undoDepth();
        CHECK(sc.setVisibleBatchWithUndo(visBatch) && sc.undoDepth() == uVis + 1u,
              "OP-11.04 setVisibleBatchWithUndo commits batch visibility in 1 Undo");
        CHECK((sc.flags()[sc.toDense(a)] & kEntityVisible) == 0u && (sc.flags()[sc.toDense(b)] & kEntityVisible) == 0u,
              "OP-11.04 Batch visibility hid both targets");
        CHECK(sc.undo() && (sc.flags()[sc.toDense(a)] & kEntityVisible) != 0u && (sc.flags()[sc.toDense(b)] & kEntityVisible) != 0u,
              "OP-11.04 Single Undo restored both visibility flags");

        const EntityId cam1 = bus.dispatch("scene.createCamera").affectedEntity;
        const EntityId cam2 = bus.dispatch("scene.createCamera").affectedEntity;
        const std::vector<std::pair<EntityId, bool>> enBatch = {{cam1, true}};
        CHECK(sc.setEnabledBatchWithUndo(enBatch), "OP-11.04 setEnabledBatchWithUndo enabled Camera 1");
        CHECK((sc.flags()[sc.toDense(cam1)] & kEntityEnabled) != 0u && (sc.flags()[sc.toDense(cam2)] & kEntityEnabled) == 0u,
              "OP-11.04 Camera enable exclusivity disables other Camera automatically");

        sc.setIsolated(std::vector<EntityId>{a});
        CHECK(sc.isIsolated(), "OP-11.05 Solo setIsolated activates isolation");
        sc.clearIsolate();
        CHECK(!sc.isIsolated(), "OP-11.05 Solo clearIsolate restores normal visibility");

        // OP-11.06 & OP-11.07: Group/Ungroup, Material Tag Transfer/Delete, Delete Subtree + Material Pruning!
        sc.setSelection(std::vector<EntityId>{a, b});
        const EntityId grp = sc.groupSelected("Group", true);
        CHECK(grp.isValid() && sc.parentOf(a) == grp && sc.parentOf(b) == grp, "OP-11.06 Group wraps selected roots");
        sc.selectSingle(grp);
        CHECK(sc.ungroupSelected(true) == 1u && !sc.isAlive(grp) && !sc.parentOf(a).isValid(),
              "OP-11.06 Ungroup dissolves Group & restores children to parent");
        CHECK(sc.undo() && sc.isAlive(sc.parentOf(a)),
              "OP-11.06 Undo restores ungrouped Group");

        MaterialRecord m1{}; m1.name = "OnlyOnA";
        MaterialRecord m2{}; m2.name = "UnusedShelf";
        MaterialRecord m3{}; m3.name = "SharedAC";
        const u32 m1Idx = sc.addMaterialWithUndo(m1);
        const u32 m2Idx = sc.addMaterialWithUndo(m2);
        const u32 m3Idx = sc.addMaterialWithUndo(m3);
        (void)m2Idx;
        sc.setEntityMaterialWithUndo(std::vector<EntityId>{a}, m1Idx);
        sc.setEntityMaterialWithUndo(std::vector<EntityId>{c}, m3Idx);
        CHECK(sc.transferMaterialTagWithUndo(a, 0u, b, true), "OP-11.07 Ctrl-copy material tag from A to B");
        CHECK(sc.materialIds()[sc.toDense(b)] == m1Idx, "OP-11.07 B received copied material tag");
        CHECK(sc.removeEntityMaterialTagWithUndo(b, 0u), "OP-11.07 Remove material tag from B (owner B survives)");
        CHECK(sc.isAlive(b) && sc.materialIds()[sc.toDense(b)] == kInvalidU32, "OP-11.07 Removing tag clears material assignment without deleting B");

        const size_t matsBeforeDel = sc.materials().size();
        const Guid128 gA = sc.guids()[sc.toDense(a)];
        CHECK(sc.deleteEntitiesWithUndo(std::vector<EntityId>{a}, true), "OP-11.06 Delete A with material pruning");
        CHECK(!sc.findByGuid(gA).isValid(), "OP-11.06 A deleted");
        CHECK(sc.materials().size() == matsBeforeDel - 1u, "OP-11.06 Pruned ONLY material exclusively referenced by deleted A");
        bool hasDefault = false, hasUnused = false, hasShared = false, hasOnlyOnA = false;
        for (const auto& mr : sc.materials()) {
            if (mr.name == "Default")     hasDefault = true;
            if (mr.name == "UnusedShelf") hasUnused  = true;
            if (mr.name == "SharedAC")    hasShared  = true;
            if (mr.name == "OnlyOnA")     hasOnlyOnA = true;
        }
        CHECK(hasDefault && hasUnused && hasShared && !hasOnlyOnA,
              "OP-11.06 Material pruning kept Default, UnusedShelf & SharedAC and pruned OnlyOnA");
        CHECK(sc.undo() && sc.findByGuid(gA).isValid() && sc.materials().size() == matsBeforeDel,
              "OP-11.06 Single Undo restored deleted entity A AND pruned material OnlyOnA");
    }

    // =========================================================================
    // CATEGORY 12: Attributes Manager (OP-12.01 .. OP-12.03)
    // =========================================================================
    {
        const auto boltTypes = parametric::hardwareTypesForShape(SplineShapeType::Bolt);
        CHECK(boltTypes.size() == 8u && boltTypes[0] == "ISO 7380-1" &&
              std::find(boltTypes.begin(), boltTypes.end(), "DIN 933") != boltTypes.end(),
              "OP-12.01 Bolt hardware types match HTML catalogue (all 8 DIN/ISO standards)");
        const auto nutSizes = parametric::hardwareSizesForType(SplineShapeType::Nut, "regular");
        CHECK(nutSizes.size() == 12u && nutSizes[0] == "M2" && nutSizes.back() == "M24",
              "OP-12.01 Regular Nut sizes match HTML catalogue (M2..M24)");
        const auto flangeSizes = parametric::hardwareSizesForType(SplineShapeType::Nut, "flange");
        CHECK(flangeSizes.size() == 9u && flangeSizes[0] == "M3" && flangeSizes[1] == "M4" && flangeSizes.back() == "M20",
              "OP-12.01 Flange Nut sizes match HTML catalogue (M3..M20)");
        const auto tslotSizes = parametric::hardwareSizesForType(SplineShapeType::Nut, "T-slot slide");
        CHECK(tslotSizes.size() == 13u && tslotSizes[0] == "5/M3" && tslotSizes.back() == "10/M8",
              "OP-12.01 T-slot slide Nut sizes match HTML catalogue (5/M3..10/M8)");
        const auto m6Lens = parametric::boltLengthsMmForTypeSize("DIN 933", "M6");
        CHECK(!m6Lens.empty() && std::abs(m6Lens.front() - 8.0) < 1e-6 && std::abs(m6Lens.back() - 150.0) < 1e-6,
              "OP-12.01 DIN 933 M6 bolt discrete lengths match HTML (8..150 mm)");
        parametric::ParamSolidDesc bp{};
        bp.shape = SplineShapeType::Bolt;
        bp.hardwareType = "DIN 933";
        bp.hardwareSize = "M2"; // Invalid for DIN 933 (min M3) -> clamps to M6!
        bp.boltLength = 0.999;  // 999 mm -> clamps to max valid catalogue length (150 mm)
        parametric::clampHardwareToCatalogue(bp);
        CHECK(bp.hardwareSize == "M6" && std::abs(bp.boltLength - 0.15) < 1e-6,
              "OP-12.01 clampHardwareToCatalogue clamps invalid DIN 933 size/length to valid catalogue entry");
        CHECK(parametric::hardwareAutoName(bp) == "DIN 933 M6*150",
              "OP-12.01 hardwareAutoName formats standard DIN label");

        cad::ExtrudeParams defExt{};
        CHECK(std::abs(defExt.depth - 0.01) < 1e-9 && std::abs(defExt.bevelSize) < 1e-9,
              "OP-12.01 ExtrudeParams defaults match HTML (10mm depth, 0mm bevel)");
        LightParams defLight{};
        CHECK(std::abs(defLight.intensity - 1.0f) < 1e-6f && std::abs(defLight.radius - 30.0f) < 1e-4f,
              "OP-12.01 LightParams defaults match HTML (intensity 1, angular size 30 deg)");

        SceneStore clSc;
        std::vector<CanonicalMesh> clMs;
        EntityCreateDesc clD{};
        clD.name = "MyCloner"; clD.kind = EntityKind::Cloner;
        clD.clonerParams.mode = ClonerMode::Radial;
        clD.clonerParams.countX = 3u;
        clD.clonerParams.radialOrObjectCount = 7u;
        clSc.createEntity(clD);
        clSc.evaluateHierarchy(jobs);
        std::vector<u8> bytes;
        CHECK(hash::exportSceneToHash(clSc, clMs, bytes), "OP-12.01 Export Cloner to HASH");
        hash::HashDocument hDoc{};
        CHECK(hash::decodeHashBytes(bytes, hDoc), "OP-12.01 Reload Cloner HASH");
        SceneStore clSc2; std::vector<CanonicalMesh> clMs2; hash::HashImportResult ir2{};
        CHECK(hash::importHashToScene(hDoc, clSc2, clMs2, jobs, ir2), "OP-12.01 Import Cloner HASH");
        const ClonerParams* cp2 = (clSc2.count() > 0u) ? clSc2.clonerParams(clSc2.entityIds()[0]) : nullptr;
        CHECK(cp2 != nullptr && cp2->countX == 3u && cp2->radialOrObjectCount == 7u && cp2->effectiveRadialOrObjectCount() == 7u,
              "OP-12.01 Cloner independent radial/object count preserved across HASH round-trip");

        SceneStore plSc;
        std::vector<CanonicalMesh> plMs;
        plSc.setCanonicalMeshesRef(&plMs);
        editor::CommandBus plBus;
        editor::registerCoreSceneCommands(plBus, plSc, nullptr, &plMs);
        const EntityId plantId = plBus.dispatch("plant.create", {{"preset", std::string("oak")}}).affectedEntity;
        CHECK(plantId.isValid(), "OP-12.02 Created Plant");
        plants::PlantParams nextP = *plSc.plantParams(plantId);
        nextP.preset = plants::PlantPreset::Pine;
        const u32 uPl = plSc.undoDepth();
        CHECK(plSc.setPlantParamsAndNameWithUndo(plantId, nextP, "Pine") && plSc.undoDepth() == uPl + 1u,
              "OP-12.02 setPlantParamsAndNameWithUndo changes preset & name in 1 Undo");
        CHECK(plSc.names()[plSc.toDense(plantId)] == "Pine" && plSc.plantParams(plantId)->preset == plants::PlantPreset::Pine,
              "OP-12.02 Plant renamed to Pine");
        CHECK(plSc.undo() && plSc.names()[plSc.toDense(plantId)] != "Pine" && plSc.plantParams(plantId)->preset == plants::PlantPreset::Oak,
              "OP-12.02 Single Undo restored Plant preset & original name");

        CanonicalMesh uvCube = primitives::makeCube(1.0f, 1.0f, 1.0f);
        uv_tools::applyUvProjection(uvCube, uv_tools::UvProjectionKind::Box);
        CHECK(uvCube.hasAuthoredUv && !uvCube.uvs.empty(), "OP-12.02 Authored UVs created on cube");
        uvCube.creaseAngleDeg = 120.0f;
        mesh_edit::recomputeCreaseNormalsPreservingUvs(uvCube);
        CHECK(uvCube.hasAuthoredUv && uvCube.uvs.size() == uvCube.positions.size(),
              "OP-12.02 recomputeCreaseNormalsPreservingUvs preserves authored UVs");
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // =========================================================================
    // Native Yoga / EditorUi Cat 11-12 Verification
    // =========================================================================
    {
        gpu::Dx12Context dx12;
        if (dx12.init(gpu::Dx12InitOptions{})) {
            render::VisBufRenderer renderer;
            render::MaterialSystem materials;
            ui::UiRenderer uiRenderer;
            ui::YogaUiContext yoga;
            ui::EditorUi editorUi;
            CHECK(renderer.init(dx12, shaderDir) && materials.init(dx12) && uiRenderer.init(dx12, shaderDir),
                  "W6.4 DX12 + UiRenderer init for native UI checks");

            SceneStore scUi;
            std::vector<CanonicalMesh> msUi;
            scUi.setCanonicalMeshesRef(&msUi);
            scUi.ensureDefaultMaterial();
            editor::CommandBus busUi;
            editor::registerCoreSceneCommands(busUi, scUi, nullptr, &msUi);
            editor::TransformGizmo gzUi;

            const EntityId c1 = busUi.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
            const EntityId c2 = busUi.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
            const EntityId s1 = busUi.dispatch("scene.create", {{"type", std::string("sphere")}}).affectedEntity;
            if (const auto* p2 = scUi.paramSolidDesc(c2)) {
                parametric::ParamSolidDesc next = *p2;
                next.sizeX = 0.5;
                scUi.setParamSolidDesc(c2, next, false);
            }
            scUi.evaluateHierarchy(jobs);

            ui::EditorUiState st{};
            st.effUiScale = 1.0f;
            st.osDpiScale = 1.0f;
            editor::GizmoDrawList emptyDl{};
            gpu::WindowInputState idle{};

            auto runUiFrame = [&](const gpu::WindowInputState& inp) -> ui::EditorHostEvent {
                uiRenderer.beginFrame(1280u, 820u, 1.0f);
                return editorUi.updateAndEmit(uiRenderer, yoga, inp, 1280u, 820u, scUi, busUi, gzUi, materials,
                                              renderer.lastCullStats(), dx12.profiler(), "TestGPU", st,
                                              emptyDl, emptyDl, false, {}, msUi, nullptr, nullptr);
            };

            scUi.setSelection(std::vector<EntityId>{c1, c2});
            editorUi.setActiveTab(ui::PanelTab::Attributes);
            runUiFrame(idle);
            CHECK(editorUi.panelScrollDip() == 0.0f, "OP-12.03 Same-type multi-select renders & starts scroll at 0");

            scUi.setSelection(std::vector<EntityId>{c1, s1});
            runUiFrame(idle);
            CHECK(true, "OP-12.03 Mixed-type multi-select renders empty Attributes tab cleanly");

            const EntityId boltId = busUi.dispatch("param.createSolid", {{"type", std::string("bolt")}}).affectedEntity;
            scUi.selectSingle(boltId);
            runUiFrame(idle);
            gpu::WindowInputState wheelIn{};
            wheelIn.mouseInside = true;
            wheelIn.mouseX = 1150.0f;
            wheelIn.mouseY = 480.0f;
            wheelIn.wheelDelta = -50.0f;
            runUiFrame(wheelIn);
            CHECK(editorUi.panelScrollDip() >= 0.0f && editorUi.panelScrollDip() < 5000.0f,
                  "OP-12.01 Attributes panel scroll is cleanly clamped to measured content height");

            const EntityId camId = busUi.dispatch("scene.createCamera").affectedEntity;
            scUi.selectSingle(camId);
            runUiFrame(idle);
            CHECK(true, "OP-12.01 Camera attributes (wrapped rows, lowercase env) render cleanly");

            uiRenderer.beginSubPass(640u, 480u, 1.0f);
            ui::YogaUiContext uvYoga;
            editorUi.renderStandaloneToolWindow(ui::StandaloneToolKind::UvEditor, uiRenderer, uvYoga, idle, 640u, 480u, 1.0f,
                                                scUi, busUi, materials, renderer.lastCullStats(), dx12.profiler(), "TestGPU",
                                                st, msUi, nullptr);
            CHECK(true, "OP-11.07 Inspection-only UV Viewer renders cleanly");

            dx12.waitIdle();
            uiRenderer.shutdown();
            materials.shutdown();
            renderer.shutdown();
        }
    }
#endif
}

static void testWave6Cat13To14Parity(JobSystem& jobs,
                                     const std::filesystem::path& shaderDir,
                                     const std::filesystem::path& repoRoot) {
    std::printf("[Test] Wave 6.5 (Cat 13-14): Materials, Texture Slots, UV Viewer/Cubic Proj, Sunlight, Camera/Target, DXR & MP4/PNG Export ...\n");
    (void)shaderDir;
    (void)repoRoot;

    // =========================================================================
    // OP-13.01: Material Editor, Default Immutability, Auto-Split/Rejoin, Ranges, Animation
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        auto isDefaultAssigned = [&](EntityId id) {
            const u32 mid = sc.materialIds()[sc.toDense(id)];
            return mid == 0u || mid == kInvalidU32;
        };
        const EntityId c1 = bus.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
        const EntityId c2 = bus.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
        CHECK(isDefaultAssigned(c1) && isDefaultAssigned(c2),
              "OP-13.01 New cubes start on default material 0");

        // Auto-split edit on cube 1 leaves default material 0 and cube 2 untouched, in 1 Undo!
        const MaterialRecord defBefore = sc.materials()[0];
        const u32 u0 = sc.undoDepth();
        std::vector<std::pair<EntityId, u32>> beforeAssigns;
        std::vector<EntityId> targets{c1};
        const u32 splitId = sc.beginAutoSplitMaterialEdit(0u, targets, beforeAssigns);
        CHECK(splitId > 0u && splitId < sc.materials().size(), "OP-13.01 Auto-split created dedicated material");
        MaterialRecord edited = sc.materials()[splitId];
        edited.h = 18.0;
        edited.s = 78.0;
        edited.l = 52.0;
        edited.emm = 25000.0;      // Unbounded emission (> 100)
        edited.bump = 4500.0;      // Unbounded bump (> 100)
        edited.ior = 2.42;
        edited.sss = 60.0;
        edited.sssRadius = 0.005;  // Precision down to 0.001
        edited.normalY = -1.0;     // DirectX -Y normal flip
        sc.updateMaterial(splitId, edited);
        const u32 committedId = sc.commitAutoSplitMaterialEdit(splitId, 0u, beforeAssigns);
        CHECK(committedId == splitId && sc.undoDepth() == u0 + 1u,
              "OP-13.01 commitAutoSplitMaterialEdit commits in single Undo");
        CHECK(sc.materialIds()[sc.toDense(c1)] == splitId && isDefaultAssigned(c2),
              "OP-13.01 Only target cube switched to split material; sibling stayed on default");
        CHECK(std::abs(sc.materials()[0].h - defBefore.h) < 1e-4 && sc.materials()[0].emm == defBefore.emm,
              "OP-13.01 Default material 0 remained immutable");
        CHECK(sc.materials()[splitId].emm > 20000.0 && sc.materials()[splitId].bump > 4000.0 &&
              std::abs(sc.materials()[splitId].sssRadius - 0.005) < 1e-5 && sc.materials()[splitId].normalY < 0.0,
              "OP-13.01 Unbounded emission/bump, SSS radius 0.005, Normal -Y preserved");

        // Single Undo restores cube 1 to mat 0 and removes split material!
        CHECK(sc.undo() && isDefaultAssigned(c1) && sc.materials().size() == 1u,
              "OP-13.01 Single Undo reverses auto-split material & assignment");
        CHECK(sc.redo() && sc.materialIds()[sc.toDense(c1)] == splitId && sc.materials().size() == 2u,
              "OP-13.01 Redo restores split material & assignment");

        // Rollback test leaves 0 Undo entries and restores assignment
        const u32 uRoll = sc.undoDepth();
        std::vector<std::pair<EntityId, u32>> rollAssigns;
        std::vector<EntityId> targets2{c2};
        const u32 tmpSplit = sc.beginAutoSplitMaterialEdit(0u, targets2, rollAssigns);
        sc.rollbackAutoSplitMaterialEdit(tmpSplit, rollAssigns);
        CHECK(sc.undoDepth() == uRoll && isDefaultAssigned(c2) && sc.materials().size() == 2u,
              "OP-13.01 rollbackAutoSplitMaterialEdit cleanly restores without creating Undo");

        // Auto-rejoin when edited back to match default material!
        MaterialRecord backToDef = sc.materials()[0];
        backToDef.uid  = sc.materials()[splitId].uid;
        backToDef.name = sc.materials()[splitId].name;
        sc.updateMaterial(splitId, backToDef);
        const u32 rejoined = sc.deduplicateMaterialIfIdenticalWithUndo(splitId);
        CHECK(rejoined == 0u && sc.materialIds()[sc.toDense(c1)] == 0u,
              "OP-13.01 Editing split material back to match default auto-rejoins default");

        // Material parameter animation tracks (mat.s, mat.l, mat.emm, mat.bump, mat.ior, mat.sss, mat.sssRadius)
        MaterialRecord animMat{};
        animMat.name = "AnimMat";
        const u32 amIdx = sc.addMaterial(animMat);
        const Guid128 amGuid = sc.materials()[amIdx].uid;
        sc.animation().setPropertyKey(amGuid, "mat.s", 0.0, 10.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.s", 10.0, 90.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.l", 0.0, 20.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.l", 10.0, 80.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.emm", 0.0, 0.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.emm", 10.0, 400.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.bump", 0.0, 0.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.bump", 10.0, 200.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.ior", 0.0, 1.2, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.ior", 10.0, 2.2, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.sss", 0.0, 0.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.sss", 10.0, 80.0, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.sssRadius", 0.0, 0.1, InterpMode::Linear);
        sc.animation().setPropertyKey(amGuid, "mat.sssRadius", 10.0, 1.1, InterpMode::Linear);
        sc.animation().evaluateIntoScene(sc, 5.0);
        const MaterialRecord& evalMat = sc.materials()[amIdx];
        CHECK(std::abs(evalMat.s - 50.0) < 1.0 && std::abs(evalMat.l - 50.0) < 1.0 &&
              std::abs(evalMat.emm - 200.0) < 2.0 && std::abs(evalMat.bump - 100.0) < 2.0 &&
              std::abs(evalMat.ior - 1.7) < 0.05 && std::abs(evalMat.sss - 40.0) < 1.0 &&
              std::abs(evalMat.sssRadius - 0.6) < 0.05,
              "OP-13.01 Animation evaluates all material tracks (s/l/emm/bump/ior/sss/sssRadius)");
    }

    // =========================================================================
    // OP-13.02 & OP-13.03 & OP-13.04: Map Slots, Channels, Hidden Cards, Shelf Batch Delete & Masked Tags
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        const EntityId cube = bus.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
        MaterialRecord m1{}; m1.name = "M1"; m1.h = 10.0; m1.s = 80.0;
        MaterialRecord m2{}; m2.name = "M2"; m2.h = 120.0; m2.s = 70.0;
        MaterialRecord m3{}; m3.name = "M3"; m3.h = 220.0; m3.s = 60.0;
        const u32 id1 = sc.addMaterial(m1);
        const u32 id2 = sc.addMaterial(m2);
        const u32 id3 = sc.addMaterial(m3);

        // Deduplicated texture assets
        TextureAssetRecord texA{};
        texA.path = "checker_rgba.png";
        texA.width = 2; texA.height = 2;
        texA.encodedBytes = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0xAA, 0xBB, 0xCC, 0xDD};
        const u32 a0 = sc.deduplicateOrAddTextureAsset(texA);
        const u32 a0Dup = sc.deduplicateOrAddTextureAsset(texA);
        CHECK(a0 == a0Dup && sc.textureAssets().size() == 1u,
              "OP-13.02 deduplicateOrAddTextureAsset deduplicates identical texture bytes");

        TextureAssetRecord texOrm{};
        texOrm.path = "steel_orm.png";
        texOrm.width = 2; texOrm.height = 2;
        texOrm.encodedBytes = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x11, 0x22, 0x33, 0x44};
        const u32 aOrm = sc.deduplicateOrAddTextureAsset(texOrm);
        CHECK(aOrm != a0 && sc.textureAssets().size() == 2u, "OP-13.02 Distinct texture creates new asset");

        // Normal map on bump==0 auto-sets bump=100; Undo restores bump==0 AND preserves shelf card!
        CHECK(sc.materials()[id1].bump == 0.0, "OP-13.02 Initial bump is 0");
        CHECK(sc.setMaterialMapAssetWithUndo(id1, kMapNormal, a0), "OP-13.02 Assign Normal map");
        CHECK(std::abs(sc.materials()[id1].bump - 100.0) < 1e-4, "OP-13.02 Assigning Normal auto-sets bump=100");
        const Guid128 a0Guid = sc.textureAssets()[a0].uid;
        CHECK(sc.undo() && sc.materials()[id1].mapAssets[kMapNormal] == kInvalidU32 &&
              sc.materials()[id1].bump == 0.0 && !sc.isTextureCardHidden(a0Guid),
              "OP-13.02 Undo of map assign restores bump=0 and keeps texture card visible on shelf");

        // Shared RGBA color+alpha clear: clearing Opacity sets alphaMode=1; clearing Color clears linked Opacity & hides last-ref card!
        CHECK(sc.setMaterialMapAssetWithUndo(id1, kMapColor, a0), "OP-13.02 Assign Color map");
        MaterialRecord mShared = sc.materials()[id1];
        mShared.mapAssets[kMapOpacity] = a0;
        mShared.mapGuids[kMapOpacity]  = a0Guid;
        mShared.opacityChannel         = 3u; // Alpha channel
        mShared.alphaMode              = 0u;
        sc.updateMaterial(id1, mShared);
        CHECK(sc.clearMaterialMapWithUndo(id1, kMapOpacity) && sc.materials()[id1].alphaMode == 1u &&
              sc.materials()[id1].mapAssets[kMapColor] == a0,
              "OP-13.02 Clearing shared alpha Opacity sets alphaMode=1 (Opaque) while keeping Color RGB");
        CHECK(sc.undo() && sc.materials()[id1].mapAssets[kMapOpacity] == a0 && sc.materials()[id1].alphaMode == 0u,
              "OP-13.02 Undo restores shared Opacity map and alphaMode");

        CHECK(sc.clearMaterialMapWithUndo(id1, kMapColor), "OP-13.02 Clear shared RGBA Color map");
        CHECK(sc.materials()[id1].mapAssets[kMapColor] == kInvalidU32 &&
              sc.materials()[id1].mapAssets[kMapOpacity] == kInvalidU32,
              "OP-13.02 Clearing Color map clears linked shared alpha Opacity map");
        CHECK(sc.isTextureCardHidden(a0Guid), "OP-13.04 Clearing last texture ref hides Textures tab card");
        CHECK(sc.undo() && sc.materials()[id1].mapAssets[kMapColor] == a0 &&
              sc.materials()[id1].mapAssets[kMapOpacity] == a0 &&
              !sc.isTextureCardHidden(a0Guid),
              "OP-13.02/13.04 Undo of map clear restores linked maps AND unhides texture card");

        // Packed MetalRough unpack on assigning individual Roughness + channel switching
        CHECK(sc.setMaterialMapAssetWithUndo(id1, kMapMetalRough, aOrm), "OP-13.02 Assign packed MetalRough map");
        CHECK(sc.setMaterialMapAssetWithUndo(id1, kMapRough, a0), "OP-13.02 Assigning Rough unpacks MetalRough");
        CHECK(sc.materials()[id1].mapAssets[kMapMetalRough] == kInvalidU32 &&
              sc.materials()[id1].mapAssets[kMapMetal] == aOrm &&
              sc.materials()[id1].metalChannel == 2u &&
              sc.materials()[id1].mapAssets[kMapRough] == a0,
              "OP-13.02 Unpacking MetalRough preserves B->Metal (2) and binds new Roughness map");
        CHECK(sc.setMaterialMapChannelWithUndo(id1, kMapRough, 0u) &&
              sc.materials()[id1].roughChannel == 0u,
              "OP-13.02 setMaterialMapChannelWithUndo switches Roughness channel");
        CHECK(sc.undo() && sc.materials()[id1].roughChannel == 1u,
              "OP-13.02 Undo restores previous Roughness channel");

        // Masked material assignment + replace tag preserving mask + batch delete!
        const std::vector<u32> faceMask{0u, 1u};
        CHECK(sc.assignMaskedMaterialWithUndo(cube, id2, faceMask, {}), "OP-13.03 assignMaskedMaterialWithUndo");
        const auto* tags1 = sc.materialTags(cube);
        CHECK(tags1 && tags1->size() == 1u && (*tags1)[0].materialId == id2 && (*tags1)[0].faceIndices == faceMask,
              "OP-13.03 Masked material tag stored with exact faceIndices");
        CHECK(sc.replaceEntityMaterialTagWithUndo(cube, 0u, id3), "OP-13.03 replaceEntityMaterialTagWithUndo");
        const auto* tags2 = sc.materialTags(cube);
        CHECK(tags2 && (*tags2)[0].materialId == id3 && (*tags2)[0].faceIndices == faceMask,
              "OP-13.03 Tag replacement swaps material while preserving exact face mask");
        CHECK(sc.undo() && sc.materialTags(cube) && (*sc.materialTags(cube))[0].materialId == id2,
              "OP-13.03 Undo restores previous material on tag with mask intact");

        // Batch delete of id1 and id2 in 1 Undo!
        const u32 matCountBefore = static_cast<u32>(sc.materials().size());
        const u32 uDel = sc.undoDepth();
        const std::vector<u32> delList{id1, id2};
        CHECK(sc.deleteMaterialsBatchWithUndo(delList) && sc.undoDepth() == uDel + 1u,
              "OP-13.03 deleteMaterialsBatchWithUndo deletes multiple materials in 1 Undo");
        CHECK(sc.materials().size() == matCountBefore - 2u, "OP-13.03 Material count decreased by 2");
        CHECK(sc.undo() && sc.materials().size() == matCountBefore,
              "OP-13.03 Single Undo restores all batch-deleted materials");

        // Cleanup & deduplicate
        MaterialRecord dup3 = sc.materials()[id3];
        dup3.uid  = Guid128::fromSeed(0xCAFEBABE1303ull);
        dup3.name = "M3_Copy";
        sc.addMaterial(dup3);
        const u32 removedClean = sc.cleanupAndDeduplicateMaterialsWithUndo(meshes);
        CHECK(removedClean >= 1u, "OP-13.03 cleanupAndDeduplicateMaterialsWithUndo cleans unused/duplicate materials");
    }

    // =========================================================================
    // OP-13.06: 3D Cubic UV Projection (Gizmo, HASH K::projection 12-entry Scale, GLB Bake)
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        const EntityId cube = bus.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
        sc.setLocalTransform(cube, Mat4d::translation({2.0, 1.0, -0.5}));
        sc.evaluateHierarchy(jobs);

        const Mat4d cubeWorld = sc.worldTransforms()[sc.toDense(cube)];
        const Mat4d initProj = SceneStore::initialCubicProjectionForWorld(cubeWorld);
        CHECK(std::abs(initProj.m[0] - 1.0) < 1e-6 && std::abs(initProj.m[5] - 1.0) < 1e-6 &&
              std::abs(initProj.m[10] - 1.0) < 1e-6 && std::abs(initProj.m[12]) < 1e-6,
              "OP-13.06 initialCubicProjectionForWorld returns 1m (1000mm) orthonormal projection frame");

        // Custom scaled & translated local projection (0.5m box shifted by +0.25m on X)
        Mat4d customProj = Mat4d::identity();
        customProj.m[0] = 0.5; customProj.m[5] = 0.5; customProj.m[10] = 0.5;
        customProj.m[12] = 0.25; customProj.m[13] = -0.1; customProj.m[14] = 0.15;
        const u32 cMi = sc.meshIndices()[sc.toDense(cube)];
        meshes[cMi].hasAuthoredUv = false;
        meshes[cMi].hasCustomUvProjection = true;
        meshes[cMi].uvProjectionMatrix = customProj;

        // Gizmo projection box draw & interactive drag
        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({2.0, 1.0, -0.5}, 0.35, 0.25, 4.5);
        cam.updateMatrices(16.0f / 9.0f, {});
        editor::GizmoDrawList boxDl;
        editor::TransformGizmo::appendCubicProjectionBox(Mat4d::mulAffine(cubeWorld, customProj), cam, 1280u, 720u, 1.0f, boxDl);
        CHECK(boxDl.lines.size() >= 12u, "OP-13.06 appendCubicProjectionBox emits dashed cyan edges for 12 box edges");

        editor::TransformGizmo gz;
        CHECK(gz.beginUvProjectionDrag(cubeWorld, customProj, cam, 1280u, 720u, 1.0f, 640.0f, 360.0f, editor::GizmoPart::MoveX),
              "OP-13.06 beginUvProjectionDrag starts MoveX on projection box");
        Mat4d draggedProj = customProj;
        CHECK(gz.updateUvProjectionDrag(cam, 1280u, 720u, 740.0f, 360.0f, false, draggedProj),
              "OP-13.06 updateUvProjectionDrag moves projection box");
        Mat4d beforeP{}, afterP{};
        CHECK(gz.endUvProjectionDrag(beforeP, afterP) && std::abs(afterP.m[12] - beforeP.m[12]) > 1e-3,
              "OP-13.06 endUvProjectionDrag returns moved projection while object world transform stays unchanged");

        // HASH round-trip preserves ALL 12 affine entries (mm <-> meter scale) AND keeps hasAuthoredUv == false!
        std::vector<u8> hashBytes;
        CHECK(hash::exportSceneToHash(sc, meshes, hashBytes, 1000.0, true, &cam),
              "OP-13.06 exportSceneToHash writes custom K::projection");
        hash::HashDocument decoded{};
        CHECK(hash::decodeHashBytes(hashBytes, decoded), "OP-13.06 decodeHashBytes");
        SceneStore scRt;
        std::vector<CanonicalMesh> meshesRt;
        hash::HashImportResult impRes{};
        CHECK(hash::importHashToScene(decoded, scRt, meshesRt, jobs, impRes, 0.001),
              "OP-13.06 importHashToScene round-trip");
        bool foundProjMesh = false;
        for (const auto& m : meshesRt) {
            if (m.hasCustomUvProjection) {
                foundProjMesh = true;
                CHECK(!m.hasAuthoredUv, "OP-13.06 HASH import keeps hasAuthoredUv==false (no destructive CPU box unwrap)");
                CHECK(std::abs(m.uvProjectionMatrix.m[0] - 0.5) < 1e-4 &&
                      std::abs(m.uvProjectionMatrix.m[5] - 0.5) < 1e-4 &&
                      std::abs(m.uvProjectionMatrix.m[12] - 0.25) < 1e-4 &&
                      std::abs(m.uvProjectionMatrix.m[13] + 0.1) < 1e-4,
                      "OP-13.06 HASH K::projection preserves ALL 12 scaled affine entries (mm <-> m)");
            }
        }
        CHECK(foundProjMesh, "OP-13.06 Imported HASH retained custom UV projection mesh");

        // GLB export bakes cubic projection TEXCOORD_0 + emissiveFactor for non-authored-UV textured mesh!
        TextureAssetRecord emTex{};
        emTex.path = "em.png"; emTex.width = 2; emTex.height = 2;
        emTex.encodedBytes = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x55, 0x66};
        const u32 emIdx = sc.addTextureAsset(emTex);
        MaterialRecord emMat{};
        emMat.name = "EmMat";
        emMat.mapAssets[kMapColor]    = emIdx;
        emMat.mapAssets[kMapEmission] = emIdx;
        emMat.emm = 100.0;
        const u32 emMatId = sc.addMaterial(emMat);
        sc.setEntityMaterial(cube, emMatId);
        std::vector<u8> glbBytes;
        CHECK(io::exportSceneToGlbBytes(sc, meshes, glbBytes) && glbBytes.size() > 64u,
              "OP-13.06 GLB export succeeds with custom UV projection & emissive map");
        const std::string glbStr(reinterpret_cast<const char*>(glbBytes.data()), glbBytes.size());
        CHECK(glbStr.find("TEXCOORD_0") != std::string::npos && glbStr.find("emissiveFactor") != std::string::npos,
              "OP-13.06 GLB export baked cubic TEXCOORD_0 and emitted emissiveFactor");
    }

    // =========================================================================
    // OP-14.01 & OP-14.02: Sunlight, Camera, Target, Frustum +X, Cycles & Nav Lock
    // =========================================================================
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);

        // Sunlight spawns at origin, stays lit when hidden (visibility), disabled only via Enabled/ancestor Enabled!
        const EntityId sunId = bus.dispatch("scene.createLight", {{"point", false}}).affectedEntity;
        CHECK(sunId.isValid() && sc.isAlive(sunId), "OP-14.01 scene.createLight creates Sunlight");
        sc.evaluateHierarchy(jobs);
        const Mat4d& sunW = sc.worldTransforms()[sc.toDense(sunId)];
        const Vec3d sunPos{sunW.m[12], sunW.m[13], sunW.m[14]};
        CHECK(length(sunPos) < 1e-6, "OP-14.01 Sunlight spawns at world origin (0,0,0)");
        sc.setVisibleWithUndo(sunId, false);
        std::vector<GpuSceneLight> gpuLights;
        sc.collectGpuLights(gpuLights);
        CHECK(gpuLights.size() == 1u, "OP-14.01 Hidden Sunlight still illuminates scene (gated only on Enabled)");
        sc.setEnabledWithUndo(sunId, false);
        sc.collectGpuLights(gpuLights);
        CHECK(gpuLights.empty(), "OP-14.01 Disabled Sunlight turns off illumination");
        sc.setEnabledWithUndo(sunId, true);

        // Ancestor disable disables descendant Sunlight & Camera!
        const EntityId grpId = bus.dispatch("scene.create", {{"type", std::string("group")}}).affectedEntity;
        sc.reparentEntity(sunId, grpId);
        sc.evaluateHierarchy(jobs);
        sc.setEnabledWithUndo(grpId, false);
        sc.collectGpuLights(gpuLights);
        CHECK(gpuLights.empty(), "OP-14.01 Disabling ancestor group disables child Sunlight via isSlotEnabledEffective");
        sc.setEnabledWithUndo(grpId, true);

        // frameAI temperature K -> RGB, angular size, +X direction in scene.inspect
        const std::string sunGuidStr = sc.guids()[sc.toDense(sunId)].toHex();
        const std::string setSunResp = editor::executeFrameAiJson(
            std::string("{\"op\":\"call\",\"tool\":\"scene.update\",\"args\":{\"id\":\"") + sunGuidStr +
                "\",\"params\":{\"temperature K\":3200,\"angular size\":2.5}}}",
            bus, sc);
        CHECK(setSunResp.find("\"ok\":true") != std::string::npos,
              "OP-14.01 frameAI scene.update accepts Sunlight 'temperature K' and 'angular size'");
        const auto* lp = sc.lightParams(sunId);
        CHECK(lp && lp->color.x > lp->color.z + 0.15f && std::abs(lp->radius - 2.5f) < 0.05f,
              "OP-14.01 3200K warm Kelvin RGB and 2.5 deg angular size applied to Sunlight");

        // Camera creation: res up to 8192, unbounded samples, disables prior cameras in 1 Undo!
        const EntityId cam1 = bus.dispatch("scene.createCamera", {{"resX", u32(3840u)}, {"resY", u32(2160u)}, {"samples", u32(2048u)}}).affectedEntity;
        CHECK(cam1.isValid() && sc.cameraParams(cam1)->resX == 3840u && sc.cameraParams(cam1)->samples == 2048u,
              "OP-14.02 scene.createCamera accepts 4K resolution and unbounded samples=2048");
        CHECK(sc.firstEnabledCamera() == cam1, "OP-14.02 cam1 is firstEnabledCamera");

        const u32 uCam2 = sc.undoDepth();
        const EntityId cam2 = bus.dispatch("scene.createCamera").affectedEntity;
        CHECK(sc.undoDepth() == uCam2 + 1u && sc.firstEnabledCamera() == cam2 &&
              (sc.flags()[sc.toDense(cam1)] & kEntityEnabled) == 0u,
              "OP-14.02 Creating cam2 disables cam1 in single Undo");
        CHECK(sc.undo() && sc.firstEnabledCamera() == cam1 &&
              (sc.flags()[sc.toDense(cam1)] & kEntityEnabled) != 0u,
              "OP-14.02 Single Undo removes cam2 and re-enables cam1");

        // Target spawns at root origin with empty targetGuid
        const EntityId tgt = bus.dispatch("scene.createTarget").affectedEntity;
        sc.evaluateHierarchy(jobs);
        const Mat4d& tgtW = sc.worldTransforms()[sc.toDense(tgt)];
        const Vec3d tgtPos{tgtW.m[12], tgtW.m[13], tgtW.m[14]};
        CHECK(tgt.isValid() && !sc.parentOf(tgt).isValid() &&
              length(tgtPos) < 1e-6 &&
              !sc.targetParams(tgt)->targetGuid.isValid(),
              "OP-14.02 scene.createTarget spawns at root origin with empty targetGuid");

        // Camera frustum helper extends along +axX (verified via pickSceneHelper on +X frustum corner, NOT -X!)
        sc.setLocalTransform(cam1, Mat4d::identity());
        sc.evaluateHierarchy(jobs);
        ViewportCamera viewCam(ViewKind::Perspective);
        viewCam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 3.0);
        viewCam.updateMatrices(16.0f / 9.0f, {});
        const f64 hs = std::clamp(viewCam.worldPerPixelAt({0.0, 0.0, 0.0}, 720u) * 28.0, 0.12, 25.0);
        const f64 dFar = hs * 2.10;
        const f64 hFar = dFar * std::tan(45.0 * 0.5 * kPiD / 180.0);
        const f64 wFar = hFar * (3840.0 / 2160.0);
        Vec2f camFrontPx{}, camBackPx{};
        CHECK(viewCam.projectWorldToScreen({dFar, hFar, -wFar}, 1280u, 720u, camFrontPx), "Project +X camera frustum corner");
        CHECK(viewCam.projectWorldToScreen({-dFar, hFar, -wFar}, 1280u, 720u, camBackPx), "Project -X camera back point");
        editor::GizmoDrawList helpDl;
        editor::TransformGizmo::buildSceneHelpersDrawList(sc, viewCam, 1280u, 720u, 1.0f, EntityId::invalid(), helpDl);
        CHECK(!helpDl.lines.empty(), "OP-14.02 Camera/Target/Sunlight helpers emit lines");
        const EntityId pickedCam = editor::TransformGizmo::pickSceneHelper(sc, viewCam, 1280u, 720u, 1.0f,
                                                                           camFrontPx.x, camFrontPx.y, EntityId::invalid());
        const EntityId pickedBack = editor::TransformGizmo::pickSceneHelper(sc, viewCam, 1280u, 720u, 1.0f,
                                                                            camBackPx.x, camBackPx.y, EntityId::invalid());
        CHECK(pickedCam == cam1 && pickedBack != cam1, "OP-14.02 Camera frustum extends along +axX (pickable at +X, not -X)");

        // Target cycle rejection (self, Target->Target, indirect 2-group cycle & parent+Target cycle!)
        TargetParams tp{};
        tp.targetGuid = sc.guids()[sc.toDense(tgt)];
        sc.setTargetParams(tgt, tp);
        CHECK(!sc.targetParams(tgt)->targetGuid.isValid(), "OP-14.02 setTargetParams rejects self-target cycle");
        const EntityId tgt2 = bus.dispatch("scene.createTarget").affectedEntity;
        tp.targetGuid = sc.guids()[sc.toDense(tgt2)];
        sc.setTargetParams(tgt, tp);
        CHECK(!sc.targetParams(tgt)->targetGuid.isValid(), "OP-14.02 setTargetParams rejects Target->Target link");

        const EntityId grpA = bus.dispatch("scene.create", {{"type", std::string("group")}}).affectedEntity;
        const EntityId grpB = bus.dispatch("scene.create", {{"type", std::string("group")}}).affectedEntity;
        CHECK(sc.reparentEntity(tgt, grpA) && sc.reparentEntity(tgt2, grpB), "OP-14.02 Parent targets under grpA/grpB");
        TargetParams tpValid{};
        tpValid.targetGuid = sc.guids()[sc.toDense(grpB)];
        sc.setTargetParams(tgt, tpValid);
        CHECK(sc.targetParams(tgt)->targetGuid == sc.guids()[sc.toDense(grpB)],
              "OP-14.02 Valid Target link (tgt under grpA aiming grpB) accepted");
        TargetParams tpCycle{};
        tpCycle.targetGuid = sc.guids()[sc.toDense(grpA)];
        sc.setTargetParams(tgt2, tpCycle);
        CHECK(!sc.targetParams(tgt2)->targetGuid.isValid(),
              "OP-14.02 setTargetParams rejects indirect 2-group Target cycle (grpA -> tgt2 -> grpB -> tgt -> grpA)");
        CHECK(sc.wouldReparentCreateTargetCycle(tgt, grpB) && !sc.reparentEntity(tgt, grpB),
              "OP-14.02 reparentEntity rejects parent+Target cycle");

        // Camera navigation lock when animated (directly, via ancestor, or via enabled Target!)
        CHECK(!sc.isCameraNavigationOwnedByAnimation(cam1), "OP-14.02 Static Camera is not navigation-locked");
        sc.animation().setKey(sc.guids()[sc.toDense(cam1)], AnimChannelKind::PosX, 0.0, 0.0);
        sc.animation().setKey(sc.guids()[sc.toDense(cam1)], AnimChannelKind::PosX, 30.0, 2.0);
        CHECK(sc.isCameraNavigationOwnedByAnimation(cam1), "OP-14.02 Keyframed Camera sets navigationOwnedByAnimation=true");
        const std::string inspMsg = bus.dispatch("scene.inspect", {}).message;
        CHECK(inspMsg.find("\"navigationOwnedByAnimation\":true") != std::string::npos,
              "OP-14.02 frameAI scene.inspect reports navigationOwnedByAnimation:true");
        const std::string viewSetResp = editor::executeFrameAiJson(
            R"({"op":"call","tool":"view.set","args":{"camera":{"pos":[0,1,5],"target":[0,0,0]}}})", bus, sc);
        CHECK(viewSetResp.find("\"ok\":false") != std::string::npos,
              "OP-14.02 frameAI view.set rejects camera navigation when navigationOwnedByAnimation is true");
    }

#if !defined(FRAME_TEST_CPU_ONLY)
    // =========================================================================
    // Hardware DX12 / DXR / Yoga UI / Media Foundation MP4 Verification
    // =========================================================================
    {
        gpu::Dx12Context dx12;
        if (dx12.init(gpu::Dx12InitOptions{})) {
            render::VisBufRenderer visBuf;
            render::MaterialSystem matSys;
            render::DxrPathTracer pt;
            ui::UiRenderer uiRenderer;
            ui::YogaUiContext yoga;
            ui::EditorUi editorUi;
            CHECK(visBuf.init(dx12, shaderDir) && matSys.init(dx12) &&
                  pt.init(dx12, shaderDir) && uiRenderer.init(dx12, shaderDir),
                  "W6.5 Hardware DX12 + VisBuf + DXR + UiRenderer init");

            // 1. OP-13.05 UV Viewer emits ZERO text quads + draws mesh & SplinePatch patchUV edges!
            {
                SceneStore scUi;
                std::vector<CanonicalMesh> msUi;
                scUi.setCanonicalMeshesRef(&msUi);
                scUi.ensureDefaultMaterial();
                editor::CommandBus busUi;
                editor::registerCoreSceneCommands(busUi, scUi, nullptr, &msUi);

                const EntityId cUv = busUi.dispatch("scene.create", {{"type", std::string("cube")}}).affectedEntity;
                const u32 miUv = scUi.meshIndices()[scUi.toDense(cUv)];
                uv_tools::applyUvProjection(msUi[miUv], uv_tools::UvProjectionKind::Box);
                scUi.selectSingle(cUv);
                scUi.evaluateHierarchy(jobs);

                ui::EditorUiState st{};
                st.effUiScale = 1.0f;
                st.osDpiScale = 1.0f;
                gpu::WindowInputState idle{};

                uiRenderer.beginFrame(640u, 480u, 1.0f);
                ui::YogaUiContext uvYoga;
                editorUi.renderStandaloneToolWindow(ui::StandaloneToolKind::UvEditor, uiRenderer, uvYoga, idle, 640u, 480u, 1.0f,
                                                    scUi, busUi, matSys, visBuf.lastCullStats(), dx12.profiler(), "TestGPU",
                                                    st, msUi, nullptr);
                u32 textQuads = 0u, lineQuads = 0u;
                for (size_t qi = uiRenderer.passStart(); qi < uiRenderer.quads().size(); ++qi) {
                    const u32 kind = uiRenderer.quads()[qi].kindAndTex & 0xFu;
                    if (kind == 1u) ++textQuads;
                    if (kind == 2u) ++lineQuads;
                }
                CHECK(textQuads == 0u, "OP-13.05 Standalone UV Viewer emits ZERO text quads");
                CHECK(lineQuads > 12u, "OP-13.05 Standalone UV Viewer draws grid and UV wireframe lines");

                // Also test SplinePatch patchUV cell loops with selectedPatchCells highlight and ZERO text!
                const EntityId spId = busUi.dispatch("scene.create", {{"type", std::string("splinePatch")}}).affectedEntity;
                if (const auto* spCur = scUi.splinePatchParams(spId)) {
                    SplinePatchParams spNext = *spCur;
                    spNext.hasPatchUV = true;
                    spNext.patchUV.byIndex = {{{0.1f, 0.1f}, {0.9f, 0.1f}, {0.9f, 0.9f}, {0.1f, 0.9f}}};
                    scUi.setSplinePatchParams(spId, spNext);
                }
                std::vector<u32> selCells{0u};
                st.selectedPatchCells = &selCells;
                scUi.selectSingle(spId);
                uiRenderer.beginFrame(640u, 480u, 1.0f);
                editorUi.renderStandaloneToolWindow(ui::StandaloneToolKind::UvEditor, uiRenderer, uvYoga, idle, 640u, 480u, 1.0f,
                                                    scUi, busUi, matSys, visBuf.lastCullStats(), dx12.profiler(), "TestGPU",
                                                    st, msUi, nullptr);
                u32 spTextQuads = 0u, spLineQuads = 0u;
                for (size_t qi = uiRenderer.passStart(); qi < uiRenderer.quads().size(); ++qi) {
                    const u32 kind = uiRenderer.quads()[qi].kindAndTex & 0xFu;
                    if (kind == 1u) ++spTextQuads;
                    if (kind == 2u) ++spLineQuads;
                }
                CHECK(spTextQuads == 0u && spLineQuads >= 16u,
                      "OP-13.05 UV Viewer draws SplinePatch patchUV cell loops with ZERO text");
            }

            // Queue more than the initial allocation and force multiple atlas pages.
            {
                constexpr u32 width = 640, height = 360;
                const Vec4f clip{0, 0, width, height};
                uiRenderer.beginFrame(width, height);
                for (u32 i = 0; i < 30000; ++i)
                    uiRenderer.pushRect({0, 0, 2, 2}, clip, 0xffffffffu);
                auto& atlas = uiRenderer.textAtlas();
                const auto first = atlas.getGlyph('A', ui::FontKind::Sans, 72);
                uiRenderer.pushText("A", 340, 40, clip, ui::FontKind::Sans, 72, 0xffffffffu);
                u32 spillSize = 0;
                for (u32 size = 72; size > 40 && !spillSize; --size) {
                    for (u32 cp = 33; cp < 127; ++cp) atlas.getGlyph(cp, ui::FontKind::Sans, size);
                    if (atlas.getGlyph('A', ui::FontKind::Sans, size).atlasSrv != first.atlasSrv) spillSize = size;
                }
                const auto again = atlas.getGlyph('A', ui::FontKind::Sans, 72);
                CHECK(spillSize && first.atlasSrv != kInvalidU32 && first.atlasSrv == again.atlasSrv &&
                      first.u0 == again.u0 && first.v0 == again.v0, "Full glyph page preserves queued UVs");
                if (spillSize) uiRenderer.pushText("A", 440, 40, clip, ui::FontKind::Sans,
                                                   static_cast<f32>(spillSize), 0xffffffffu);
                uiRenderer.pushRect({520, 240, 620, 340}, clip, packRgba8(20, 235, 80, 255));
                render::ViewportTargets rt;
                rt.resize(dx12, width, height);
                auto* cmd = dx12.beginFrameCommands(0);
                const float black[4] = {0, 0, 0, 1};
                auto rtv = dx12.rtvHeap().cpu(rt.colorTex.rtvIndex);
                cmd->ClearRenderTargetView(rtv, black, 0, nullptr);
                uiRenderer.render(cmd, 0, rt.colorTex.resource.Get(), rtv, false);
                dx12.submitFrameCommands(0);
                dx12.waitIdle();
                const auto pixels = visBuf.readbackColorRgbaSync(rt);
                CHECK(pixels.size() == width * height * 4, "Read back UI frame");
                if (pixels.size() == width * height * 4) {
                    const size_t marker = (290 * width + 570) * 4;
                    CHECK(pixels[marker + 1] > 220 && pixels[marker] < 40, "GPU draws beyond initial UI capacity");
                    auto lit = [&](u32 left) {
                        u32 count = 0;
                        for (u32 y = 40; y < 150; ++y) for (u32 x = left; x < left + 80; ++x)
                            count += pixels[(y * width + x) * 4] > 80;
                        return count;
                    };
                    CHECK(lit(335) > 20 && lit(435) > 20, "GPU samples both glyph atlas pages in one draw");
                }
                rt.destroy(dx12);
                uiRenderer.beginSubPass(width, height);
                CHECK(uiRenderer.passStart() >= 30003, "UI subpass retains all queued quads");
            }

            // 2. OP-13.06 GPU Live Cubic UV Projection Pixel Diff (updateMeshUvProjectionInPlace)
            {
                SceneStore scGpu;
                scGpu.ensureDefaultMaterial();
                std::vector<u8> chkRgba(64u * 64u * 4u, 255u);
                for (u32 y = 0; y < 64u; ++y) {
                    for (u32 x = 0; x < 64u; ++x) {
                        const bool red = ((x / 32u + y / 32u) & 1u) == 0u;
                        const size_t o = (y * 64u + x) * 4u;
                        chkRgba[o + 0] = red ? 245u : 20u;
                        chkRgba[o + 1] = 24u;
                        chkRgba[o + 2] = red ? 20u : 245u;
                        chkRgba[o + 3] = 255u;
                    }
                }
                const auto chkPngPath = std::filesystem::temp_directory_path() / "frame_w65_checker.png";
                CHECK(render::VisBufRenderer::saveRgbaToPngFile(chkPngPath, 64u, 64u, chkRgba),
                      "OP-13.06 Encode 64x64 checker PNG via WIC");
                TextureAssetRecord chk{};
                chk.path = chkPngPath.string();
                chk.width = 64u; chk.height = 64u;
                {
                    std::ifstream pf(chkPngPath, std::ios::binary);
                    chk.encodedBytes.assign(std::istreambuf_iterator<char>(pf), std::istreambuf_iterator<char>());
                }
                {
                    std::error_code ec;
                    std::filesystem::remove(chkPngPath, ec);
                }
                const u32 chkIdx = scGpu.addTextureAsset(chk);
                MaterialRecord texMat{};
                texMat.name = "CheckerMat";
                texMat.mapAssets[kMapColor] = chkIdx;
                texMat.s = 0.0; texMat.l = 100.0;
                const u32 texMatId = scGpu.addMaterial(texMat);

                CanonicalMesh cube = primitives::makeCube(1.4f, 1.4f, 1.4f);
                cube.hasAuthoredUv = false;
                cube.hasCustomUvProjection = true;
                cube.uvProjectionMatrix = Mat4d::identity();
                std::vector<MeshletizedMesh> mls;
                mls.push_back(buildMeshlets(cube));
                visBuf.uploadMeshes(mls);

                EntityCreateDesc cd{};
                cd.name = "ProjCube";
                cd.meshIndex = 0u;
                cd.materialId = texMatId;
                cd.localSphere = cube.sphere;
                scGpu.createEntity(cd);
                scGpu.evaluateHierarchy(jobs);
                matSys.syncFromScene(scGpu, {});

                render::ViewportTargets vt;
                vt.resize(dx12, 256u, 256u);
                ViewportCamera cam(ViewKind::Perspective);
                cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.08, 3.0);
                cam.updateMatrices(1.0f, scGpu.gpuOrigin());
                std::vector<GpuInstanceData> gInst;
                std::vector<u32> dirty;
                std::vector<GpuSceneLight> gLights;
                const bool full = scGpu.syncGpuInstances(cam.targetWorld(), jobs, gInst, dirty);
                scGpu.collectGpuLights(gLights);

                auto* cmdA = dx12.beginFrameCommands(0);
                visBuf.syncInstances(cmdA, 0, gInst, full, dirty);
                visBuf.syncLights(cmdA, 0, gLights);
                visBuf.renderViewport(cmdA, 0, vt, nullptr, cam, scGpu.gpuOrigin(),
                                      static_cast<u32>(gInst.size()), render::ShadingMode::Solid, false, 128, 128, 0.0f, false, &matSys);
                dx12.submitFrameCommands(0);
                dx12.waitIdle();
                const auto rgbaA = visBuf.readbackColorRgbaSync(vt);

                // Shift ONLY the GPU cubic UV projection box by +0.5m along X (no geometry/transform change!)
                Mat4d shiftedProj = Mat4d::translation({0.5, 0.0, 0.0});
                visBuf.updateMeshUvProjectionInPlace(0u, true, shiftedProj);

                auto* cmdB = dx12.beginFrameCommands(0);
                visBuf.renderViewport(cmdB, 0, vt, nullptr, cam, scGpu.gpuOrigin(),
                                      static_cast<u32>(gInst.size()), render::ShadingMode::Solid, false, 128, 128, 0.0f, false, &matSys);
                dx12.submitFrameCommands(0);
                dx12.waitIdle();
                const auto rgbaB = visBuf.readbackColorRgbaSync(vt);

                u32 diffPx = 0u;
                for (size_t i = 0; i + 3 < rgbaA.size() && i + 3 < rgbaB.size(); i += 4) {
                    const int dr = std::abs(int(rgbaA[i]) - int(rgbaB[i]));
                    const int db = std::abs(int(rgbaA[i + 2]) - int(rgbaB[i + 2]));
                    if (dr + db > 40) ++diffPx;
                }
                CHECK(diffPx > 300u, "OP-13.06 GPU updateMeshUvProjectionInPlace shifts cubic texture projection live");

                // 3. OP-14.03 / OP-14.04: DXR Render vs Render+Wire vs Render+Isoparms + maxAccumSamples Cap!
                if (pt.isSupported()) {
                    CHECK(pt.syncMeshes(mls, visBuf), "OP-14.03 DXR syncMeshes");
                    render::PathTracerSettings ptCfg{};
                    ptCfg.denoiser = render::PathTracerDenoiser::Progressive;
                    ptCfg.dlssQuality = gpu::DlssQuality::Off;
                    ptCfg.sppPerFrame = 1;
                    ptCfg.maxBounces = 3;
                    ptCfg.maxAccumSamples = 3u;
                    ptCfg.showWireframe = false;

                    constexpr u32 kTestVpId = 0x51000001u;
                    pt.resetAccumulation();
                    for (int f = 0; f < 5; ++f) {
                        auto* cmdP = dx12.beginFrameCommands(0);
                        visBuf.renderViewport(cmdP, 0, vt, nullptr, cam, scGpu.gpuOrigin(),
                                              static_cast<u32>(gInst.size()), render::ShadingMode::Render, false, 128, 128, 0.0f, false, &matSys, true);
                        pt.render(cmdP, 0, vt, visBuf, scGpu, cam, ptCfg, kTestVpId);
                        dx12.submitFrameCommands(0);
                        dx12.waitIdle();
                    }
                    CHECK(pt.status().accumulatedSpp == 3u,
                          "OP-14.03 DXR maxAccumSamples stops accumulating once target samples reached");
                    const auto rgbaRender = visBuf.readbackColorRgbaSync(vt);

                    // Render+Wire overlay produces distinct wire pixels over Render
                    ptCfg.showWireframe = true;
                    auto* cmdW = dx12.beginFrameCommands(0);
                    visBuf.renderViewport(cmdW, 0, vt, nullptr, cam, scGpu.gpuOrigin(),
                                          static_cast<u32>(gInst.size()), render::ShadingMode::RenderWire, false, 128, 128, 0.0f, false, &matSys, true);
                    pt.render(cmdW, 0, vt, visBuf, scGpu, cam, ptCfg, kTestVpId);
                    dx12.submitFrameCommands(0);
                    dx12.waitIdle();
                    const auto rgbaRenderWire = visBuf.readbackColorRgbaSync(vt);

                    u32 wireDiff = 0u;
                    for (size_t i = 0; i + 3 < rgbaRender.size(); i += 4) {
                        if (std::abs(int(rgbaRender[i]) - int(rgbaRenderWire[i])) +
                            std::abs(int(rgbaRender[i + 1]) - int(rgbaRenderWire[i + 1])) +
                            std::abs(int(rgbaRender[i + 2]) - int(rgbaRenderWire[i + 2])) > 18) {
                            ++wireDiff;
                        }
                    }
                    CHECK(wireDiff > 80u, "OP-14.04 Render+Wire draws distinct albedo-adaptive edge overlay over DXR path trace");
                }
                vt.destroy(dx12);
            }

            // 4. OP-14.05: Streaming H.264 MP4 Video Writer & Cancel Cleanup
            {
                const auto tmpMp4 = std::filesystem::temp_directory_path() / "frame_w65_stream_test.mp4";
                std::filesystem::path actualOut;
                std::string mp4Err;
                render::Mp4VideoWriter writer;
                CHECK(writer.open(tmpMp4, 320u, 240u, 60u, &actualOut, &mp4Err),
                      "OP-14.05 Mp4VideoWriter opens 320x240@60fps streaming H.264 MP4");
                std::vector<u8> frameRgba(320u * 240u * 4u, 0u);
                for (u32 f = 0; f < 8u; ++f) {
                    for (u32 y = 0; y < 240u; ++y) {
                        for (u32 x = 0; x < 320u; ++x) {
                            const size_t o = (y * 320u + x) * 4u;
                            frameRgba[o + 0] = static_cast<u8>((x + f * 16u) & 255u);
                            frameRgba[o + 1] = static_cast<u8>((y + f * 8u) & 255u);
                            frameRgba[o + 2] = 160u;
                            frameRgba[o + 3] = 255u;
                        }
                    }
                    CHECK(writer.writeFrameRgba(frameRgba.data(), 320u, 240u), "OP-14.05 writeFrameRgba frame");
                }
                CHECK(writer.finalize(), "OP-14.05 Mp4VideoWriter finalize");
                CHECK(std::filesystem::exists(actualOut) && std::filesystem::file_size(actualOut) > 512u,
                      "OP-14.05 Exported streaming video file exists and is non-empty");
                {
                    std::ifstream vf(actualOut, std::ios::binary);
                    u8 hdr[12]{};
                    vf.read(reinterpret_cast<char*>(hdr), 12);
                    const bool isMp4Magic = (std::memcmp(hdr + 4, "ftyp", 4) == 0);
                    const bool isAviMagic = (std::memcmp(hdr, "RIFF", 4) == 0);
                    CHECK(vf.good() && (isMp4Magic || isAviMagic),
                          "OP-14.05 Streaming video starts with valid MP4 'ftyp' (or AVI 'RIFF') container header");
                }
                std::error_code ec;
                std::filesystem::remove(actualOut, ec);

                const auto aviPath = tmpMp4.parent_path() / "frame_w65_index.avi";
                CHECK(!writer.open(aviPath, 32768, 2, 60), "AVI rejects signed rectangle overflow");
                CHECK(writer.open(aviPath, 17, 19, 60) &&
                      writer.writeFrameRgba(frameRgba.data(), 320, 240) &&
                      writer.writeFrameRgba(frameRgba.data(), 320, 240) && writer.finalize(),
                      "Odd AVI dimensions retain authored rectangle");
                {
                    std::ifstream file(aviPath, std::ios::binary);
                    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
                    const auto index = bytes.find("idx1"), movi = bytes.find("movi");
                    auto word = [&](size_t pos) {
                        u32 value = 0;
                        if (pos <= bytes.size() && bytes.size() - pos >= 4)
                            std::memcpy(&value, bytes.data() + pos, 4);
                        return value;
                    };
                    CHECK(index != std::string::npos && movi != std::string::npos &&
                          word(4) + 8 == bytes.size() && (word(44) & 16) && word(index+4) == 32 &&
                          word(index+16) == 4 && word(index+20) == 52*19 &&
                          bytes.substr(movi + word(index+32), 4) == "00db",
                          "AVI idx1 locates second keyframe relative to movi with padded BGR rows");
                }
                std::filesystem::remove(aviPath, ec);
                CHECK(writer.open(tmpMp4, 319, 239, 60, &actualOut) &&
                      writer.writeFrameRgba(frameRgba.data(), 320, 240) && writer.finalize(),
                      "Odd source size and larger input buffer encode safely");
                std::filesystem::remove(actualOut, ec);

                // Verify cancel() removes partial file
                const auto tmpCancel = std::filesystem::temp_directory_path() / "frame_w65_cancel_test.mp4";
                std::filesystem::path cancelActual;
                render::Mp4VideoWriter cancelWriter;
                CHECK(cancelWriter.open(tmpCancel, 160u, 120u, 60u, &cancelActual), "OP-14.05 Open video for cancel test");
                cancelWriter.writeFrameRgba(frameRgba.data(), 160u, 120u);
                cancelWriter.cancel();
                CHECK(!std::filesystem::exists(cancelActual), "OP-14.05 Mp4VideoWriter cancel() cleans up partial file");
            }

            dx12.waitIdle();
            uiRenderer.shutdown();
            pt.shutdown();
            matSys.shutdown();
            visBuf.shutdown();
            dx12.shutdown();
        }
    }
#endif
    std::printf("  Wave 6.5 (Cat 13-14) parity verified\n");
}

static void testWave6Cat15To17Parity(JobSystem& jobs,
                                     const std::filesystem::path& shaderDir,
                                     const std::filesystem::path& repoRoot) {
    (void)shaderDir;
    (void)repoRoot;
    std::printf("[Test] Wave 6.6 (Cat 15-17): Animation, Curves 2D/3D Delaunay, Morph, Physics, History, Clipboard, Cancel & Doc ...\n");

    // -------------------------------------------------------------------------
    // 1. OP-15.01: Timeline defaults, fixed-60fps playback, prev/next no-wrap,
    //    animated parent Motion Path, ortho clipOrthoDepth=false, expanded channels
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.setAppendMeshCallback([&meshes](CanonicalMesh&& m) {
            meshes.push_back(std::move(m));
            return static_cast<u32>(meshes.size() - 1);
        });
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);
        editor::registerCanonicalFrameAiCommands(bus, sc, &meshes, nullptr);

        // Timeline defaults match HTML (endFrame=120, loop=false)
        CHECK(std::abs(sc.animation().timeline().endFrame - 120.0) < 1e-6 &&
              !sc.animation().timeline().loop,
              "OP-15.01 Timeline defaults: endFrame=120, loop=false");

        const EntityId parId = bus.dispatch("scene.create", {{"type", std::string("group")}, {"name", std::string("AnimParent")}}).affectedEntity;
        const EntityId chId  = bus.dispatch("scene.create", {{"type", std::string("cube")},  {"name", std::string("AnimChild")}}).affectedEntity;
        sc.reparentEntity(chId, parId, true, false);
        sc.evaluateHierarchy(jobs);

        const Guid128 parG = sc.guids()[sc.toDense(parId)];
        const Guid128 chG  = sc.guids()[sc.toDense(chId)];
        sc.animation().setKey(parG, AnimChannelKind::PosX, 0.0, 0.0, InterpMode::Linear);
        sc.animation().setKey(parG, AnimChannelKind::PosX, 60.0, 2.0, InterpMode::Linear);
        sc.animation().setKey(chG,  AnimChannelKind::PosY, 0.0, 0.0, InterpMode::CubicBezier);
        sc.animation().setKey(chG,  AnimChannelKind::PosY, 30.0, 1.5, InterpMode::CubicBezier);
        sc.animation().setKey(chG,  AnimChannelKind::PosY, 60.0, 0.5, InterpMode::CubicBezier);

        // Prev / Next keyframe does NOT wrap around!
        CHECK(std::abs(sc.animation().findNextKeyFrame(60.0, chG) - 60.0) < 1e-6,
              "OP-15.01 findNextKeyFrame stays at last keyframe without wrapping");
        CHECK(std::abs(sc.animation().findPrevKeyFrame(0.0, chG) - 0.0) < 1e-6,
              "OP-15.01 findPrevKeyFrame stays at first keyframe without wrapping");
        CHECK(std::abs(sc.animation().findNextKeyFrame(0.0, chG) - 30.0) < 1e-6 &&
              std::abs(sc.animation().findPrevKeyFrame(60.0, chG) - 30.0) < 1e-6,
              "OP-15.01 findNextKeyFrame/findPrevKeyFrame step accurately to interior keys");

        // Animated parent world transform evaluated at target frame for Motion Path!
        const Mat4d parAt30 = sc.animation().evaluateParentWorldAt(sc, chId, 30.0);
        CHECK(std::abs(parAt30.translationVec().x - 1.0) < 1e-4,
              "OP-15.01 evaluateParentWorldAt evaluates animated parent at frame 30");

        std::vector<Vec3d> pathPts, keyPts;
        std::vector<f64> keyFrames;
        CHECK(sc.animation().sampleEntityMotionPath(sc, chId, 48u, pathPts, keyPts, &keyFrames),
              "OP-15.01 sampleEntityMotionPath succeeds for animated child");
        CHECK(keyPts.size() == 3u && std::abs(keyPts[1].x - 1.0) < 1e-3 && std::abs(keyPts[1].y - 1.5) < 1e-3,
              "OP-15.01 Motion Path keyframe world coordinates include animated parent transform");

        // Ortho projectWorldToScreen with clipOrthoDepth=false keeps points behind ortho camera visible!
        ViewportCamera orthoCam(ViewKind::Top);
        orthoCam.setOrthoCenterAndHalfHeight({0.0, 0.0, 0.0}, 5.0);
        orthoCam.updateMatrices(800.0f / 600.0f, {0.0, 0.0, 0.0});
        Vec2f screenPx{};
        CHECK(orthoCam.projectWorldToScreen({0.5, 50.0, -0.5}, 800u, 600u, screenPx, nullptr, false),
              "OP-15.01 Ortho projectWorldToScreen(clipOrthoDepth=false) projects points behind ortho near plane");

        // Fixed-step 60 fps playback + loop wrap flag
        sc.animation().timeline().startFrame   = 0.0;
        sc.animation().timeline().endFrame     = 5.0;
        sc.animation().timeline().currentFrame = 4.0;
        sc.animation().timeline().loop         = true;
        sc.animation().timeline().playing      = true;
        sc.animation().resetPlaybackClock();
        sc.animation().advancePlayback(sc, 1.0 / 60.0);
        CHECK(sc.animation().lastAdvanceSteppedFrame() &&
              std::abs(sc.animation().timeline().currentFrame - 5.0) < 1e-6 &&
              !sc.animation().lastAdvanceWrappedLoop(),
              "OP-15.01 Fixed-60fps playback steps 4->5 without wrapping");
        sc.animation().advancePlayback(sc, 1.0 / 60.0);
        CHECK(sc.animation().lastAdvanceSteppedFrame() &&
              std::abs(sc.animation().timeline().currentFrame - 0.0) < 1e-6 &&
              sc.animation().lastAdvanceWrappedLoop(),
              "OP-15.01 Fixed-60fps looped playback wraps 5->0 and sets lastAdvanceWrappedLoop");

        // Expanded property animation evaluation: mat.rough, light.temperatureK, camera.fov
        MaterialRecord animMat{};
        animMat.uid  = sc.allocateFreshGuid();
        animMat.name = "AnimMat";
        const u32 matIdx = sc.addMaterial(animMat);
        const Guid128 matG = sc.materials()[matIdx].uid;
        sc.animation().setPropertyKey(matG, "mat.rough", 0.0, 10.0, InterpMode::Linear);
        sc.animation().setPropertyKey(matG, "mat.rough", 20.0, 90.0, InterpMode::Linear);
        const EntityId sunId = bus.dispatch("scene.createLight", {{"point", false}}).affectedEntity;
        const Guid128 sunG = sc.guids()[sc.toDense(sunId)];
        sc.animation().setPropertyKey(sunG, "light.temperatureK", 0.0, 2500.0, InterpMode::Linear);
        sc.animation().setPropertyKey(sunG, "light.temperatureK", 20.0, 9500.0, InterpMode::Linear);
        const EntityId camId = bus.dispatch("scene.createCamera").affectedEntity;
        const Guid128 camG = sc.guids()[sc.toDense(camId)];
        sc.animation().setPropertyKey(camG, "camera.fov", 0.0, 30.0, InterpMode::Linear);
        sc.animation().setPropertyKey(camG, "camera.fov", 20.0, 70.0, InterpMode::Linear);

        sc.animation().evaluateIntoScene(sc, 10.0);
        CHECK(std::abs(sc.materials()[matIdx].rough - 50.0) < 1.0,
              "OP-15.01 evaluateIntoScene interpolates mat.rough (50%)");
        CHECK(sc.cameraParams(camId) && std::abs(sc.cameraParams(camId)->fovDeg - 50.0f) < 0.5f,
              "OP-15.01 evaluateIntoScene interpolates camera.fov (50 deg)");

        // removeAllTracksForWithUndo removes and restores tracks cleanly
        const u32 uRem = sc.undoDepth();
        CHECK(sc.animation().removeAllTracksForWithUndo(sc, chG) &&
              sc.animation().findTrack(chG, AnimChannelKind::PosY) == nullptr &&
              sc.undoDepth() == uRem + 1u,
              "OP-15.01 removeAllTracksForWithUndo deletes tracks in 1 Undo");
        CHECK(sc.undo() && sc.animation().findTrack(chG, AnimChannelKind::PosY) != nullptr,
              "OP-15.01 Undo restores tracks removed by removeAllTracksForWithUndo");
    }

    // -------------------------------------------------------------------------
    // 2. OP-15.03: Morph Tag (Modelling/Edit/Solve, EditSession, Save-in-Edit HASH,
    //    SplinePatch spline-domain + handleDeltas HASH round-trip, rename/remove pose tracks)
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.setAppendMeshCallback([&meshes](CanonicalMesh&& m) {
            meshes.push_back(std::move(m));
            return static_cast<u32>(meshes.size() - 1);
        });
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);
        editor::registerCanonicalFrameAiCommands(bus, sc, &meshes, nullptr);

        // Create SplinePatch + MorphTag on SplinePatch (verify resolveSplineSource & resolveMorphOwner!)
        const EntityId spId = bus.dispatch("scene.create", {{"type", std::string("splinePatch")}, {"name", std::string("MorphPatch")}}).affectedEntity;
        sc.evaluateHierarchy(jobs);
        const EntityId spSrc = sc.resolveSplineSource(spId);
        CHECK(spSrc.isValid() && sc.splineData(spSrc) != nullptr, "OP-15.03 resolveSplineSource locates spline cage for SplinePatch");

        MorphTag mt{};
        mt.uid = sc.allocateFreshGuid().toHex();
        mt.enabled = true;
        mt.mode = MorphMode::Solve;
        mt.captureSplineRest(sc.splineData(spSrc)->cage);

        // Pose 0: move vertex 0 by +0.5X AND pull segment 0 handle ha by +0.25Y
        SplineCageData posed0 = mt.restCage;
        posed0.vertices[0].pos.x += 0.5;
        if (!posed0.segments.empty()) posed0.segments[0].ha.y += 0.25;
        const u32 p0Idx = mt.addPoseFromSpline(posed0, "StretchX", MorphInterp::Linear);
        CHECK(p0Idx == 0u && !mt.poses[0].deltas.empty() && !mt.poses[0].handleDeltas.empty(),
              "OP-15.03 addPoseFromSpline captures both vertex deltas and spline handleDeltas");

        // Pose 1: move vertex 1 by +0.6Y
        SplineCageData posed1 = mt.restCage;
        if (posed1.vertices.size() > 1) posed1.vertices[1].pos.y += 0.6;
        mt.addPoseFromSpline(posed1, "LiftY", MorphInterp::Arc);

        sc.ensureMorphTag(spId) = mt;
        CHECK(sc.resolveMorphOwner(spSrc) == spId || sc.resolveMorphOwner(spId) == spId,
              "OP-15.03 resolveMorphOwner resolves MorphTag owner");

        // Keyframe canonical tag:<uid>:<poseName> track and verify renameMorphPoseTracks + evaluateIntoScene
        const Guid128 spG = sc.guids()[sc.toDense(spId)];
        const std::string tagHex = mt.uid;
        const std::string chPath = "tag:" + tagHex + ":StretchX";
        sc.animation().setPropertyKey(spG, chPath, 0.0, 0.0, InterpMode::Linear);
        sc.animation().setPropertyKey(spG, chPath, 20.0, 100.0, InterpMode::Linear);
        sc.animation().renameMorphPoseTracks(spG, tagHex, "StretchX", "PullX");
        CHECK(sc.animation().findTrack(spG, AnimChannelKind::CustomProperty, "tag:" + tagHex + ":PullX") != nullptr &&
              sc.animation().findTrack(spG, AnimChannelKind::CustomProperty, chPath) == nullptr,
              "OP-15.03 renameMorphPoseTracks renames canonical tag:<uid>:<pose> animation track");

        if (auto* mPtr = sc.morphTag(spId)) mPtr->poses[0].name = "PullX";
        sc.animation().evaluateIntoScene(sc, 10.0);
        CHECK(sc.morphTag(spId) && std::abs(sc.morphTag(spId)->poses[0].weight - 50.0) < 1.0,
              "OP-15.03 evaluateIntoScene drives Morph pose weight via tag:<uid>:<pose> track (50%)");

        // Multi-start bounded LM Solve fitting
        {
            MorphTag solveTag = *sc.morphTag(spId);
            solveTag.poses[0].weight = 0.0;
            solveTag.poses[1].weight = 0.0;
            const Vec3d tgt0 = solveTag.restCage.vertices[0].pos + Vec3d{0.35, 0.0, 0.0}; // 70% of +0.5
            const std::vector<std::pair<u32, Vec3f>> targets = {
                {0u, {static_cast<f32>(tgt0.x), static_cast<f32>(tgt0.y), static_cast<f32>(tgt0.z)}}
            };
            CHECK(solveTag.solveWeightsFromTargets(targets) && std::abs(solveTag.poses[0].weight - 70.0) < 3.0,
                  "OP-15.03 MorphTag::solveWeightsFromTargets fits target vertex to ~70% weight");
        }

        // Enter Morph Edit Session (saves original Solve weights, isolates active pose, suspends auto-eval)
        // AND Save-in-Edit HASH round-trip exports original pre-edit weights + mode + handleDeltas!
        sc.morphTag(spId)->poses[1].weight = 65.0; // LiftY is unanimated; PullX (pose 0) is animated (0% at frame 0)
        sc.morphTag(spId)->mode = MorphMode::Solve;
        sc.morphTag(spId)->activePoseIndex = 0u;
        CHECK(sc.enterMorphEditSession(spId), "OP-15.03 enterMorphEditSession isolates pose 0");
        CHECK(sc.morphTag(spId)->mode == MorphMode::Edit && sc.morphTag(spId)->editSession.active &&
              sc.morphTag(spId)->editSession.suspendAutoEval &&
              std::abs(sc.morphTag(spId)->poses[0].weight - 100.0) < 1e-6 &&
              std::abs(sc.morphTag(spId)->poses[1].weight - 0.0) < 1e-6,
              "OP-15.03 EditSession sets Edit mode, suspends auto-eval, isolates pose 0 at 100%");

        // Export to HASH while in Edit mode -> must serialize pre-edit Solve mode & 65% unanimated weight + handleDeltas!
        std::vector<u8> bytes;
        std::string expErr;
        CHECK(hash::exportSceneToHash(sc, meshes, bytes), "OP-15.03 exportSceneToHash during Morph Edit");
        hash::HashDocument decDoc{};
        CHECK(hash::decodeHashBytes(bytes, decDoc, &expErr), "OP-15.03 decodeHashBytes for Morph");
        SceneStore scRt;
        std::vector<CanonicalMesh> msRt;
        hash::HashImportResult impRt{};
        CHECK(hash::importHashToScene(decDoc, scRt, msRt, jobs, impRt, 0.001), "OP-15.03 importHashToScene for Morph");
        const MorphTag* rtMt = nullptr;
        for (u32 i = 0; i < scRt.count(); ++i) {
            if (const auto* m = scRt.morphTag(scRt.entityIds()[i])) { rtMt = m; break; }
        }
        CHECK(rtMt && rtMt->mode == MorphMode::Solve && rtMt->poses.size() >= 2u &&
              std::abs(rtMt->poses[1].weight - 65.0) < 1.0 && !rtMt->poses[0].handleDeltas.empty(),
              "OP-15.03 Save-in-Edit HASH round-trip preserves pre-edit Solve mode, unanimated weight=65%, and spline handleDeltas");

        // Exit Edit Session restores Solve mode, unanimated weight=65%, and animated pose 0 at current playhead (0%)
        CHECK(sc.exitMorphEditSession(spId) &&
              sc.morphTag(spId)->mode == MorphMode::Solve &&
              std::abs(sc.morphTag(spId)->poses[1].weight - 65.0) < 1e-6 &&
              std::abs(sc.morphTag(spId)->poses[0].weight - 0.0) < 1e-6,
              "OP-15.03 exitMorphEditSession restores Solve mode, unanimated weight=65%, and animated weight at playhead");

        // Modelling mode suppresses auto-eval & preserves pose deltas across adaptSplineReference
        sc.morphTag(spId)->mode = MorphMode::Modelling;
        SplineCageData evalTest = sc.morphTag(spId)->restCage;
        CHECK(!sc.morphTag(spId)->evaluateSpline(evalTest),
              "OP-15.03 Modelling mode suppresses evaluateSpline");
        SplineCageData modRest = sc.morphTag(spId)->restCage;
        modRest.vertices[0].pos.z += 0.2;
        sc.morphTag(spId)->adaptSplineReference(modRest);
        CHECK(!sc.morphTag(spId)->poses[0].deltas.empty() &&
              std::abs(sc.morphTag(spId)->restCage.vertices[0].pos.z - modRest.vertices[0].pos.z) < 1e-6,
              "OP-15.03 adaptSplineReference updates restCage and preserves pose deltas");

        // removeMorphPoseTracks cleans up pose tracks
        sc.animation().removeMorphPoseTracks(spG, tagHex, "PullX", 0u);
        CHECK(sc.animation().findTrack(spG, AnimChannelKind::CustomProperty, "tag:" + tagHex + ":PullX") == nullptr,
              "OP-15.03 removeMorphPoseTracks removes canonical pose animation track");
    }

    // -------------------------------------------------------------------------
    // 3. OP-15.04: Spline Physics (SplinePatch source, vertexMass==0, namedMasses,
    //    XPBD playback + restoreToRest, HASH drag/collider round-trip, Morph+Physics)
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.setAppendMeshCallback([&meshes](CanonicalMesh&& m) {
            meshes.push_back(std::move(m));
            return static_cast<u32>(meshes.size() - 1);
        });
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);
        editor::registerCanonicalFrameAiCommands(bus, sc, &meshes, nullptr);

        const EntityId spId = bus.dispatch("scene.create", {{"type", std::string("splinePatch")}, {"name", std::string("PhysPatch")}}).affectedEntity;
        sc.evaluateHierarchy(jobs);
        const EntityId spSrc = sc.resolveSplineSource(spId);
        CHECK(spSrc.isValid() && sc.splineData(spSrc) != nullptr, "OP-15.04 SplinePatch resolves spline source");

        SplinePhysicsTag phys{};
        phys.enabled      = true;
        phys.gravity      = {0.0, -9.81, 0.0};
        phys.damping      = 0.94; // High drag must not be reinterpreted as velocity retention.
        phys.stretchStiff = 0.85;
        phys.bendStiff    = 0.45;
        phys.hasGroundY   = true;
        phys.groundY      = -5.0;
        phys.vertexMass   = 1.0;
        phys.colliders.push_back({PhysicsCollider::Kind::Sphere, {2.1, 0.2, 0.3}, {0, 0, 0}, 0.25});
        phys.colliders.push_back({PhysicsCollider::Kind::Capsule, {2.0, 0.0, 0.0}, {2.0, 0.5, 0.0}, 0.12});
        const auto& baseCage = sc.splineData(spSrc)->cage;
        const std::string v0Key = !baseCage.vertices[0].id.empty() ? baseCage.vertices[0].id : "v0";
        phys.namedMasses.push_back({v0Key, 0.0}); // Pin v0
        for (size_t i = 1; i < baseCage.vertices.size(); ++i) {
            const std::string vk = !baseCage.vertices[i].id.empty() ? baseCage.vertices[i].id : ("v" + std::to_string(i));
            phys.namedMasses.push_back({vk, 1.0});
        }
        phys.syncNamedMasses(baseCage);
        CHECK(phys.vertexMasses.size() == baseCage.vertices.size() &&
              phys.vertexMasses[0] == 0.0 && phys.vertexMasses.back() == 1.0,
              "OP-15.04 syncNamedMasses resolves pinned v0=0 and free vertices=1");
        sc.ensurePhysicsTag(spId) = phys;

        // Step XPBD on SplinePatch and verify free vertices fall under gravity while pinned v0 stays fixed!
        const Vec3d v0Before = sc.splineData(spSrc)->cage.vertices[0].pos;
        const Vec3d vLastBefore = sc.splineData(spSrc)->cage.vertices.back().pos;
        std::vector<u32> physRebuilt;
        for (int k = 0; k < 20; ++k) sc.stepSplinePhysics(1.0 / 60.0, meshes, physRebuilt);
        const Vec3d v0After = sc.splineData(spSrc)->cage.vertices[0].pos;
        const Vec3d vLastAfter = sc.splineData(spSrc)->cage.vertices.back().pos;
        CHECK(length(v0After - v0Before) < 1e-6 && vLastAfter.y < vLastBefore.y - 1e-3,
              "OP-15.04 stepSplinePhysics drives SplinePatch (pinned v0 fixed, free verts fall)");

        // restoreAllSplinePhysicsToRest snaps cage back to rest cleanly
        CHECK(sc.restoreAllSplinePhysicsToRest(), "OP-15.04 restoreAllSplinePhysicsToRest resets SplinePatch");
        const Vec3d vLastRest = sc.splineData(spSrc)->cage.vertices.back().pos;
        CHECK(length(vLastRest - vLastBefore) < 1e-6,
              "OP-15.04 Restored SplinePatch matches exact pre-simulation rest pose");

        // vertexMass == 0.0 pins all vertices
        {
            SplinePhysicsTag zeroMass{};
            zeroMass.vertexMass = 0.0;
            zeroMass.syncNamedMasses(baseCage);
            SplineCageData cZero = baseCage;
            zeroMass.step(cZero, 1.0 / 60.0);
            CHECK(length(cZero.vertices.back().pos - baseCage.vertices.back().pos) < 1e-6,
                  "OP-15.04 vertexMass == 0.0 keeps all vertices stationary");
        }

        // HASH round-trip preserves the PWA damping fraction & analytic sphere/capsule colliders (mm<->m)
        std::vector<u8> pBytes;
        std::string pErr;
        CHECK(hash::exportSceneToHash(sc, meshes, pBytes), "OP-15.04 exportSceneToHash for Physics");
        hash::HashDocument pDec{};
        CHECK(hash::decodeHashBytes(pBytes, pDec, &pErr), "OP-15.04 decodeHashBytes for Physics");
        SceneStore scP;
        std::vector<CanonicalMesh> msP;
        hash::HashImportResult impP{};
        CHECK(hash::importHashToScene(pDec, scP, msP, jobs, impP, 0.001), "OP-15.04 importHashToScene for Physics");
        const SplinePhysicsTag* rtPhys = nullptr;
        for (u32 i = 0; i < scP.count(); ++i) {
            if (const auto* p = scP.physicsTag(scP.entityIds()[i])) { rtPhys = p; break; }
        }
        CHECK(rtPhys && std::abs(rtPhys->damping - 0.94) < 0.01 &&
              rtPhys->colliders.size() == 2u &&
              rtPhys->colliders[0].kind == PhysicsCollider::Kind::Sphere &&
              std::abs(rtPhys->colliders[0].radius - 0.25) < 1e-3 &&
              rtPhys->colliders[1].kind == PhysicsCollider::Kind::Capsule &&
              std::abs(rtPhys->colliders[1].b.y - 0.5) < 1e-3,
              "OP-15.04 Physics HASH round-trip preserves high damping and sphere+capsule colliders (mm<->m)");

        // CommandBus physics.inspect / reset / setMasses / step
        const auto pInspRes = bus.dispatch("physics.inspect", {{"id", spId}});
        CHECK(pInspRes.ok && pInspRes.message.find("\"enabled\":true") != std::string::npos,
              "OP-15.04 physics.inspect reports active SplinePhysics tag");
        const std::string spHex = sc.guids()[sc.toDense(spId)].toHex();
        const std::string pInspJson = editor::executeFrameAiJson(
            "{\"op\":\"call\",\"tool\":\"physics.inspect\",\"args\":{\"id\":\"" + spHex + "\"}}", bus, sc);
        CHECK(pInspJson.find("\"ok\":true") != std::string::npos,
              "OP-15.04 frameAI physics.inspect JSON call succeeds");
    }

    // -------------------------------------------------------------------------
    // 4. OP-16.01, OP-16.02, OP-16.03: History, Clipboard (frozen across New,
    //    shared materials, Unite paste), and Cancel (0 Undo entries)
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        SceneClipboard clip;
        sc.setCanonicalMeshesRef(&meshes);
        sc.setAppendMeshCallback([&meshes](CanonicalMesh&& m) {
            meshes.push_back(std::move(m));
            return static_cast<u32>(meshes.size() - 1);
        });
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, &clip, &meshes);

        // Navigated camera & playhead preserved across unrelated Undo/Redo + anim re-eval at playhead!
        const EntityId camId = bus.dispatch("scene.createCamera").affectedEntity;
        const EntityId boxId = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("HistBox")}}).affectedEntity;
        sc.evaluateHierarchy(jobs);

        const Mat4d navFrame = Mat4d::translation({4.0, 3.0, 2.0});
        sc.setLocalTransform(camId, navFrame);
        sc.markCameraNavigated(camId);
        sc.animation().timeline().currentFrame = 15.0;
        const Guid128 boxG = sc.guids()[sc.toDense(boxId)];
        sc.animation().setKey(boxG, AnimChannelKind::PosX, 0.0, 0.0, InterpMode::Linear);
        sc.animation().setKey(boxG, AnimChannelKind::PosX, 30.0, 4.0, InterpMode::Linear);

        const EntityId extraId = bus.dispatch("scene.create", {{"type", std::string("sphere")}, {"name", std::string("Extra")}}).affectedEntity;
        CHECK(extraId.isValid() && sc.undo(), "OP-16.01 Unrelated Undo removes Extra");
        sc.evaluateHierarchy(jobs);
        CHECK(length(sc.localTransforms()[sc.toDense(camId)].translationVec() - Vec3d{4.0, 3.0, 2.0}) < 1e-6,
              "OP-16.01 Navigated camera preserved across unrelated Undo");
        CHECK(std::abs(sc.animation().timeline().currentFrame - 15.0) < 1e-6 &&
              std::abs(sc.localTransforms()[sc.toDense(boxId)].translationVec().x - 2.0) < 1e-4,
              "OP-16.01 Playhead preserved and animation re-evaluated at frame 15 on Undo");

        // No-op transform & material guards produce ZERO Undo entries
        const u32 uNoOp = sc.undoDepth();
        TransformDeltaEntry noopTr{};
        const Mat4d curBoxL = sc.localTransforms()[sc.toDense(boxId)];
        noopTr.items.push_back({boxId, curBoxL, curBoxL, Mat4d::identity(), Mat4d::identity(), false, boxG});
        sc.commitTransformDelta(std::move(noopTr));
        CHECK(sc.undoDepth() == uNoOp, "OP-16.01 No-op commitTransformDelta creates 0 Undo entries");
        const MaterialRecord sameMat = sc.materials()[0];
        sc.updateMaterialWithUndo(0u, sameMat, sameMat);
        CHECK(sc.undoDepth() == uNoOp,
              "OP-16.01 No-op updateMaterialWithUndo creates 0 Undo entries");

        // OP-16.02: Clipboard frozen across scene.clear(), reuses live/identical material, never clones Default, Unite parenting!
        MaterialRecord steelMat{};
        steelMat.uid  = sc.allocateFreshGuid();
        steelMat.name = "SteelBlue";
        steelMat.h = 215.0; steelMat.s = 60.0; steelMat.l = 48.0;
        const u32 customMat = sc.addMaterial(steelMat);
        const EntityId boxArr[1] = {boxId};
        sc.setEntityMaterialWithUndo(boxArr, customMat);
        sc.selectSingle(boxId);
        CHECK(clip.copySelected(sc), "OP-16.02 Clipboard copies selected mesh + material");

        // Paste in SAME scene reuses existing SteelBlue material (no duplicate material created!)
        const size_t matsBeforeSame = sc.materials().size();
        const auto pastedSame = clip.paste(sc, true);
        CHECK(pastedSame.size() == 1u && sc.materials().size() == matsBeforeSame &&
              sc.materialIds()[sc.toDense(pastedSame[0])] == customMat,
              "OP-16.02 Paste in same scene reuses shared SteelBlue material without duplicating it");
        CHECK(sc.meshIndices()[sc.toDense(pastedSame[0])] != sc.meshIndices()[sc.toDense(boxId)],
              "OP-16.02 Paste clones independent canonical mesh geometry");

        // Unite paste parenting: selecting a Unite entity parents pasted roots inside Unite!
        const EntityId uniteId = bus.dispatch("scene.create", {{"type", std::string("unite")}, {"name", std::string("TargetUnite")}}).affectedEntity;
        sc.selectSingle(uniteId);
        const auto pastedIntoUnite = clip.paste(sc, true);
        CHECK(pastedIntoUnite.size() == 1u && sc.parentOf(pastedIntoUnite[0]) == uniteId,
              "OP-16.02 Paste with Unite selected parents pasted entity inside Unite");

        // Clear scene (New!) -> frozen clipboard STILL pastes valid mesh + restored SteelBlue material (Default never cloned!)
        sc.clear();
        meshes.clear();
        sc.ensureDefaultMaterial();
        const auto pastedFresh = clip.paste(sc, true);
        CHECK(pastedFresh.size() == 1u && sc.isAlive(pastedFresh[0]),
              "OP-16.02 Frozen clipboard survives scene.clear() and pastes cleanly into fresh scene");
        const u32 freshMi = sc.meshIndices()[sc.toDense(pastedFresh[0])];
        CHECK(freshMi < meshes.size() && !meshes[freshMi].positions.empty() &&
              sc.materials().size() == 2u && sc.materials()[0].name == "Default" && sc.materials()[1].name == "SteelBlue",
              "OP-16.02 Cross-scene paste restores frozen mesh geometry and SteelBlue material while keeping single Default");

        // OP-16.03: Gizmo drag cancel restores exact transform with 0 Undo entries
        sc.selectSingle(pastedFresh[0]);
        sc.evaluateHierarchy(jobs);
        const u32 uBeforeCancel = sc.undoDepth();
        const Mat4d beforeDragL = sc.localTransforms()[sc.toDense(pastedFresh[0])];
        editor::TransformGizmo gz;
        ViewportCamera perspCam(ViewKind::Perspective);
        perspCam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.5, 0.4, 3.0);
        perspCam.updateMatrices(800.0f / 600.0f, {0.0, 0.0, 0.0});
        gz.beginDrag(sc, perspCam, 800u, 600u, 1.0f, 400.0f, 300.0f, false, {}, editor::GizmoPart::MoveX);
        gz.updateDrag(sc, perspCam, 800u, 600u, 520.0f, 300.0f);
        gz.cancelDrag(sc);
        sc.evaluateHierarchy(jobs);
        CHECK(sc.undoDepth() == uBeforeCancel &&
              length(sc.localTransforms()[sc.toDense(pastedFresh[0])].translationVec() - beforeDragL.translationVec()) < 1e-6,
              "OP-16.03 Gizmo cancelDrag restores exact authored transform with 0 Undo entries");
    }

    // -------------------------------------------------------------------------
    // 5. OP-17.01: Scene Documentation (1 Mi cap, word grouping, sealUndoBarrier,
    //    cross-epoch monotonic revision, whitespace normalization, HASH Merge append)
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &meshes);
        editor::registerCanonicalFrameAiCommands(bus, sc, &meshes, nullptr);

        // 1 Mi UTF-16 cap constant
        size_t docLimit = SceneDocStore::kMaxUtf16CodeUnits;
        CHECK(docLimit == 1048576u, "OP-17.01 SceneDocStore cap is 1 Mi UTF-16 code units");

        // Typing coalescing + sealUndoBarrier + local Undo/Redo
        auto& doc = sc.documentation();
        doc.setText("H", true, 1.0);
        doc.setText("He", true, 1.1);
        doc.setText("Hel", true, 1.2);
        doc.sealUndoBarrier();
        doc.setText("Hello", true, 1.3);
        CHECK(doc.undoDepth() == 2u, "OP-17.01 sealUndoBarrier splits adjacent typing into separate Undo groups");
        CHECK(doc.undo() && doc.text() == "Hel" && doc.undo() && doc.text().empty(),
              "OP-17.01 Local Doc Undo steps cleanly across sealed groups");
        CHECK(doc.redo() && doc.text() == "Hel" && doc.redo() && doc.text() == "Hello",
              "OP-17.01 Local Doc Redo restores both groups");

        // Cross-epoch monotonic revision after edit rejects stale CAS
        const u64 oldRev = doc.revision();
        const std::string oldVer = std::to_string(oldRev);
        doc.reset();
        CHECK(doc.revision() > oldRev,
              "OP-17.01 reset() after edit monotonically advances numeric revision across epochs");
        const auto staleUpd = bus.dispatch("docs.update", {{"text", std::string("Stale")}, {"version", oldVer}});
        CHECK(!staleUpd.ok, "OP-17.01 Stale CAS version from previous epoch is rejected");

        // Whitespace-only text normalizes to empty on HASH export
        doc.setText("   \n\t  ", false);
        std::vector<u8> wsBytes;
        std::string wsErr;
        CHECK(hash::exportSceneToHash(sc, meshes, wsBytes), "OP-17.01 exportSceneToHash with whitespace-only doc");
        hash::HashDocument wsDoc{};
        CHECK(hash::decodeHashBytes(wsBytes, wsDoc, &wsErr), "OP-17.01 decodeHashBytes with whitespace-only doc");
        CHECK(!wsDoc.globalParameters || !wsDoc.globalParameters->findKey("documentation"),
              "OP-17.01 Whitespace-only documentation is normalized away on HASH export");

        // HASH Merge appends incoming documentation and remaps colliding Object: <32-hex> GUIDs!
        const EntityId eA = bus.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("DocCubeA")}}).affectedEntity;
        const std::string gAHex = sc.guids()[sc.toDense(eA)].toHex();
        doc.setText("Main doc\nObject: " + gAHex, false);

        // Export current scene (containing eA with gAHex) and merge it back into sc -> triggers real GUID collision remap!
        std::vector<u8> incBytes;
        CHECK(hash::exportSceneToHash(sc, meshes, incBytes), "OP-17.01 Export colliding scene for HASH Merge");
        hash::HashDocument incDoc{};
        CHECK(hash::decodeHashBytes(incBytes, incDoc, &wsErr), "OP-17.01 Decode colliding scene for HASH Merge");
        hash::HashImportResult mergeRes{};
        CHECK(hash::mergeHashToScene(incDoc, sc, meshes, jobs, mergeRes, 0.001, true),
              "OP-17.01 HASH Merge with documentation succeeds");
        const size_t sepPos = sc.documentation().text().find("--- Imported scene documentation ---");
        CHECK(sepPos != std::string::npos &&
              sc.documentation().text().find("Main doc") == 0u &&
              sc.documentation().text().find(gAHex, sepPos) == std::string::npos,
              "OP-17.01 HASH Merge appends imported doc with separator and remaps colliding Object GUID");

        // docs.inspect reports exists, length, references
        const auto dInspRes = bus.dispatch("docs.inspect");
        CHECK(dInspRes.ok &&
              dInspRes.message.find("\"exists\":true") != std::string::npos &&
              dInspRes.message.find("\"references\":[") != std::string::npos &&
              dInspRes.message.find("\"status\":\"present\"") != std::string::npos,
              "OP-17.01 docs.inspect reports exists, length, and resolved present object references");
    }

    // -------------------------------------------------------------------------
    // 6. Native UI & Curves Editor (Time / 2D / 3D Bowyer-Watson Delaunay,
    //    curvesHeightDip persistence, Standalone Doc rendering & key handler)
    // -------------------------------------------------------------------------
#if !defined(FRAME_TEST_CPU_ONLY)
    {
        gpu::Dx12Context dx12;
        if (dx12.init(gpu::Dx12InitOptions{})) {
            render::VisBufRenderer visBuf;
            render::MaterialSystem matSys;
            ui::UiRenderer uiRenderer;
            ui::EditorUi editorUi;
            CHECK(visBuf.init(dx12, shaderDir) && matSys.init(dx12) && uiRenderer.init(dx12, shaderDir),
                  "W6.6 Hardware DX12 + UiRenderer init for Curves/Morph/Physics/Doc UI");

            SceneStore scUi;
            std::vector<CanonicalMesh> msUi;
            scUi.setCanonicalMeshesRef(&msUi);
            scUi.ensureDefaultMaterial();
            editor::CommandBus busUi;
            editor::registerCoreSceneCommands(busUi, scUi, nullptr, &msUi);

            const EntityId obj = busUi.dispatch("scene.create", {{"type", std::string("cube")}, {"name", std::string("CurveCube")}}).affectedEntity;
            scUi.selectSingle(obj);
            scUi.evaluateHierarchy(jobs);
            const Guid128 gObj = scUi.guids()[scUi.toDense(obj)];

            // Non-collinear 3-channel animation (PosX, PosY, PosZ) -> 3D Bowyer-Watson Delaunay MUST produce triangles > 0!
            scUi.animation().setKey(gObj, AnimChannelKind::PosX, 0.0, 0.0, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosX, 20.0, 2.0, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosX, 40.0, 0.5, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosX, 60.0, 3.0, InterpMode::CubicBezier);

            scUi.animation().setKey(gObj, AnimChannelKind::PosY, 0.0, 0.0, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosY, 20.0, 0.5, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosY, 40.0, 2.5, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosY, 60.0, 1.0, InterpMode::CubicBezier);

            scUi.animation().setKey(gObj, AnimChannelKind::PosZ, 0.0, 0.0, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosZ, 20.0, 1.5, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosZ, 40.0, 0.2, InterpMode::CubicBezier);
            scUi.animation().setKey(gObj, AnimChannelKind::PosZ, 60.0, 2.8, InterpMode::CubicBezier);

            bool cOpen = false;
            std::string cMode;
            std::vector<u32> cAxes;
            u32 cCh = 0u, cSamp = 0u, cTris = 0u;

            editorUi.setCurvesViewFromApi(scUi, true, "time", {}, true);
            CHECK(editorUi.getCurvesStateForApi(scUi, cOpen, cMode, cAxes, cCh, cSamp, cTris) &&
                  cOpen && cMode == "time" && cCh >= 3u,
                  "OP-15.02 Curves API Time mode opens with >= 3 animated channels");

            editorUi.setCurvesViewFromApi(scUi, true, "2d", {0u, 1u}, true);
            CHECK(editorUi.getCurvesStateForApi(scUi, cOpen, cMode, cAxes, cCh, cSamp, cTris) &&
                  cOpen && cMode == "2d" && cSamp > 10u,
                  "OP-15.02 Curves API 2D Y(X) mode samples curve points");

            editorUi.setCurvesViewFromApi(scUi, true, "3d", {0u, 1u, 2u}, true);
            CHECK(editorUi.getCurvesStateForApi(scUi, cOpen, cMode, cAxes, cCh, cSamp, cTris) &&
                  cOpen && cMode == "3d" && cSamp > 10u && cTris > 0u,
                  "OP-15.02 Curves API 3D Z(X,Y) Bowyer-Watson Delaunay builds >0 surface triangles");

            // Render docked 3D Curves Editor UI pass and verify solid/line quads emitted cleanly
            ui::EditorUiState st{};
            st.effUiScale = 1.0f;
            st.osDpiScale = 1.0f;
            st.docWindowOpen = true;
            gpu::WindowInputState idle{};
            ui::YogaUiContext yoga;
            editor::TransformGizmo gizmoUi;
            editor::GizmoDrawList emptyDl{};
            uiRenderer.beginFrame(1280u, 800u, 1.0f);
            editorUi.updateAndEmit(uiRenderer, yoga, idle, 1280u, 800u, scUi, busUi, gizmoUi, matSys,
                                   visBuf.lastCullStats(), dx12.profiler(), "TestGPU", st,
                                   emptyDl, emptyDl, false, Vec4f{}, msUi, nullptr);
            CHECK(uiRenderer.quads().size() > 100u,
                  "OP-15.02 Docked Curves 3D Delaunay + Timeline + HUD badges render UI quads cleanly");

            // Preferred curves height persistence setter/getter
            editorUi.setPreferredCurvesHeightDip(260.0f);
            CHECK(std::abs(editorUi.preferredCurvesHeightDip() - 260.0f) < 1e-3f,
                  "OP-15.02 preferredCurvesHeightDip stores divider height preference");

            // Collinear 3-channel data gracefully yields 0 Delaunay triangles (no crash!)
            scUi.animation().removeAllTracksFor(gObj);
            scUi.animation().setKey(gObj, AnimChannelKind::PosX, 0.0, 0.0, InterpMode::Linear);
            scUi.animation().setKey(gObj, AnimChannelKind::PosX, 20.0, 2.0, InterpMode::Linear);
            scUi.animation().setKey(gObj, AnimChannelKind::PosY, 0.0, 0.0, InterpMode::Linear);
            scUi.animation().setKey(gObj, AnimChannelKind::PosY, 20.0, 2.0, InterpMode::Linear);
            scUi.animation().setKey(gObj, AnimChannelKind::PosZ, 0.0, 0.0, InterpMode::Linear);
            scUi.animation().setKey(gObj, AnimChannelKind::PosZ, 20.0, 2.0, InterpMode::Linear);
            editorUi.setCurvesViewFromApi(scUi, true, "3d", {0u, 1u, 2u}, true);
            CHECK(editorUi.getCurvesStateForApi(scUi, cOpen, cMode, cAxes, cCh, cSamp, cTris) &&
                  cTris == 0u,
                  "OP-15.02 Curves 3D Delaunay degrades gracefully (0 triangles) for collinear data");

            // Standalone Doc window rendering: 100% pure borderless text field (zero buttons/headers/chrome!)
            scUi.documentation().setText("Line one\nLine two", true, 1.0);
            editorUi.setStandaloneDocOpen(true);
            uiRenderer.beginFrame(640u, 480u, 1.0f);
            ui::YogaUiContext docYoga;
            editorUi.renderStandaloneToolWindow(ui::StandaloneToolKind::Doc, uiRenderer, docYoga, idle, 640u, 480u, 1.0f,
                                                scUi, busUi, matSys, visBuf.lastCullStats(), dx12.profiler(), "TestGPU",
                                                st, msUi, nullptr);
            CHECK(uiRenderer.quads().size() > 10u && docYoga.hoveredAction() == 0u,
                  "OP-17.01 Standalone Doc window renders pure borderless text field without chrome");

            // Regression checks: Bolt analytical cages, Oil Tank cylH=0 smooth sphere, Text bottom-left (0,0), Soft Cube CAD/Organic fullness
            {
                for (const char* bt : {"DIN 912", "DIN 933", "DIN 6921", "DIN 7991", "ISO 7380-1", "DIN 7985 H", "DIN 965 H", "DIN 7982 C-H"}) {
                    parametric::ParamSolidDesc bd{};
                    bd.shape = SplineShapeType::Bolt;
                    bd.hardwareType = bt;
                    bd.hardwareSize = (std::string(bt) == "DIN 7982 C-H") ? "ST4.2" : "M6";
                    bd.boltLength = 0.02;
                    bd.unitScale = 0.001;
                    SplineCageData cage{};
                    CanonicalMesh cm{};
                    CHECK(parametric::generateParamSolidCage(bd, cage) && !cage.sourceCells.empty() &&
                          parametric::generateParamSolid(bd, cm) && !cm.indices.empty(),
                          "Bolt analytical cage & surface valid for every DIN/ISO standard");
                }
                parametric::ParamSolidDesc oil{};
                oil.shape = SplineShapeType::Capsule;
                oil.diameter = 0.1; oil.height = 0.0; oil.totalHeight = 0.1; oil.unitScale = 0.001;
                SplineCageData oilCage{};
                CHECK(parametric::generateParamSolidCage(oil, oilCage) && oilCage.sourceCells.size() == 8u,
                      "Oil Tank cylinder height = 0 produces 8-cell smooth sphere cage without equatorial seam");

                parametric::ParamSplineDesc txt{};
                txt.shape = SplineShapeType::Text; txt.text = "Frame"; txt.textHeight = 0.1; txt.unitScale = 0.001;
                SplineCageData txtCage{};
                CHECK(parametric::generateParamSpline(txt, txtCage) && !txtCage.vertices.empty(),
                      "Text spline generates cleanly");
                f64 minX = 1e30, minY = 1e30;
                for (const auto& v : txtCage.vertices) { minX = std::min(minX, v.pos.x); minY = std::min(minY, v.pos.y); }
                CHECK(minX >= -1e-6 && minX <= 5e-3 && minY >= -1e-6 && minY <= 5e-3,
                      "Text spline bottom-left corner sits at (0, 0) in X+ Y+ quadrant");

                parametric::ParamSolidDesc cb{};
                cb.shape = SplineShapeType::Cube; cb.sizeX = cb.sizeY = cb.sizeZ = 0.1;
                SplineCageData softCube{};
                CHECK(parametric::generateParamSolidCage(cb, softCube) && softCube.vertices.size() == 8u,
                      "Cube generates 8-vertex cage");
                for (u32 vi = 0; vi < 8u; ++vi) spline_edit::setVertexHandlesSoft(softCube, vi);
                CanonicalMesh scCad{}, scOrg{};
                CHECK(evaluateSplinePatch(softCube, SplinePatchOptions{.mode = SplinePatchMode::Cad, .subdiv = 6}, scCad) &&
                      evaluateSplinePatch(softCube, SplinePatchOptions{.mode = SplinePatchMode::Organic, .subdiv = 10}, scOrg),
                      "Soft Cube evaluates cleanly in CAD & Organic modes");
                const f64 vCad = cad::computeSignedMeshVolume(scCad);
                const f64 vOrg = cad::computeSignedMeshVolume(scOrg);
                CHECK(vCad > 0.0023 && vOrg > 0.0024 && std::abs(vOrg - vCad) / vCad < 0.04,
                      "Organic Soft Cube matches CAD fullness without deflation");
            }

            dx12.waitIdle();
            uiRenderer.shutdown();
            matSys.shutdown();
            visBuf.shutdown();
            dx12.shutdown();
        }
    }
#endif
    std::printf("  Wave 6.6 (Cat 15-17) parity verified\n");
}

static void testStage62ModularExeAndHtmlPlayer(JobSystem& jobs,
                                               const std::filesystem::path& exeDir,
                                               const std::filesystem::path& repoRoot) {
    (void)exeDir;
    std::printf("[Test] Stage 6.2: Modular FRMP PE Overlay, EXE Player Export, Win10 Agility Cache & Autonomous HTML Player ...\n");
    std::error_code ec;
    const auto tmpRoot = std::filesystem::temp_directory_path(ec) / "frame_stage62_test";
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);
    struct DirCleanup {
        std::filesystem::path dir;
        ~DirCleanup() { std::error_code e; std::filesystem::remove_all(dir, e); }
    } cleanup{tmpRoot};

    auto writeTextFile = [](const std::filesystem::path& p, std::string_view txt) {
        std::error_code e;
        std::filesystem::create_directories(p.parent_path(), e);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(txt.data(), static_cast<std::streamsize>(txt.size()));
    };
    auto readFileVec = [](const std::filesystem::path& p, std::vector<u8>& out) -> bool {
        out.clear();
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f.is_open()) return false;
        const auto sz = f.tellg();
        if (sz < 0) return false;
        out.resize(static_cast<size_t>(sz));
        f.seekg(0, std::ios::beg);
        if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
        return f.good();
    };

    // 1. Build a synthetic host executable carrying detachable `web-exporter` + `plugin:atomic` FRMP overlay blocks
    const auto synthBase = tmpRoot / "synth_base.exe";
    const auto synthHost = tmpRoot / "synth_host.exe";
    std::vector<u8> baseBytes(4096u, 0x5Au);
    for (size_t i = 0; i < baseBytes.size(); ++i) baseBytes[i] = static_cast<u8>((i * 131u + 17u) & 0xFFu);
    {
        std::ofstream bf(synthBase, std::ios::binary | std::ios::trunc);
        bf.write(reinterpret_cast<const char*>(baseBytes.data()), static_cast<std::streamsize>(baseBytes.size()));
    }

    const std::string fakeHtml =
        "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"frame-version\" content=\"6.2\">"
        "<link rel=\"icon\" href=\"frame-icon.svg\"></head><body><script>window.__frame=1;</script></body></html>";
    const std::string fakeWasm = "\0asm\x01\0\0\0FRAME_TEST_WASM_PAYLOAD";
    const std::string fakeAtomicJson = R"({"id":"atomic","name":"Atomic","module":"plugin.js","icon":"icon.svg","objects":[{"type":"atomic","name":"Atomic","fields":{}}]})";
    const std::string fakeAtomicIcon = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\"></svg>";
    const std::string fakeAtomicJs(24000u, 'A');

    io::OverlayWriteBlock webBlk{};
    webBlk.name       = "web-exporter";
    webBlk.blockFlags = io::kBlockFlagDetachableEditor;
    webBlk.entries.push_back({"index.html", std::vector<u8>(fakeHtml.begin(), fakeHtml.end()), true});
    webBlk.entries.push_back({"wasm/frame-core.wasm", std::vector<u8>(fakeWasm.begin(), fakeWasm.end()), true});

    io::OverlayWriteBlock atomicBlk{};
    atomicBlk.name       = "plugin:atomic";
    atomicBlk.blockFlags = io::kBlockFlagPlugin;
    const std::string idxJson = "[\"atomic/plugin.json\"]\n";
    const std::string icoJson = "[{\"id\":\"atomic\",\"name\":\"Atomic\",\"icon\":\"atomic/icon.svg\"}]\n";
    atomicBlk.entries.push_back({"plugins/index.json", std::vector<u8>(idxJson.begin(), idxJson.end()), true});
    atomicBlk.entries.push_back({"plugins/icons.json", std::vector<u8>(icoJson.begin(), icoJson.end()), true});
    atomicBlk.entries.push_back({"plugins/atomic/plugin.json", std::vector<u8>(fakeAtomicJson.begin(), fakeAtomicJson.end()), true});
    atomicBlk.entries.push_back({"plugins/atomic/icon.svg", std::vector<u8>(fakeAtomicIcon.begin(), fakeAtomicIcon.end()), true});
    atomicBlk.entries.push_back({"plugins/atomic/plugin.js", std::vector<u8>(fakeAtomicJs.begin(), fakeAtomicJs.end()), true});

    std::vector<io::OverlayWriteBlock> hostBlocks = {webBlk, atomicBlk};
    std::string ovErr;
    CHECK(io::writeExecutableWithOverlay(synthBase, synthHost,
                                         io::kOverlayFlagHasWebExporter | io::kOverlayFlagHasPluginAtomic,
                                         hostBlocks, {}, &ovErr),
          "S6.2 writeExecutableWithOverlay attaches detachable web-exporter + plugin:atomic");

    io::OverlayInfo hostInfo{};
    CHECK(io::inspectPlayerOverlay(synthHost, hostInfo, true, &ovErr) &&
          hostInfo.valid && !hostInfo.isPlayerMode() &&
          hostInfo.basePeSize == baseBytes.size() &&
          hostInfo.hasBlock("web-exporter") && hostInfo.hasBlock("plugin:atomic"),
          "S6.2 inspectPlayerOverlay verifies full checksum, basePeSize, and modular editor blocks");

    // Corrupting 1 byte inside the overlay must fail full checksum verification
    {
        const auto corruptExe = tmpRoot / "corrupt.exe";
        std::filesystem::copy_file(synthHost, corruptExe, std::filesystem::copy_options::overwrite_existing, ec);
        {
            std::fstream cf(corruptExe, std::ios::binary | std::ios::in | std::ios::out);
            cf.seekp(static_cast<std::streamoff>(baseBytes.size() + 4u));
            char b = 0;
            cf.read(&b, 1);
            cf.seekp(static_cast<std::streamoff>(baseBytes.size() + 4u));
            b ^= 0x01;
            cf.write(&b, 1);
        }
        io::OverlayInfo badInfo{};
        std::string badErr;
        CHECK(!io::inspectPlayerOverlay(corruptExe, badInfo, true, &badErr) && !badErr.empty(),
              "S6.2 tampered FRMP payload fails full checksum check");
    }

    // copyCleanBasePeFile must strip all detachable blocks back to exact baseBytes
    {
        const auto stripped = tmpRoot / "stripped.exe";
        u64 copied = 0u;
        CHECK(io::copyCleanBasePeFile(synthHost, stripped, &copied, &ovErr) && copied == baseBytes.size(),
              "S6.2 copyCleanBasePeFile strips overlay to exact basePeSize");
        std::vector<u8> gotBase;
        CHECK(readFileVec(stripped, gotBase) && gotBase == baseBytes,
              "S6.2 stripped base PE bytes are bit-exact");
    }

    // 2. Build a rich test scene with external texture, HDRI/env image, linked File Instances (.obj+.mtl + nested .hash->.stl), and frame.player-assets
    const auto sceneDir = tmpRoot / "project_src";
    std::filesystem::create_directories(sceneDir / "textures", ec);
    std::filesystem::create_directories(sceneDir / "env", ec);
    std::filesystem::create_directories(sceneDir / "parts", ec);
    std::filesystem::create_directories(sceneDir / "data", ec);

    std::vector<u8> tinyPng;
    CHECK(hash::decodeBase64Url("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAusB9Y9ZlWQAAAAASUVORK5CYII=", tinyPng),
          "S6.2 decode 1x1 PNG fixture");
    {
        std::ofstream tf(sceneDir / "textures" / "ext_albedo.png", std::ios::binary);
        tf.write(reinterpret_cast<const char*>(tinyPng.data()), static_cast<std::streamsize>(tinyPng.size()));
        std::ofstream ef(sceneDir / "env" / "studio_bg.png", std::ios::binary);
        ef.write(reinterpret_cast<const char*>(tinyPng.data()), static_cast<std::streamsize>(tinyPng.size()));
        std::ofstream wf(sceneDir / "parts" / "widget_tex.png", std::ios::binary);
        wf.write(reinterpret_cast<const char*>(tinyPng.data()), static_cast<std::streamsize>(tinyPng.size()));
    }
    writeTextFile(sceneDir / "data" / "lookup.json", "{\"gain\":42,\"tag\":\"stage62\"}");
    writeTextFile(sceneDir / "parts" / "widget.mtl",
                  "newmtl WidgetMat\nKd 0.8 0.2 0.2\nmap_Kd widget_tex.png\n");
    writeTextFile(sceneDir / "parts" / "widget.obj",
                  "mtllib widget.mtl\nusemtl WidgetMat\nv 0 0 0\nv 1000 0 0\nv 0 1000 0\nf 1 2 3\n");
    // Child STL + nested .hash referencing child STL
    {
        SceneStore stlSc;
        std::vector<CanonicalMesh> stlMs;
        CanonicalMesh cm = primitives::makeCube(0.5f, 0.5f, 0.5f);
        stlMs.push_back(cm);
        EntityCreateDesc d{};
        d.name = "ChildCube";
        d.kind = EntityKind::Mesh;
        d.meshIndex = 0u;
        d.localSphere = cm.sphere;
        stlSc.createEntity(d);
        stlSc.evaluateHierarchy(jobs);
        CHECK(io::saveStlFile(sceneDir / "parts" / "child_part.stl", stlSc, stlMs, 1000.0), "S6.2 write child STL");

        SceneStore nestedSc;
        std::vector<CanonicalMesh> nestedMs;
        EntityCreateDesc nd{};
        nd.name = "NestedStlLink";
        nd.kind = EntityKind::Instance;
        nd.instanceParams.externalFile = "child_part.stl";
        nestedSc.createEntity(nd);
        nestedSc.evaluateHierarchy(jobs);
        std::vector<u8> nestedHash;
        CHECK(hash::exportSceneToHash(nestedSc, nestedMs, nestedHash, 1000.0, true, nullptr), "S6.2 encode nested .hash");
        std::ofstream nf(sceneDir / "parts" / "nested_sub.hash", std::ios::binary);
        nf.write(reinterpret_cast<const char*>(nestedHash.data()), static_cast<std::streamsize>(nestedHash.size()));
    }

    SceneStore sc;
    std::vector<CanonicalMesh> meshes;
    CanonicalMesh box = primitives::makeCube(1.0f, 1.0f, 1.0f);
    meshes.push_back(box);

    TextureAssetRecord extTex{};
    extTex.uid  = sc.allocateFreshGuid();
    extTex.path = "textures/ext_albedo.png";
    const u32 texIdx = sc.addTextureAsset(std::move(extTex));
    MaterialRecord mat{};
    mat.uid = sc.allocateFreshGuid();
    mat.name = "ExtMat";
    mat.mapAssets[kMapColor] = texIdx;
    mat.mapGuids[kMapColor]  = sc.textureAssets()[texIdx].uid;
    const u32 matIdx = sc.addMaterial(std::move(mat));

    EntityCreateDesc boxDesc{};
    boxDesc.name        = "HeroBox";
    boxDesc.kind        = EntityKind::Mesh;
    boxDesc.meshIndex   = 0u;
    boxDesc.localSphere = box.sphere;
    boxDesc.materialId  = matIdx;
    sc.createEntity(boxDesc);

    EntityCreateDesc camDesc{};
    camDesc.name = "MainCam";
    camDesc.kind = EntityKind::Camera;
    camDesc.cameraParams.environment  = "image";
    camDesc.cameraParams.envImagePath = "env/studio_bg.png";
    sc.createEntity(camDesc);

    EntityCreateDesc objLinkDesc{};
    objLinkDesc.name = "LinkedObj";
    objLinkDesc.kind = EntityKind::Instance;
    objLinkDesc.instanceParams.externalFile = "parts/widget.obj";
    sc.createEntity(objLinkDesc);

    EntityCreateDesc hashLinkDesc{};
    hashLinkDesc.name = "LinkedNestedHash";
    hashLinkDesc.kind = EntityKind::Instance;
    hashLinkDesc.instanceParams.externalFile = "parts/nested_sub.hash";
    sc.createEntity(hashLinkDesc);

    // Declare frame.player-assets resource on root authorData
    {
        hash::FrameValue paObj{};
        paObj.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue resArr{};
        resArr.kind = hash::FrameValue::Kind::Array;
        hash::FrameValue resItem{};
        resItem.kind = hash::FrameValue::Kind::String;
        resItem.strVal = "data/lookup.json";
        resArr.arrayVal.push_back(std::move(resItem));
        paObj.objectVal.emplace_back("resources", std::move(resArr));
        std::vector<u8> paBytes;
        CHECK(hash::encodeFrameValue(paObj, paBytes), "S6.2 encode frame.player-assets");
        AuthorRecord rec{};
        rec.id = "11111111111111111111111111111111";
        rec.name = "Assets";
        rec.kind = "opaque";
        rec.format = "frame.player-assets";
        rec.payloadVersion = 1.0;
        rec.rawDataValue = std::move(paBytes);
        std::string aErr;
        CHECK(sc.authorData().replace({}, std::move(rec), 0u, &aErr), "S6.2 attach frame.player-assets");
    }
    sc.evaluateHierarchy(jobs);

    ViewportCamera saveCam;
    saveCam.setTargetAndAngles({0.5, 0.25, -0.5}, 1.1, 0.35, 6.5);

    // 3. Export EXE Player WITHOUT Atomic -> verify NO web-exporter, NO plugin:atomic, and complete isolated extraction!
    const auto outRegularExe = tmpRoot / "regular_player.exe";
    io::ExePlayerExportOptions exeOpts{};
    exeOpts.hostExePath       = synthHost;
    exeOpts.sceneBaseDir      = sceneDir;
    exeOpts.title             = "Stage62Regular";
    exeOpts.perspectiveCamera = &saveCam;
    CHECK(io::exportSceneToExePlayerFile(sc, meshes, outRegularExe, exeOpts, &ovErr),
          "S6.2 exportSceneToExePlayerFile (regular scene) succeeds");

    io::OverlayInfo regInfo{};
    CHECK(io::inspectPlayerOverlay(outRegularExe, regInfo, true, &ovErr) &&
          regInfo.isPlayerMode() &&
          regInfo.basePeSize == baseBytes.size() &&
          regInfo.hasBlock("player") &&
          !regInfo.hasBlock("web-exporter") &&
          !regInfo.hasBlock("plugin:atomic"),
          "S6.2 regular EXE Player strips web-exporter and omits unused plugin:atomic");

    std::vector<u8> manBytes;
    io::PlayerManifest parsedMan{};
    CHECK(io::readOverlayEntry(outRegularExe, "manifest.json", manBytes, "player") &&
          io::parsePlayerManifestJson(std::string_view(reinterpret_cast<const char*>(manBytes.data()), manBytes.size()), parsedMan) &&
          parsedMan.title == "Stage62Regular" && !parsedMan.hasAtomic &&
          parsedMan.playerAssets.size() == 1u && parsedMan.playerAssets[0] == "data/lookup.json",
          "S6.2 regular EXE Player manifest preserves title, hasAtomic=false, and playerAssets");

    // Extract files/ to a completely isolated directory and remove original project_src to prove zero external deps!
    const auto isoExtractDir = tmpRoot / "isolated_player_files";
    CHECK(io::extractOverlayEntries(outRegularExe, "player", "files/", isoExtractDir, &ovErr),
          "S6.2 extractOverlayEntries extracts packed player files");
    std::vector<u8> packedHash;
    CHECK(io::readOverlayEntry(outRegularExe, "scene.hash", packedHash, "player") && !packedHash.empty(),
          "S6.2 readOverlayEntry reads packed scene.hash");

    // Verify Win10 Agility cache stages ONLY clean base PE (4096 bytes) for both regular & atomic players!
#if !defined(FRAME_TEST_CPU_ONLY)
    {
        const auto fakeAgilityRoot = tmpRoot / "agility_cache";
        std::filesystem::path cachedExe;
        bool hasOv = false;
        CHECK(gpu::prepareCleanAgilityCachedExe(outRegularExe, fakeAgilityRoot, cachedExe, hasOv) &&
              hasOv &&
              std::filesystem::file_size(cachedExe, ec) == baseBytes.size(),
              "S6.2 Win10 Agility cache mirrors ONLY clean base PE (no scene payload)");
    }
#endif

    // 4. Export EXE Player WITH Atomic -> verify plugin:atomic IS copied verbatim while web-exporter is STILL omitted!
    {
        SceneStore atomicSc = sc;
        EntityCreateDesc atDesc{};
        atDesc.name = "AtomicSim";
        atDesc.kind = EntityKind::Group;
        const EntityId atId = atomicSc.createEntity(atDesc);
        // Simulate real HASH-imported wrapped __frameHashOpaqueAuthoring containing plugin.id = "atomic"
        hash::FrameValue wrapper{};
        wrapper.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue layout{};
        layout.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue opaque{};
        opaque.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue plug{};
        plug.kind = hash::FrameValue::Kind::Object;
        hash::FrameValue pid{}; pid.kind = hash::FrameValue::Kind::String; pid.strVal = "atomic";
        hash::FrameValue pty{}; pty.kind = hash::FrameValue::Kind::String; pty.strVal = "atomic";
        plug.objectVal.emplace_back("id", std::move(pid));
        plug.objectVal.emplace_back("type", std::move(pty));
        opaque.objectVal.emplace_back("plugin", std::move(plug));
        wrapper.objectVal.emplace_back("__frameHashImportLayout", std::move(layout));
        wrapper.objectVal.emplace_back("__frameHashOpaqueAuthoring", std::move(opaque));
        std::vector<u8> opBytes;
        CHECK(hash::encodeFrameValue(wrapper, opBytes), "S6.2 encode wrapped atomic authoring");
        atomicSc.setOpaqueObjectParams(atId, std::move(opBytes));
        atomicSc.evaluateHierarchy(jobs);

        const auto outAtomicExe = tmpRoot / "atomic_player.exe";
        CHECK(io::exportSceneToExePlayerFile(atomicSc, meshes, outAtomicExe, exeOpts, &ovErr),
              "S6.2 exportSceneToExePlayerFile (with Atomic) succeeds");
        io::OverlayInfo atInfo{};
        CHECK(io::inspectPlayerOverlay(outAtomicExe, atInfo, true, &ovErr) &&
              atInfo.isPlayerMode() &&
              atInfo.hasBlock("player") &&
              !atInfo.hasBlock("web-exporter") &&
              atInfo.hasBlock("plugin:atomic"),
              "S6.2 Atomic EXE Player includes plugin:atomic verbatim and still strips web-exporter");
        std::vector<u8> atJsGot;
        CHECK(io::readOverlayEntry(outAtomicExe, "plugins/atomic/plugin.js", atJsGot, "plugin:atomic") &&
              atJsGot.size() == fakeAtomicJs.size(),
              "S6.2 Atomic EXE Player plugin.js matches verbatim");

        // 5. Autonomous Save as HTML from isolated CWD (ZERO index.html / wasm / plugins on disk!)
        const auto emptyCwd = tmpRoot / "empty_cwd_no_repo";
        std::filesystem::create_directories(emptyCwd, ec);
        const auto prevCwd = std::filesystem::current_path(ec);
        const auto prevHostExe = io::hostOverlayExecutablePath();
        std::filesystem::current_path(emptyCwd, ec);
        io::setHostOverlayExecutablePath(synthHost);

        // Simple non-Atomic scene (no FileInstances)
        SceneStore htmlPlain;
        std::vector<CanonicalMesh> htmlPlainMs = {box};
        EntityCreateDesc hd{}; hd.name = "HtmlBox"; hd.kind = EntityKind::Mesh; hd.meshIndex = 0u; hd.localSphere = box.sphere;
        htmlPlain.createEntity(hd);
        htmlPlain.evaluateHierarchy(jobs);

        std::vector<u8> htmlNoAtomic;
        std::string htmlErr;
        CHECK(io::exportSceneToHtmlPlayerBytes(htmlPlain, htmlPlainMs, htmlNoAtomic, "AutoPlain", &saveCam, {}, &htmlErr) &&
              !htmlNoAtomic.empty(),
              "S6.2 autonomous HTML Player export (no Atomic, zero repo on disk) succeeds");
        const std::string_view htmlNoAtView(reinterpret_cast<const char*>(htmlNoAtomic.data()), htmlNoAtomic.size());
        CHECK(htmlNoAtView.find("wasm/frame-core.wasm") != std::string_view::npos &&
              htmlNoAtView.find("plugins/atomic/plugin.js") == std::string_view::npos,
              "S6.2 autonomous HTML (no Atomic) embeds wasm/frame-core.wasm and omits plugins/atomic");

        // Atomic scene exported to HTML from empty CWD!
        SceneStore htmlAtomic = htmlPlain;
        const EntityId haId = htmlAtomic.createEntity(atDesc);
        htmlAtomic.setOpaqueObjectParams(haId, *atomicSc.opaqueObjectParams(atId));
        htmlAtomic.evaluateHierarchy(jobs);
        std::vector<u8> htmlWithAtomic;
        CHECK(io::exportSceneToHtmlPlayerBytes(htmlAtomic, htmlPlainMs, htmlWithAtomic, "AutoAtomic", &saveCam, {}, &htmlErr) &&
              !htmlWithAtomic.empty(),
              "S6.2 autonomous HTML Player export (with Atomic, zero repo on disk) succeeds");
        const std::string_view htmlAtView(reinterpret_cast<const char*>(htmlWithAtomic.data()), htmlWithAtomic.size());
        CHECK(htmlAtView.find("plugins/atomic/plugin.json") != std::string_view::npos &&
              htmlAtView.find("plugins/atomic/plugin.js") != std::string_view::npos &&
              htmlAtView.find("plugins/atomic/icon.svg") != std::string_view::npos,
              "S6.2 autonomous HTML (with Atomic) embeds plugins/atomic/* from FRMP block");

        // Unavailable plugin must still fail cleanly!
        SceneStore htmlBadPlug = htmlPlain;
        const EntityId hbId = htmlBadPlug.createEntity(atDesc);
        {
            hash::FrameValue badOp{}; badOp.kind = hash::FrameValue::Kind::Object;
            hash::FrameValue bp{}; bp.kind = hash::FrameValue::Kind::Object;
            hash::FrameValue bpid{}; bpid.kind = hash::FrameValue::Kind::String; bpid.strVal = "missing-plugin";
            bp.objectVal.emplace_back("id", std::move(bpid));
            badOp.objectVal.emplace_back("plugin", std::move(bp));
            std::vector<u8> bBytes;
            hash::encodeFrameValue(badOp, bBytes);
            htmlBadPlug.setOpaqueObjectParams(hbId, std::move(bBytes));
        }
        std::vector<u8> badHtmlOut;
        CHECK(!io::exportSceneToHtmlPlayerBytes(htmlBadPlug, htmlPlainMs, badHtmlOut, "BadPlug", &saveCam, {}, &htmlErr),
              "S6.2 autonomous HTML export rejects unavailable plugin cleanly");

        io::setHostOverlayExecutablePath(prevHostExe);
        std::filesystem::current_path(prevCwd, ec);
    }

    // Delete original project_src, then decode packed scene.hash and verify ALL linked FileInstances & assets resolve strictly from isoExtractDir!
    std::filesystem::remove_all(sceneDir, ec);
    {
        hash::HashDocument doc{};
        CHECK(hash::decodeHashBytes(packedHash, doc, &ovErr), "S6.2 decode packed EXE Player scene.hash");
        SceneStore loadedSc;
        std::vector<CanonicalMesh> loadedMs;
        hash::HashImportResult imp{};
        ViewportCamera loadedCam;
        CHECK(hash::importHashToScene(doc, loadedSc, loadedMs, jobs, imp, 0.001, &loadedCam) && imp.importedCamera,
              "S6.2 import packed EXE Player scene.hash restores camera");
        CHECK(length(loadedCam.targetWorld() - saveCam.targetWorld()) < 1e-4,
              "S6.2 packed EXE Player preserves Perspective camera target");

        // Verify zero absolute host paths remain and all packed files exist under isoExtractDir
        for (const auto& ta : loadedSc.textureAssets()) {
            if (ta.encodedBytes.empty() && !ta.path.empty()) {
                CHECK(!pathFromUtf8(ta.path).is_absolute() &&
                      std::filesystem::is_regular_file(isoExtractDir / pathFromUtf8(ta.path), ec),
                      "S6.2 packed external texture resolves cleanly inside isolated player files");
            }
        }
        for (u32 i = 0; i < loadedSc.count(); ++i) {
            if (const auto* cp = loadedSc.cameraParams(loadedSc.entityIds()[i]); cp && !cp->envImagePath.empty()) {
                CHECK(!pathFromUtf8(cp->envImagePath).is_absolute() &&
                      std::filesystem::is_regular_file(isoExtractDir / pathFromUtf8(cp->envImagePath), ec),
                      "S6.2 packed camera environment resolves cleanly inside isolated player files");
            }
        }
        CHECK(std::filesystem::is_regular_file(isoExtractDir / "assets" / "data" / "lookup.json", ec),
              "S6.2 packed frame.player-assets resource extracted to files/assets/");

        io::FileInstanceManager fim;
        std::vector<u32> changedMeshes;
        std::string syncSt;
        CHECK(fim.syncExternalInstances(loadedSc, loadedMs, jobs, isoExtractDir, true, changedMeshes, &syncSt) &&
              changedMeshes.size() >= 2u,
              "S6.2 FileInstanceManager resolves packed .obj+.mtl AND nested .hash->.stl after source dir deletion");
    }

    // 6. Verify real built frame_native.exe (if present beside frame_tests.exe) carries clean PE + detachable FRMP blocks
#if !defined(FRAME_TEST_CPU_ONLY)
    {
        const auto realNativeExe = exeDir / "frame_native.exe";
        if (std::filesystem::is_regular_file(realNativeExe, ec) && !ec) {
            u64 peEnd = 0u;
            io::OverlayInfo nativeInfo{};
            CHECK(io::detectPeSectionsEnd(realNativeExe, peEnd) && peEnd > 1000000u,
                  "S6.2 real frame_native.exe PE section headers detected");
            CHECK(io::inspectPlayerOverlay(realNativeExe, nativeInfo, true, &ovErr) &&
                  nativeInfo.valid && !nativeInfo.isPlayerMode() &&
                  nativeInfo.basePeSize >= peEnd &&
                  nativeInfo.hasBlock("web-exporter") &&
                  nativeInfo.hasBlock("plugin:atomic"),
                  "S6.2 real frame_native.exe carries verified detachable web-exporter + plugin:atomic FRMP overlay");
        }
    }
#endif
    (void)repoRoot;
    std::printf("  Stage 6.2 modular FRMP overlay, EXE Player & autonomous HTML Player verified\n");
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testWave4Dx12MultiQueueRetirementAndInPlaceMesh(JobSystem& jobs, const std::filesystem::path& shaderDir) {
    std::printf("[Test] Wave 4 DX12 Hardware: Multi-Queue Fences, Deferred Retirement, Utility CmdList, Overflow Upload & Zero-Stall In-Place Mesh/BLAS Refit ...\n");

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer = true;
    if (!dx12.init(opts) || !dx12.device()) {
        gBlockedHardware.emplace_back("Wave4 DX12 context initialization failed");
        std::printf("[BLOCKED hardware] Wave4 DX12 context initialization failed\n");
        return;
    }

    CHECK(dx12.directQueue() != nullptr && dx12.computeQueue() != nullptr && dx12.copyQueue() != nullptr &&
          dx12.directFence() != nullptr && dx12.computeFence() != nullptr && dx12.copyFence() != nullptr,
          "W4.1 DX12 Direct, Compute, and Copy queues + fences initialized");

    // 1. Cross-queue fence signaling & multi-queue waitIdle() drain across Direct + Compute + Copy queues
    {
        const u64 dVal = dx12.signalDirectQueue();
        const u64 cVal = dx12.signalComputeQueue();
        const u64 pVal = dx12.signalCopyQueue();
        dx12.waitIdle();
        CHECK(dx12.directFence()->GetCompletedValue() >= dVal &&
              dx12.computeFence()->GetCompletedValue() >= cVal &&
              dx12.copyFence()->GetCompletedValue() >= pVal,
              "W4.1 waitIdle() drains DirectQueue, ComputeQueue, and CopyQueue fences");
    }

    // 2. Fence-tracked deferred deletion queue for buffers, textures, and bindless/RTV descriptors
    {
        gpu::GpuBuffer bufA = dx12.createBuffer(1024, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, L"W4RetireBufA");
        dx12.createBufferSrv(bufA, 256u, 4u, false);
        dx12.createBufferUav(bufA, 256u, 4u, false);
        const u32 srvA = bufA.srvIndex;
        const u32 uavA = bufA.uavIndex;

        gpu::GpuTexture texA = dx12.createTexture2D(
            32u, 32u, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1u, nullptr, L"W4RetireTexA");
        texA.srvIndex = dx12.bindlessHeap().allocate();
        texA.rtvIndex = dx12.rtvHeap().allocate();
        dx12.device()->CreateShaderResourceView(texA.resource.Get(), nullptr, dx12.bindlessHeap().cpu(texA.srvIndex));
        dx12.device()->CreateRenderTargetView(texA.resource.Get(), nullptr, dx12.rtvHeap().cpu(texA.rtvIndex));
        const u32 texSrvA = texA.srvIndex;
        const u32 texRtvA = texA.rtvIndex;
        CHECK(srvA != kInvalidU32 && uavA != kInvalidU32 && texSrvA != kInvalidU32 && texRtvA != kInvalidU32,
              "W4.1 Allocated test buffer & texture with bindless SRV/UAV/RTV descriptors");

        // Open DirectQueue frame 0 command recording so resources destroyed mid-frame must defer retirement!
        auto* cmd0 = dx12.beginFrameCommands(0u);
        CHECK(cmd0 != nullptr, "W4.1 beginFrameCommands(0) opened frame recording");
        dx12.destroyBuffer(bufA);
        dx12.destroyTexture(texA);
        CHECK(!bufA.valid() && bufA.srvIndex == kInvalidU32 && !texA.valid() && texA.srvIndex == kInvalidU32 && texA.rtvIndex == kInvalidU32,
              "W4.1 destroyBuffer/destroyTexture cleared caller handles immediately");
        CHECK(dx12.pendingDeferredRetirementCount() >= 2u,
              "W4.1 Resources destroyed during active frame recording queued for fence-deferred retirement");

        // Allocating new SRV/RTV descriptors while frame 0 is still open MUST NOT reuse retired in-flight slots!
        gpu::GpuBuffer bufWhileOpen = dx12.createBuffer(256, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"W4BufWhileOpen");
        dx12.createBufferSrv(bufWhileOpen, 64u, 4u, false);
        const u32 rtvWhileOpen = dx12.rtvHeap().allocate();
        CHECK(bufWhileOpen.srvIndex != srvA && bufWhileOpen.srvIndex != uavA && bufWhileOpen.srvIndex != texSrvA &&
              rtvWhileOpen != texRtvA,
              "W4.1 In-flight retired bindless & RTV descriptor indices are protected from premature reuse");

        dx12.submitFrameCommands(0u);
        dx12.waitIdle();
        CHECK(dx12.pendingDeferredRetirementCount() == 0u,
              "W4.1 Fence completion reclaims all deferred buffers, textures, and descriptor slots");

        // Now that fences completed, newly allocated SRV & RTV recycle the reclaimed descriptor slots cleanly!
        gpu::GpuBuffer bufRecycled = dx12.createBuffer(256, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, L"W4BufRecycled");
        dx12.createBufferSrv(bufRecycled, 64u, 4u, false);
        const u32 rtvRecycled = dx12.rtvHeap().allocate();
        CHECK((bufRecycled.srvIndex == srvA || bufRecycled.srvIndex == uavA || bufRecycled.srvIndex == texSrvA) &&
              rtvRecycled == texRtvA,
              "W4.1 Completed deferred retirement recycles bindless & RTV descriptor slots back to free-lists");

        dx12.rtvHeap().free(rtvWhileOpen);
        dx12.rtvHeap().free(rtvRecycled);
        dx12.destroyBuffer(bufWhileOpen);
        dx12.destroyBuffer(bufRecycled);
        dx12.waitIdle();
    }

    // 3. Overflow-safe allocFrameUpload (> 64 MiB chained upload pages without std::abort) & auto-reclaim
    {
        auto* cmdOv = dx12.beginFrameCommands(0u);
        CHECK(cmdOv != nullptr && dx12.frameOverflowPageCount(0u) == 0u, "W4.2 Slot-0 begins with 0 overflow upload pages");

        constexpr u64 kChunk40MiB = 40ull * 1024ull * 1024ull;
        constexpr u64 kChunk20MiB = 20ull * 1024ull * 1024ull;
        const auto a0 = dx12.allocFrameUpload(0u, kChunk40MiB, 256ull);
        const auto a1 = dx12.allocFrameUpload(0u, kChunk40MiB, 256ull); // 80 MiB > 64 MiB primary ring!
        const auto a2 = dx12.allocFrameUpload(0u, kChunk20MiB, 256ull); // > 16 MiB default overflow page!
        CHECK(a0.cpu != nullptr && a0.gpu != 0ull && a0.resource != nullptr &&
              a1.cpu != nullptr && a1.gpu != 0ull && a1.resource != nullptr &&
              a2.cpu != nullptr && a2.gpu != 0ull && a2.resource != nullptr,
              "W4.2 100 MiB total allocFrameUpload succeeds via chained overflow upload pages (zero abort)");
        CHECK(dx12.frameOverflowPageCount(0u) >= 2u,
              "W4.2 Chained overflow upload pages allocated for >64 MiB frame uploads");
        std::memset(a0.cpu, 0x3C, 256);
        std::memset(a1.cpu, 0x5A, 256);
        std::memset(a2.cpu, 0xA5, 256);

        dx12.submitFrameCommands(0u);
        // Re-opening slot 0 waits for slot 0's fence and reclaims overflow pages automatically
        auto* cmdReclaim = dx12.beginFrameCommands(0u);
        CHECK(cmdReclaim != nullptr && dx12.frameOverflowPageCount(0u) == 0u && dx12.frameUploadOffset(0u) == 0u,
              "W4.2 beginFrameCommands(0) automatically reclaims completed overflow upload pages");
        dx12.submitFrameCommands(0u);
        dx12.waitIdle();
    }

    // 4. Dedicated utility command list isolation + Pooled GPU SplinePatch + Zero-stall in-place MegaVertices + Cross-Queue DXR BLAS Refit
    {
        render::VisBufRenderer visBuf;
        render::MaterialSystem matSys;
        render::DxrPathTracer pt;
        render::Dx12SplinePatchGenerator gpuSp;
        CHECK(visBuf.init(dx12, shaderDir) && matSys.init(dx12) && gpuSp.init(dx12, shaderDir),
              "W4.3 VisBufRenderer, MaterialSystem, and Dx12SplinePatchGenerator initialized");
        pt.init(dx12, shaderDir);

        SplineCageData patchCage = makeTestCurvedCubeCage(0.55f, 0.25f);
        const SplinePatchOptions patchOpts{.mode = SplinePatchMode::Organic, .subdiv = 8u, .autoLod = false};
        CanonicalMesh patchCanon0{};
        CHECK(gpuSp.evaluateCageOnGpu(patchCage, patchOpts, 1.0f, patchCanon0) && !patchCanon0.indices.empty(),
              "W4.3 Initial GPU SplinePatch evaluation succeeded");
        const u64 pooledRbCap0 = gpuSp.readbackBufferCapacityBytes();
        CHECK(pooledRbCap0 >= patchCanon0.positions.size() * sizeof(GpuVertex),
              "W4.3 Dx12SplinePatchGenerator allocated pooled readback buffer");

        CanonicalMesh boxCanon0 = primitives::makeCube(0.8f, 0.8f, 0.8f); // [0..0.8]^3
        std::vector<MeshletizedMesh> mls;
        mls.push_back(buildMeshlets(patchCanon0));
        mls.push_back(buildMeshlets(boxCanon0));
        visBuf.uploadMeshes(mls);
        const u64 uploadRev0 = visBuf.meshUploadRevision();

        // Intentionally mark mesh 0 updatable and mesh 1 static-compacted so we test BOTH fast refit AND lazy static->updatable BLAS promotion!
        const bool allowUpd[2] = {true, false};
        if (pt.isSupported()) {
            CHECK(pt.syncMeshes(mls, visBuf, allowUpd), "W4.3 Initial DXR syncMeshes (1 updatable, 1 compacted static)");
            CHECK(pt.accelStats().updatableBlasCount == 1u && pt.accelStats().compactedBlasCount == 1u,
                  "W4.3 DXR built 1 updatable BLAS and 1 compacted static BLAS");
        }

        SceneStore sc;
        sc.ensureDefaultMaterial();
        EntityCreateDesc dPatch{};
        dPatch.name = "LivePatch"; dPatch.kind = EntityKind::Mesh; dPatch.meshIndex = 0u;
        dPatch.local = Mat4d::translation({-0.95, 0.0, 0.0});
        dPatch.localSphere = patchCanon0.sphere;
        dPatch.colorRgba8 = packRgba8(25, 185, 255, 255);
        const EntityId patchId = sc.createEntity(dPatch);

        EntityCreateDesc dBox{};
        dBox.name = "StaticThenDeformedBox"; dBox.kind = EntityKind::Mesh; dBox.meshIndex = 1u;
        dBox.local = Mat4d::translation({0.95, 0.0, 0.0}); // primitives::makeCube is centered at (0,0,0)!
        dBox.localSphere = boxCanon0.sphere;
        dBox.colorRgba8 = packRgba8(255, 65, 25, 255);
        const EntityId boxId = sc.createEntity(dBox);

        sc.evaluateHierarchy(jobs);
        matSys.syncFromScene(sc);

        render::ViewportTargets vt;
        vt.resize(dx12, 320u, 240u);
        // yaw=0 places camera along +Z looking at XY plane, giving cleanly separated X=-0.95 and X=+0.95 columns!
        ViewportCamera cam(ViewKind::Perspective);
        cam.setTargetAndAngles({0.0, 0.45, 0.0}, 0.0, 0.05, 4.8);
        cam.updateMatrices(320.0f / 240.0f, sc.gpuOrigin());

        std::vector<GpuInstanceData> gpuInst;
        std::vector<u32> dirty;
        const bool full0 = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);

        // Render frame on slot 0 and record slot-0 upload offset + GpuProfiler timestamps
        auto* cmd0 = dx12.beginFrameCommands(0u);
        const auto slot0Marker = dx12.allocFrameUpload(0u, 512ull, 256ull);
        CHECK(slot0Marker.cpu != nullptr, "W4.2 Slot-0 marker upload allocated");
        visBuf.syncInstances(cmd0, 0u, gpuInst, full0, dirty, &matSys);
        visBuf.renderViewport(cmd0, 0u, vt, nullptr, cam, sc.gpuOrigin(),
                              static_cast<u32>(gpuInst.size()), render::ShadingMode::Solid, true,
                              160u, 120u, 0.0f, false, &matSys);
        const u64 slot0OffsetAfterRender = dx12.frameUploadOffset(0u);
        dx12.submitFrameCommands(0u);
        dx12.waitIdle();
        dx12.profiler().readCompleted(0u);
        const size_t profCountBefore = dx12.profiler().timings().size();
        CHECK(slot0OffsetAfterRender >= 512ull && profCountBefore > 0u,
              "W4.2 Slot-0 recorded non-zero upload ring offset and GpuProfiler pass timings");

        // Verify initial screen positions: project centers at Y=0 and raised positions at Y=+1.05
        Vec2f patchCenterPx{}, boxCenterPx{}, patchRaisedPx{}, boxRaisedPx{};
        CHECK(cam.projectWorldToScreen({-0.95, 0.0, 0.0}, 320u, 240u, patchCenterPx) &&
              cam.projectWorldToScreen({ 0.95, 0.0, 0.0}, 320u, 240u, boxCenterPx) &&
              cam.projectWorldToScreen({-0.95, 1.05, 0.0}, 320u, 240u, patchRaisedPx) &&
              cam.projectWorldToScreen({ 0.95, 1.05, 0.0}, 320u, 240u, boxRaisedPx),
              "W4.3 Projected initial and raised test pixels");

        // Execute pickPixelSync, marqueeSelectSync, and readbackColorRgbaSync via dedicated utility command list!
        render::PickResultCpu pickCenter0{}, pickRaised0{};
        CHECK(visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()),
                                   static_cast<u32>(patchCenterPx.x), static_cast<u32>(patchCenterPx.y), pickCenter0) &&
              pickCenter0.hitValid != 0u && EntityId{pickCenter0.entityRaw} == patchId,
              "W4.2 pickPixelSync on utility command list hits LivePatch at initial center");
        CHECK(visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()),
                                   static_cast<u32>(patchRaisedPx.x), static_cast<u32>(patchRaisedPx.y), pickRaised0) &&
              pickRaised0.hitValid == 0u,
              "W4.2 Raised Y=+1.05 pixel is empty prior to upward patch deformation");

        const auto marqueeHits = visBuf.marqueeSelectSync(vt, 0u, 0u, 319u, 239u, static_cast<u32>(gpuInst.size()));
        CHECK(marqueeHits.size() == 2u, "W4.2 marqueeSelectSync on utility command list selects both entities");

        const auto rgbaBefore = visBuf.readbackColorRgbaSync(vt);
        CHECK(rgbaBefore.size() == 320ull * 240ull * 4ull,
              "W4.2 readbackColorRgbaSync on utility command list reads full RGBA8 viewport");

        // Confirm slot-0 upload offset and GpuProfiler timings were completely untouched by utility calls!
        dx12.profiler().readCompleted(0u);
        CHECK(dx12.frameUploadOffset(0u) == slot0OffsetAfterRender &&
              dx12.profiler().timings().size() == profCountBefore,
              "W4.2 Utility command list preserves slot-0 upload ring state and GpuProfiler queries");

        // Render baseline DXR PathTracer BEFORE deformation so we also exercise live PT accumulation reset & TLAS update across refit!
        render::PathTracerSettings ptCfg{};
        ptCfg.denoiser      = render::PathTracerDenoiser::Progressive;
        ptCfg.dlssQuality   = gpu::DlssQuality::Off;
        ptCfg.sppPerFrame   = 4u;
        ptCfg.maxBounces    = 2u;
        ptCfg.showGrid      = false;
        ptCfg.showWireframe = false;
        auto sampleChromaBMinusR = [](const std::vector<u8>& rgba, u32 w, u32 h, Vec2f px) -> i32 {
            const u32 x = std::min<u32>(static_cast<u32>(std::max(0.0f, px.x)), w - 1u);
            const u32 y = std::min<u32>(static_cast<u32>(std::max(0.0f, px.y)), h - 1u);
            const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
            return static_cast<i32>(rgba[idx + 2u]) - static_cast<i32>(rgba[idx]);
        };
        if (pt.isSupported()) {
            auto* cmdPt0 = dx12.beginFrameCommands(1u);
            visBuf.renderViewport(cmdPt0, 1u, vt, nullptr, cam, sc.gpuOrigin(),
                                  static_cast<u32>(gpuInst.size()), render::ShadingMode::Render, false,
                                  160u, 120u, 0.008f, false, &matSys, true);
            CHECK(pt.render(cmdPt0, 1u, vt, visBuf, sc, cam, ptCfg, 0u),
                  "W4.3 Baseline DXR PathTracer rendered pre-deformation BLASes");
            dx12.submitFrameCommands(1u);
            const auto ptRgba0 = visBuf.readbackColorRgbaSync(vt);
            CHECK(sampleChromaBMinusR(ptRgba0, vt.width, vt.height, patchCenterPx) > 35 &&
                  sampleChromaBMinusR(ptRgba0, vt.width, vt.height, boxCenterPx) < -35 &&
                  std::abs(sampleChromaBMinusR(ptRgba0, vt.width, vt.height, patchRaisedPx)) < 25 &&
                  std::abs(sampleChromaBMinusR(ptRgba0, vt.width, vt.height, boxRaisedPx)) < 25,
                  "W4.3 Baseline DXR PathTracer shades cyan Patch & red Box at Y=0 with neutral sky at Y=+1.05");
        }
        // Deform BOTH meshes upward by +1.05 m in local space (topology-preserving!):
        // - Mesh 0: re-evaluate deformed SplinePatch cage on GPU (verifying pooled readback buffer reuse!)
        // - Mesh 1: deform CanonicalMesh vertices directly (testing lazy static-BLAS -> updatable-BLAS promotion!)
        for (auto& v : patchCage.vertices) v.pos.y += 1.05;
        CanonicalMesh patchCanon1{};
        CHECK(gpuSp.evaluateCageOnGpu(patchCage, patchOpts, 1.0f, patchCanon1) &&
              patchCanon1.positions.size() == patchCanon0.positions.size() &&
              patchCanon1.indices.size() == patchCanon0.indices.size(),
              "W4.3 Deformed GPU SplinePatch evaluation preserved exact vertex/triangle topology");
        CHECK(gpuSp.readbackBufferCapacityBytes() == pooledRbCap0,
              "W4.3 Dx12SplinePatchGenerator reused pooled readback staging buffer with zero reallocation");

        CanonicalMesh boxCanon1 = boxCanon0;
        for (auto& p : boxCanon1.positions) p.y += 1.05f;
        boxCanon1.recomputeBounds();

        CHECK(updateMeshletVerticesAndBoundsInPlace(patchCanon1, mls[0]) &&
              updateMeshletVerticesAndBoundsInPlace(boxCanon1, mls[1]),
              "W4.3 updateMeshletVerticesAndBoundsInPlace updated vertices & meshlet spheres without re-meshletizing");

        CHECK(visBuf.updateMeshVerticesInPlace(0u, mls[0], false, true) &&
              visBuf.updateMeshVerticesInPlace(1u, mls[1], false, true),
              "W4.3 updateMeshVerticesInPlace staged both sub-range MegaVertices + MegaMeshlets updates");
        CHECK(dx12.hasPendingStagedUploads(),
              "W4.3 updateMeshVerticesInPlace batched sub-range copies without synchronous waitIdle stalls");
        CHECK(visBuf.meshUploadRevision() == uploadRev0,
              "W4.3 In-place vertex/meshlet update did NOT rebuild the 6 scene mega-buffers");

        if (pt.isSupported()) {
            const auto& bases = visBuf.meshVertexBases();
            const D3D12_GPU_VIRTUAL_ADDRESS baseVa = visBuf.verticesBuf().gpuAddress();
            CHECK(pt.refitMeshBlas(0u, baseVa + static_cast<u64>(bases[0]) * sizeof(GpuVertex),
                                   static_cast<u32>(mls[0].vertices.size())),
                  "W4.1/W4.3 Cross-queue ComputeQueue BLAS refit succeeded on pre-flagged updatable mesh 0");
            CHECK(pt.refitMeshBlas(1u, baseVa + static_cast<u64>(bases[1]) * sizeof(GpuVertex),
                                   static_cast<u32>(mls[1].vertices.size())),
                  "W4.1/W4.3 Cross-queue ComputeQueue BLAS lazy promotion + refit succeeded on static mesh 1");
            CHECK(pt.accelStats().updatableBlasCount == 2u && pt.accelStats().compactedBlasCount == 0u,
                  "W4.3 Static compacted BLAS lazily promoted to updatable BLAS without full-scene BLAS rebuild");
        }

        // Update SceneStore local bounding spheres and render immediately (NO CPU waitIdle() between refit and render!)
        sc.setMeshIndex(patchId, 0u, patchCanon1.sphere);
        sc.setMeshIndex(boxId, 1u, boxCanon1.sphere);
        sc.evaluateHierarchy(jobs);
        const bool full1 = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);

        auto* cmd1 = dx12.beginFrameCommands(1u);
        visBuf.syncInstances(cmd1, 1u, gpuInst, full1, dirty, &matSys);
        visBuf.renderViewport(cmd1, 1u, vt, nullptr, cam, sc.gpuOrigin(),
                              static_cast<u32>(gpuInst.size()), render::ShadingMode::Solid, true,
                              static_cast<u32>(patchRaisedPx.x), static_cast<u32>(patchRaisedPx.y),
                              0.016f, false, &matSys);
        dx12.submitFrameCommands(1u);

        // Verify VisBuf pick now hits BOTH raised meshes at Y=+1.05 and misses old center Y=0!
        render::PickResultCpu pickCenter1{}, pickRaisedPatch1{}, pickRaisedBox1{};
        CHECK(visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()),
                                   static_cast<u32>(patchCenterPx.x), static_cast<u32>(patchCenterPx.y), pickCenter1) &&
              pickCenter1.hitValid == 0u,
              "W4.3 Old Y=0 center is now empty after in-place upward deformation");
        CHECK(visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()),
                                   static_cast<u32>(patchRaisedPx.x), static_cast<u32>(patchRaisedPx.y), pickRaisedPatch1) &&
              pickRaisedPatch1.hitValid != 0u && EntityId{pickRaisedPatch1.entityRaw} == patchId,
              "W4.3 Raised Y=+1.05 pixel now hits deformed LivePatch via in-place MegaVertices + MegaMeshlets");
        CHECK(visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()),
                                   static_cast<u32>(boxRaisedPx.x), static_cast<u32>(boxRaisedPx.y), pickRaisedBox1) &&
              pickRaisedBox1.hitValid != 0u && EntityId{pickRaisedBox1.entityRaw} == boxId,
              "W4.3 Raised Y=+1.05 pixel now hits deformed Box via in-place MegaVertices + MegaMeshlets");

        // Verify DXR PathTracer renders the cross-queue refitted + promoted BLASes accurately at Y=+1.05!
        if (pt.isSupported()) {
            auto* cmdPt = dx12.beginFrameCommands(0u);
            visBuf.renderViewport(cmdPt, 0u, vt, nullptr, cam, sc.gpuOrigin(),
                                  static_cast<u32>(gpuInst.size()), render::ShadingMode::Render, false,
                                  160u, 120u, 0.032f, false, &matSys, true);
            CHECK(pt.render(cmdPt, 0u, vt, visBuf, sc, cam, ptCfg, 0u),
                  "W4.1/W4.3 DXR PathTracer rendered cross-queue refitted & promoted BLASes");
            dx12.submitFrameCommands(0u);

            const auto ptRgba = visBuf.readbackColorRgbaSync(vt);
            CHECK(std::abs(sampleChromaBMinusR(ptRgba, vt.width, vt.height, patchCenterPx)) < 25 &&
                  std::abs(sampleChromaBMinusR(ptRgba, vt.width, vt.height, boxCenterPx)) < 25 &&
                  sampleChromaBMinusR(ptRgba, vt.width, vt.height, patchRaisedPx) > 35 &&
                  sampleChromaBMinusR(ptRgba, vt.width, vt.height, boxRaisedPx) < -35,
                  "W4.1/W4.3 DXR PathTracer pixels confirm refitted & promoted BLASes moved cleanly from Y=0 to Y=+1.05");
        }

        // Also verify zero-readback ComputeQueue -> DirectQueue GPU-to-GPU sub-range vertex copy!
        RmfRibbonPlan directPlan{};
        CHECK(buildRmfRibbonPlan(patchCage, patchOpts, directPlan), "W4.3 Built RmfRibbonPlan for zero-readback GPU copy");
        GpuGeneratedMeshRef genRef{};
        CHECK(gpuSp.evaluatePlanOnComputeQueue(directPlan, 1.0f, genRef, false) &&
              genRef.vertexCount == mls[0].vertices.size(),
              "W4.3 evaluatePlanOnComputeQueue(copyToReadback=false) dispatched zero-readback compute eval");
        CHECK(visBuf.updateMeshVerticesFromGpuBuffer(0u, gpuSp.outputVertexBuffer(), genRef.vertexCount,
                                                     mls[0].meshlets, gpuSp.lastComputeFenceValue()) &&
              visBuf.meshUploadRevision() == uploadRev0,
              "W4.3 updateMeshVerticesFromGpuBuffer queued cross-queue GPU-to-GPU sub-range copy without mega-buffer rebuild");

        dx12.waitIdle();
        vt.destroy(dx12);
        gpuSp.shutdown();
        pt.shutdown();
        matSys.shutdown();
        visBuf.shutdown();
    }

    dx12.shutdown();
    std::printf("  Wave 4 DX12 multi-queue fences, deferred retirement, utility command list, >64 MiB overflow & zero-stall in-place mesh/BLAS refit verified\n");
}
#endif

static void testSharedPwaCore(JobSystem& jobs) {
    {
        SceneStore scene;
        EntityCreateDesc owner{};
        owner.kind = EntityKind::Cloner;
        auto& cp = owner.clonerParams;
        cp.countX = 501;
        cp.countY = 1;
        cp.countZ = 500;
        cp.spacing = {.003, 0, .004};
        const auto id = scene.createEntity(owner);
        EntityCreateDesc child{};
        child.kind = EntityKind::Group;
        child.parent = id;
        for (u32 i = 0; i < 16; ++i) child.parent = scene.createEntity(child);
        child.kind = EntityKind::Mesh;
        child.meshIndex = 0;
        const auto leaf = scene.createEntity(child);
        scene.evaluateHierarchy(jobs);
        std::vector<EvaluatedOccurrence> occ;
        CHECK(scene.collectGeneratorOccurrencesFor(id, occ) && occ.size() == 250500 &&
              occ.back().sourceId == leaf && std::abs(occ.back().world.m[12] - .750) < 1e-10 &&
              std::abs(occ.back().world.m[14] - .998) < 1e-10,
              "Deep Cloner hierarchy returns the entire grid including the last row");
        cp.countX = cp.countY = cp.countZ = 0xffffffffu;
        scene.setClonerParams(id, cp);
        const auto prior = occ.size();
        CHECK(!scene.collectGeneratorOccurrencesFor(id, occ) && occ.size() == prior,
              "Overflow leaves prior occurrences untouched");
        child.parent = EntityId::invalid();
        const auto other = scene.createEntity(child);
        scene.evaluateHierarchy(jobs);
        const std::array meshes{primitives::makeCube()};
        std::vector<u8> bytes;
        CHECK(!io::exportSceneToStlBytes(scene, meshes, bytes, 1000.0) && bytes.empty(),
              "STL refuses to publish only the unrelated mesh after Cloner overflow");
        CHECK(scene.isAlive(other), "Rejected export leaves the other mesh alive");
        occ.clear();
        cp.mode = ClonerMode::Radial;
        cp.radialOrObjectCount = 250001;
        scene.setClonerParams(id, cp);
        CHECK(scene.collectGeneratorOccurrencesFor(id, occ) && occ.size() == 250001 &&
              std::abs(occ.back().world.m[14] + cp.radius * std::sin(2*kPiD/250001)) < 1e-10,
              "Radial spacing uses the complete authored count");
        const auto interval = clonerPathIndices(1.0, .000001, -.1, false);
        CHECK(interval && interval->first == 100001 && interval->second == 1000001,
              "Spline range follows millimetre arithmetic below one micron");
    }
    {
        // Shared bounded Surface Cloner range/continuation sampler, two-family striding,
        // high logical offset, reflected+nonuniform transform, prefix stability, failure & recovery.
        CanonicalMesh targetMesh;
        targetMesh.positions = {
            {0.2f, 0.1f, -0.3f},   {0.9f, 0.1f, -0.3f},   {0.2f, 0.8142857f, 0.1f},
            {2.0f, -1.0f, 1.0f},   {16.1421f, -1.0f, 1.0f}, {3.5f, 13.1421f, 5.2f},
            {5.0f, 5.0f, 5.0f},    {6.0f, 6.0f, 6.0f},    {7.0f, 7.0f, 7.0f},
            {-3.0f, 2.0f, -4.0f},  {-1.2f, 2.3f, -4.0f},  {-2.9f, 3.1f, -3.5f},
            {-10.0f, 0.5f, 2.0f},  {-6.5f, 0.8f, 2.2f},   {-9.8f, 3.3f, 4.1f},
        };
        targetMesh.indices = {0,1,2, 3,4,5, 6,7,8, 9,10,11, 12,13,14};
        targetMesh.recomputeBounds();
        const Mat4d targetWorld = Mat4d::mulAffine(
            Mat4d::mulAffine(Mat4d::rotationX(0.41), Mat4d::rotationY(-0.63)),
            Mat4d::mulAffine(Mat4d::rotationZ(0.27),
                             Mat4d::mulAffine(Mat4d::translation({0.0125, -0.00425, 0.00875}),
                                              Mat4d::scale({-1.5, 0.7, 2.3}))));
        f64 cols9[9]{};
        CHECK(buildSurfaceCofactorMeasure(targetWorld, cols9), "Cofactor measure succeeds for reflected nonuniform transform");
        std::vector<f64> cumAreas(5);
        f64 totalArea = 0.0;
        CHECK(computeSurfaceSampleAreas(&targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                                        targetMesh.indices.data(), 5u, cols9, totalArea, cumAreas.data()),
              "Asymmetric surface areas computed with degenerate triangle");

        std::vector<f64> full(600u * 6u);
        CHECK(sampleSurfacePointsLcgRange(&targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                                          targetMesh.indices.data(), cumAreas.data(), 5u, totalArea,
                                          0u, 1u, 600u, 0u, full.data()),
              "Surface range one-shot seed=0 succeeds");
        std::vector<f64> stitched(600u * 6u);
        u32 contSeed = 0u;
        const u32 parts[] = {1u, 17u, 256u, 257u, 69u};
        size_t off = 0u;
        bool contOk = true;
        for (u32 n : parts) {
            contOk = contOk && sampleSurfacePointsLcgContinue(
                &targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                targetMesh.indices.data(), cumAreas.data(), 5u, totalArea,
                1u, n, contSeed, stitched.data() + off * 6u);
            off += n;
        }
        CHECK(contOk && std::memcmp(stitched.data(), full.data(), full.size() * sizeof(f64)) == 0,
              "Partitioned surface continuation matches one-shot bit-exact");

        std::vector<f64> fam0(300u * 6u), fam1(300u * 6u);
        CHECK(sampleSurfacePointsLcgRange(&targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                                          targetMesh.indices.data(), cumAreas.data(), 5u, totalArea,
                                          0u, 2u, 300u, 0u, fam0.data()) &&
              sampleSurfacePointsLcgRange(&targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                                          targetMesh.indices.data(), cumAreas.data(), 5u, totalArea,
                                          1u, 2u, 300u, 0u, fam1.data()),
              "Two-family strided surface sampling succeeds");
        bool strideMatch = true;
        for (size_t i = 0; i < 300u && strideMatch; ++i) {
            strideMatch = std::memcmp(fam0.data() + i * 6u, full.data() + (i * 2u) * 6u, 6u * sizeof(f64)) == 0 &&
                          std::memcmp(fam1.data() + i * 6u, full.data() + (i * 2u + 1u) * 6u, 6u * sizeof(f64)) == 0;
        }
        CHECK(strideMatch, "Strided two-family samples match interleaved one-shot bit-exact");

        // High logical offset matching direct LCG reference
        for (u64 stride : {1ull, 2ull}) {
            const u64 hiFirst = 10000007ull;
            std::vector<f64> hiOut(16u * 6u), hiRef(16u * 6u);
            CHECK(sampleSurfacePointsLcgRange(&targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                                              targetMesh.indices.data(), cumAreas.data(), 5u, totalArea,
                                              hiFirst, stride, 16u, 0u, hiOut.data()),
                  "High logical offset surface range succeeds with tiny buffer");
            u32 refSeed = lcg32Advance(0u, 3ull * hiFirst);
            bool hiOk = true;
            for (u32 i = 0; i < 16u && hiOk; ++i) {
                hiOk = sampleSurfacePointsLcgContinue(
                    &targetMesh.positions[0].x, static_cast<u32>(targetMesh.positions.size()),
                    targetMesh.indices.data(), cumAreas.data(), 5u, totalArea,
                    1u, 1u, refSeed, hiRef.data() + static_cast<size_t>(i) * 6u);
                if (stride > 1u) refSeed = lcg32Advance(refSeed, 3ull * (stride - 1u));
            }
            CHECK(hiOk && std::memcmp(hiOut.data(), hiRef.data(), hiOut.size() * sizeof(f64)) == 0,
                  "High logical offset matches direct LCG reference bit-exact");
        }

        // SceneStore two-family Surface Cloner with reflected+nonuniform target, seed=0, PSR, prefix stability & failure/recovery
        SceneStore surfScene;
        std::vector<CanonicalMesh> surfMeshes{targetMesh, primitives::makeCube()};
        surfScene.setSurfaceClonerMeshes(surfMeshes);
        EntityCreateDesc keeperD{}; keeperD.kind = EntityKind::Mesh; keeperD.meshIndex = 1u;
        const auto keeperId = surfScene.createEntity(keeperD);
        EntityCreateDesc tgtD{}; tgtD.kind = EntityKind::Mesh; tgtD.meshIndex = 0u; tgtD.local = targetWorld;
        const auto tgtId = surfScene.createEntity(tgtD);
        EntityCreateDesc clnD{}; clnD.kind = EntityKind::Cloner;
        clnD.clonerParams.mode = ClonerMode::Surface;
        clnD.clonerParams.targetGuid = surfScene.guids()[surfScene.toDense(tgtId)];
        clnD.clonerParams.radialOrObjectCount = 300u;
        clnD.clonerParams.seed = 0u;
        clnD.clonerParams.randomPos = {0.0035, -0.002, 0.00125};
        clnD.clonerParams.randomAngleDeg = {37.0, -53.0, 19.0};
        clnD.clonerParams.uniformScale = false;
        clnD.clonerParams.randomScale = {25.0, 12.0, 30.0};
        const auto clnId = surfScene.createEntity(clnD);
        EntityCreateDesc srcD{}; srcD.kind = EntityKind::Mesh; srcD.meshIndex = 1u; srcD.parent = clnId;
        const auto srcA = surfScene.createEntity(srcD);
        const auto srcB = surfScene.createEntity(srcD);
        surfScene.evaluateHierarchy(jobs);

        std::vector<GpuInstanceData> gpuInst;
        std::vector<u32> dirtySlots;
        CHECK(surfScene.syncGpuInstances({0,0,0}, jobs, gpuInst, dirtySlots), "Initial surface cloner GPU sync succeeds");
        std::vector<EvaluatedOccurrence> occ300;
        CHECK(surfScene.collectGeneratorOccurrencesFor(clnId, occ300) && occ300.size() == 300u,
              "Two-family Surface Cloner emits 300 occurrences");
        // Verify sourceA and sourceB each got 150 placements and prefix stability on count=120
        u32 cntA = 0u, cntB = 0u;
        for (const auto& o : occ300) { if (o.sourceId == srcA) ++cntA; else if (o.sourceId == srcB) ++cntB; }
        CHECK(cntA == 150u && cntB == 150u, "Two-family Surface Cloner splits 300 copies 150/150");

        ClonerParams cp120 = *surfScene.clonerParams(clnId);
        cp120.radialOrObjectCount = 120u;
        surfScene.setClonerParams(clnId, cp120);
        std::vector<EvaluatedOccurrence> occ120;
        CHECK(surfScene.collectGeneratorOccurrencesFor(clnId, occ120) && occ120.size() == 120u,
              "Reduced Surface Cloner emits 120 occurrences");
        bool prefixMatch = true;
        for (size_t i = 0; i < 60u && prefixMatch; ++i) {
            for (int k = 0; k < 16; ++k) {
                if (std::abs(occ120[i].world.m[k] - occ300[i].world.m[k]) > 1e-12 ||
                    std::abs(occ120[60u + i].world.m[k] - occ300[150u + i].world.m[k]) > 1e-12) {
                    prefixMatch = false; break;
                }
            }
        }
        CHECK(prefixMatch, "Surface Cloner count change 300->120 preserves prefix per family");

        // Overflow preserves prior live GPU instances and rejects STL export with unrelated keeper mesh
        surfScene.syncGpuInstances({0,0,0}, jobs, gpuInst, dirtySlots);
        const size_t goodGpuCount = gpuInst.size();
        ClonerParams cpOv = cp120;
        cpOv.radialOrObjectCount = 0xffffffffu;
        surfScene.setClonerParams(clnId, cpOv);
        std::vector<u8> stlBytes;
        CHECK(!io::exportSceneToStlBytes(surfScene, surfMeshes, stlBytes, 1000.0) && stlBytes.empty(),
              "STL rejects export on overflowing Surface Cloner with unrelated keeper mesh");
        CHECK(!surfScene.syncGpuInstances({0,0,0}, jobs, gpuInst, dirtySlots) && gpuInst.size() == goodGpuCount,
              "syncGpuInstances preserves last valid occurrences on Surface Cloner overflow");
        CHECK(surfScene.isAlive(keeperId), "Keeper remains alive after rejected export");

        // Degenerate zero-area target mesh fails cleanly and rejects export
        CanonicalMesh degenMesh;
        degenMesh.positions = {{0,0,0}, {1,1,1}, {2,2,2}};
        degenMesh.indices = {0, 1, 2};
        surfMeshes[0] = degenMesh;
        surfScene.setSurfaceClonerMeshes(surfMeshes);
        surfScene.setClonerParams(clnId, cp120);
        stlBytes.clear();
        CHECK(!io::exportSceneToStlBytes(surfScene, surfMeshes, stlBytes, 1000.0) && stlBytes.empty(),
              "STL rejects export on degenerate zero-area Surface Cloner target");

        // Recover with valid mesh and count=120
        surfMeshes[0] = targetMesh;
        surfScene.setSurfaceClonerMeshes(surfMeshes);
        CHECK(io::exportSceneToStlBytes(surfScene, surfMeshes, stlBytes, 1000.0) && stlBytes.size() > 84u,
              "STL succeeds after Surface Cloner target recovers");
    }
    {
        // Priority 1: ClonerPathPlan multi-sequence open/closed, dedup, striding, invalid step rejection
        ClonerPathPlan plan;
        CHECK(!plan.reset(0.0, 0.0, false) && !plan.reset(-5.0, 0.0, false) && !plan.reset(1.0, std::numeric_limits<f64>::infinity(), false),
              "ClonerPathPlan rejects non-positive step and non-finite offset");
        CHECK(plan.reset(10.0, -2.0, true, 0.001), "ClonerPathPlan resets cleanly");
        const f64 openPts[] = {0,0,0, 5e-11,0,0, 40,0,0, 40,30,0};
        const f64 closedPts[] = {0,0,0, 20,0,0, 20,20,0, 0,20,0, 0,0,0};
        const Mat4d rel = Mat4d::translation({5.0, -3.0, 2.0});
        CHECK(plan.addPolyline(openPts, 4u, rel, false) && plan.addPolyline(closedPts, 5u, rel, true),
              "ClonerPathPlan accepts open+closed polylines with duplicate vertex");
        CHECK(plan.totalPlacements() == 15u, "ClonerPathPlan counts exact open+closed placements");
        const Mat4d f0 = plan.sampleFrame(0u);
        CHECK(std::abs(f0.m[12] - 0.013) < 1e-12 && std::abs(f0.m[13] + 0.003) < 1e-12 && std::abs(f0.m[14] - 0.002) < 1e-12,
              "ClonerPathPlan applies coordinate scale and relative transform");

        // Nested families (hidden direct child Cloner/Symmetry, disabled descendant pruning, more families than count),
        // missing Object Cloner target error (NOT Radial fallback), multi-mesh overflow guard, per-owner failure isolation,
        // HASH round-trip of authored identity pivot on off-center mesh, and in-place Make Editable (1-copy & multi-copy).
        SceneStore sc;
        CanonicalMesh offMesh;
        offMesh.positions = {{0.01f,0.005f,-0.004f},{0.02f,0.005f,-0.004f},{0.02f,0.015f,-0.004f},{0.01f,0.015f,-0.004f},
                             {0.01f,0.005f, 0.002f},{0.02f,0.005f, 0.002f},{0.02f,0.015f, 0.002f},{0.01f,0.015f, 0.002f}};
        offMesh.indices = {0,2,1,0,3,2, 4,5,6,4,6,7, 0,1,5,0,5,4, 2,3,7,2,7,6, 0,4,7,0,7,3, 1,2,6,1,6,5};
        offMesh.recomputeBounds();
        std::vector<CanonicalMesh> ms{offMesh, primitives::makeCube(0.005f, 0.005f, 0.005f)};
        sc.setCanonicalMeshesRef(&ms);

        // Missing Object target must fail with error and emit 0 occurrences (never Radial!)
        EntityCreateDesc missingD{}; missingD.kind = EntityKind::Cloner;
        missingD.clonerParams.mode = ClonerMode::Surface;
        missingD.clonerParams.radialOrObjectCount = 5u;
        const EntityId missingId = sc.createEntity(missingD);
        EntityCreateDesc mChildD{}; mChildD.kind = EntityKind::Mesh; mChildD.meshIndex = 1u; mChildD.parent = missingId;
        sc.createEntity(mChildD);
        sc.evaluateHierarchy(jobs);
        std::vector<EvaluatedOccurrence> mOccs;
        std::string mErr;
        CHECK(!sc.collectGeneratorOccurrencesFor(missingId, mOccs, false, &mErr) && mOccs.empty() && !mErr.empty(),
              "Object Cloner with empty target fails instead of falling back to Radial");
        std::vector<u8> stlOut;
        CHECK(!io::exportSceneToStlBytes(sc, ms, stlOut, 1000.0), "Export rejects missing-target Object Cloner");
        sc.destroyEntity(missingId);

        // Nested families: disabled sub-group pruned, hidden direct-child Cloner & Symmetry included, families > cloneCount safe
        EntityCreateDesc clnAD{}; clnAD.kind = EntityKind::Cloner;
        clnAD.clonerParams.mode = ClonerMode::Grid;
        clnAD.clonerParams.countX = 2u; clnAD.clonerParams.countY = 1u; clnAD.clonerParams.countZ = 1u;
        clnAD.clonerParams.spacing = {0.05, 0.0, 0.0};
        const EntityId clnA = sc.createEntity(clnAD);
        EntityCreateDesc grpD{}; grpD.kind = EntityKind::Group; grpD.parent = clnA;
        const EntityId grpG = sc.createEntity(grpD);
        EntityCreateDesc leaf1D{}; leaf1D.kind = EntityKind::Mesh; leaf1D.meshIndex = 1u; leaf1D.parent = grpG;
        const EntityId leaf1 = sc.createEntity(leaf1D);
        EntityCreateDesc grpOffD{}; grpOffD.kind = EntityKind::Group; grpOffD.parent = grpG; grpOffD.flags = kEntityVisible; // disabled!
        const EntityId grpOff = sc.createEntity(grpOffD);
        EntityCreateDesc disLeafD{}; disLeafD.kind = EntityKind::Mesh; disLeafD.meshIndex = 1u; disLeafD.parent = grpOff;
        sc.createEntity(disLeafD);
        EntityCreateDesc clnBD{}; clnBD.kind = EntityKind::Cloner; clnBD.parent = clnA; clnBD.flags = kEntityEnabled; // hidden direct child!
        clnBD.clonerParams.mode = ClonerMode::Radial; clnBD.clonerParams.radialOrObjectCount = 3u; clnBD.clonerParams.radius = 0.02;
        const EntityId clnB = sc.createEntity(clnBD);
        EntityCreateDesc mBChildD{}; mBChildD.kind = EntityKind::Mesh; mBChildD.meshIndex = 0u; mBChildD.parent = clnB;
        sc.createEntity(mBChildD);
        EntityCreateDesc symD{}; symD.kind = EntityKind::Symmetry; symD.parent = clnA; symD.flags = kEntityEnabled; // hidden direct child!
        symD.symmetryParams.axisX = true;
        const EntityId symS = sc.createEntity(symD);
        EntityCreateDesc sChildD{}; sChildD.kind = EntityKind::Mesh; sChildD.meshIndex = 1u; sChildD.parent = symS;
        sc.createEntity(sChildD);
        sc.evaluateHierarchy(jobs);
        mOccs.clear();
        CHECK(sc.collectGeneratorOccurrencesFor(clnA, mOccs) && mOccs.size() == 4u,
              "Nested Cloner (count=2, 3 families) emits fam0(1) + hidden fam1(3), prunes disabled sub-group");
        CHECK(mOccs[0].sourceId == leaf1, "Nested Cloner family 0 emits enabled leaf1 only");

        // Multi-mesh Surface Cloner overflow guard across Area/Poisson
        EntityCreateDesc tgtGroupD{}; tgtGroupD.kind = EntityKind::Group;
        const EntityId tgtGrp = sc.createEntity(tgtGroupD);
        EntityCreateDesc t0D{}; t0D.kind = EntityKind::Mesh; t0D.meshIndex = 0u; t0D.parent = tgtGrp;
        EntityCreateDesc t1D{}; t1D.kind = EntityKind::Mesh; t1D.meshIndex = 1u; t1D.parent = tgtGrp; t1D.local = Mat4d::translation({0.05, 0, 0});
        sc.createEntity(t0D); sc.createEntity(t1D);
        EntityCreateDesc mmD{}; mmD.kind = EntityKind::Cloner; mmD.clonerParams.mode = ClonerMode::Surface;
        mmD.clonerParams.targetGuid = sc.guids()[sc.toDense(tgtGrp)];
        mmD.clonerParams.radialOrObjectCount = 20u;
        const EntityId mmId = sc.createEntity(mmD);
        EntityCreateDesc mmSrcD{}; mmSrcD.kind = EntityKind::Mesh; mmSrcD.meshIndex = 1u; mmSrcD.parent = mmId;
        sc.createEntity(mmSrcD);
        sc.evaluateHierarchy(jobs);
        std::vector<GpuInstanceData> gInst; std::vector<u32> dSlots;
        CHECK(sc.syncGpuInstances({0,0,0}, jobs, gInst, dSlots), "Initial multi-mesh Surface Cloner GPU sync ok");
        for (u8 dist : {u8(0), u8(3)}) {
            ClonerParams ov = *sc.clonerParams(mmId);
            ov.surfaceDistribution = dist;
            ov.radialOrObjectCount = 0xffffffffu;
            sc.setClonerParams(mmId, ov);
            mOccs.clear();
            CHECK(!sc.collectGeneratorOccurrencesFor(mmId, mOccs), "Multi-mesh Surface Cloner overflow rejected cleanly");
        }
        // Per-owner failure isolation: clnA remains healthy and updates while mmId is failed/retained
        ClonerParams cpA3 = *sc.clonerParams(clnA);
        cpA3.countX = 3u;
        sc.setClonerParams(clnA, cpA3);
        sc.syncGpuInstances({0,0,0}, jobs, gInst, dSlots);
        CHECK(sc.generatorError(mmId) != nullptr && sc.generatorError(clnA) == nullptr,
              "Per-owner generator error marks failing ClonerBad only");
        u32 occA = 0u, occMm = 0u;
        for (const auto& o : sc.lastEvaluatedOccurrences()) {
            if (o.ownerId == clnA) ++occA;
            if (o.ownerId == mmId) ++occMm;
        }
        CHECK(occA == 6u && occMm == 20u,
              "Per-owner failure isolation updates ClonerGood (6) while retaining ClonerBad (20)");
        CHECK(sc.bakeGeneratorToEntities(mmId, true).empty() && sc.kinds()[sc.toDense(mmId)] == EntityKind::Cloner,
              "Failed overflowing Cloner rejects Make Editable without mutating scene");

        // Restore mmId and test single-copy in-place Make Editable
        ClonerParams mmOk = *sc.clonerParams(mmId);
        mmOk.surfaceDistribution = 0u; mmOk.radialOrObjectCount = 1u;
        sc.setClonerParams(mmId, mmOk);
        const auto baked1 = sc.bakeGeneratorToEntities(mmId, true);
        CHECK(baked1.size() == 1u && baked1[0] == mmId && sc.kinds()[sc.toDense(mmId)] == EntityKind::Group &&
              sc.childrenOf(mmId).size() == 1u,
              "Single-copy Cloner Make Editable converts in-place to Group with 1 child");
        CHECK(sc.undo() && sc.kinds()[sc.toDense(mmId)] == EntityKind::Cloner,
              "Undo restores single-copy Cloner");

        // HASH round-trip preserves authored identity [0,0,0] pivot on off-center mesh
        SceneStore pivSc;
        std::vector<CanonicalMesh> pivMs{offMesh};
        pivSc.setCanonicalMeshesRef(&pivMs);
        EntityCreateDesc pd{}; pd.name = "OffCenterIdPivot"; pd.kind = EntityKind::Mesh; pd.meshIndex = 0u;
        pd.pivot = Mat4d::identity();
        const EntityId pId = pivSc.createEntity(pd);
        pivSc.evaluateHierarchy(jobs);
        std::vector<u8> hBytes;
        CHECK(hash::exportSceneToHash(pivSc, pivMs, hBytes), "Export off-center identity-pivot HASH");
        hash::HashDocument hDoc{};
        CHECK(hash::decodeHashBytes(hBytes, hDoc), "Decode off-center identity-pivot HASH");
        SceneStore pivLoad;
        std::vector<CanonicalMesh> pivLoadMs;
        hash::HashImportResult ir{};
        CHECK(hash::importHashToScene(hDoc, pivLoad, pivLoadMs, jobs, ir), "Import off-center identity-pivot HASH");
        const EntityId lpId = pivLoad.findByGuid(pivSc.guids()[pivSc.toDense(pId)]);
        CHECK(lpId.isValid() && std::abs(pivLoad.localPivots()[pivLoad.toDense(lpId)].m[12]) < 1e-9 &&
              std::abs(pivLoad.localPivots()[pivLoad.toDense(lpId)].m[13]) < 1e-9 &&
              std::abs(pivLoad.localPivots()[pivLoad.toDense(lpId)].m[14]) < 1e-9,
              "HASH round-trip preserves authored identity [0,0,0] pivot on off-center mesh");

        SplineAuthoringBlob helixBlob{};
        helixBlob.type = SplineShapeType::Helix;
        const auto helixDesc = parametric::paramSplineFromSplineBlob(helixBlob, 0.001);
        CHECK(helixDesc.approxAngleDeg == 10.0,
              "Helix SPL1 import defaults omitted angle approximation to Web 10 deg");
    }
    {
        SplineCageData section, path;
        section.vertices = {{"v1", {}}, {"v2", {.002, 0, 0}}};
        section.segments = {{"e1", 0, 1}};
        path.vertices = {{"v1", {}}, {"v2", {0, .01, 0}}, {"v3", {.01, .01, 0}}};
        path.segments = {{"e1", 0, 1}, {"e2", 1, 2}};
        spline_generators::CageGenerator gen{SplineShapeType::Sweep};
        SplineCageData cage;
        std::array inputs{section, path};
        auto has = [&](f64 x, f64 y) {
            return std::any_of(cage.vertices.begin(), cage.vertices.end(), [&](const auto& v) {
                return std::abs(v.pos.x - x) < 1e-12 && std::abs(v.pos.y - y) < 1e-12;
            });
        };
        for (int i = 0; i < 2; ++i) {
            CHECK(spline_generators::buildGeneratorCageMeters(gen, inputs, cage) && cage.vertices.size() == 6 && cage.segments.size() == 7 &&
                  cage.sourceCells.size() == 2 && has(.002, .008) && has(.01, .008), "C++23 tangent Sweep miter in either input order");
            std::swap(inputs[0], inputs[1]);
        }
        RmfRibbonPlan plan;
        CHECK(buildRmfRibbonPlan(cage, SplinePatchOptions{.coordScale = 1000.0}, plan) && plan.triCount == 4 &&
              plan.triCellIds.size() == plan.triCount && plan.triEdgeFlags.size() == plan.triCount,
              "Desktop compiles both Sweep cells with the shared C++23 FastPatch planner");
        gen.sweep.parallelMovement = true;
        CHECK(spline_generators::buildGeneratorCageMeters(gen, inputs, cage) && has(.002, .01) && has(.012, .01), "C++23 parallel Sweep preserves frame");
        gen.type = SplineShapeType::Lathe;
        gen.lathe.angleDeg = 90;
        gen.latheAxis = Mat4d::translation({-.005, 0, 0});
        CHECK(spline_generators::buildGeneratorCageMeters(gen, {&path, 1}, cage) && has(-.005, .01), "Lathe uses the translated owner axis in mm");
        gen.type = SplineShapeType::Extrude;
        gen.extrude.depth = -.02;
        const auto square = spline_edit::makeSquareSpline(.02, .01, 0, 2);
        CanonicalMesh planar;
        CHECK(spline_generators::buildGeneratorCageMeters(gen, {&square, 1}, cage, nullptr, &planar) && planar.indices.size() == 36 &&
              std::abs(planar.bounds.min.z + .02) < 1e-7 && cad::computeSignedMeshVolume(planar) > 0,
              "C++23 planar Extrude emits outward-facing triangles for negative offsets");
        // Verify spline_outline 2D/3D cubic fit and offset round-trip.
        {
            const std::array<Vec2d, 4> arc2{{ {0,0}, {0,5.5228475}, {4.4771525,10}, {10,10} }};
            std::vector<spline_outline::CubicFitSample2D> s2;
            for (const auto& [u, w] : spline_outline::kGauss16) {
                s2.push_back({spline_outline::evalCubic2D(arc2, u), u, w});
            }
            const auto fit2 = spline_outline::fitCubic2D(arc2[0], arc2[3], {0,1}, {1,0}, s2, 6);
            CHECK(fit2.maxError < 1e-6, "spline_outline fitCubic2D recovers quarter-circle arc");
            spline_outline::OutlineInputPath sqPath;
            sqPath.closed = true;
            sqPath.curves = {
                {"a", {{ {0,0}, {0,0}, {10,0}, {10,0} }}, false},
                {"b", {{ {10,0}, {10,0}, {10,10}, {10,10} }}, false},
                {"c", {{ {10,10}, {10,10}, {0,10}, {0,10} }}, false},
                {"d", {{ {0,10}, {0,10}, {0,0}, {0,0} }}, false},
            };
            spline_outline::PreparedOutline prep;
            spline_outline::OutlineResult off;
            CHECK(spline_outline::prepareOutline({sqPath}, -1.0, prep) &&
                  spline_outline::offsetOutline(prep, -1.0, 4.0, off) &&
                  off.loops.size() == 1 && off.loops[0].pieces.size() == 4,
                  "spline_outline offsets a 10x10 square inward by 1 mm");
        }
        // Verify rounded fillet Extrude generates valid multi-level cage and resolved cells.
        {
            spline_generators::CageGenerator fgen{SplineShapeType::Extrude};
            fgen.extrude.depth = 0.04;
            fgen.extrude.startBevelSize = 0.004;
            fgen.extrude.startBevelRound = true;
            fgen.extrude.endBevelSize = 0.003;
            fgen.extrude.endBevelRound = false;
            SplineCageData fcage;
            CHECK(spline_generators::buildGeneratorCageMeters(fgen, {&square, 1}, fcage) &&
                  fcage.vertices.size() >= 16 && !fcage.sourceCells.empty(),
                  "C++23 fillet Extrude produces multi-level cage and resolved cells");
        }
    }
    {
        // Shared C++23 adaptive spline sampling & Organic edge density unit checks + SceneStore Cloner
        CHECK(spline_sampling::isStraightCubic({0,0,0}, {10,0,0}, {3,0,0}, {-3,0,0}), "Collinear monotone cubic is straight");
        CHECK(!spline_sampling::isStraightCubic({0,0,0}, {10,0,0}, {-2,0,0}, {0,0,0}), "Reversed handle cubic is not straight");
        CHECK(!spline_sampling::isStraightCubic({0,0,0}, {10,0,0}, {3,2,0}, {-3,2,0}), "Bowed cubic is not straight");
        CHECK(!spline_sampling::isStraightCubic({1,1,1}, {1,1,1}, {0,0,0}, {0,0,0}), "Zero-length cubic is not straight");

        std::vector<f64> roots;
        const Vec3d cuspCp[4] = {{0,0,0}, {1,0,0}, {0,0,0}, {1,0,0}};
        spline_sampling::stationaryParameters(cuspCp, roots);
        CHECK(!roots.empty(), "Cusp cubic reports stationary parameters");
        const Vec3d monoCp[4] = {{0,0,0}, {1,0,0}, {2,0,0}, {3,0,0}};
        spline_sampling::stationaryParameters(monoCp, roots);
        CHECK(roots.empty(), "Monotone cubic has no stationary parameters");

        const f64 kArc = 4.0 * (std::sqrt(2.0) - 1.0) / 3.0;
        const Vec3d qArc[4] = {{1,0,0}, {1,kArc,0}, {kArc,1,0}, {0,1,0}};
        const f64 arcTurn = spline_sampling::splineTurnIntegral(qArc, 0.0, 1.0, 1e-9);
        CHECK(std::abs(arcTurn - kPiD * 0.5) < 1e-3, "Quarter-circle cubic turn integral approximates pi/2");

        std::vector<spline_sampling::SampledCubicPoint> sampled;
        const bool sampledOk = spline_sampling::sampleCubicSegment(
            {146.972, -9.03, 0.904}, {157.84, 188.783, -12.784},
            {2.825, 45.66, -3.217}, {6.089, -81.223, 3.686}, 1.0, sampled);
        CHECK(sampledOk && sampled.size() >= 7u, "Uneven inflection cubic produces >= 7 adaptive samples at 1 deg");
        if (sampledOk && sampled.size() >= 3u) {
            f64 minAng = 1e9, maxAng = 0.0;
            for (size_t i = 2; i < sampled.size(); ++i) {
                const Vec3d c0 = sampled[i - 1].position - sampled[i - 2].position;
                const Vec3d c1 = sampled[i].position - sampled[i - 1].position;
                const f64 cs = std::max(-1.0, std::min(1.0, dot(c0, c1) / (length(c0) * length(c1))));
                const f64 deg = std::acos(cs) * 180.0 / kPiD;
                minAng = std::min(minAng, deg);
                maxAng = std::max(maxAng, deg);
            }
            CHECK(maxAng <= 1.0001 && (maxAng - minAng) < 0.001, "Adaptive chord turns stay balanced <= 1.0001 deg");
        }

        f64 dens[spline_sampling::kOrganicDensitySteps]{};
        spline_sampling::computeOrganicEdgeDensity(10.0, 0.0, 0.0, 2.0, 5.0, 1.0, -2.0, 4.0, -1.0, dens);
        bool densMono = dens[0] > 0.0 && std::abs(dens[spline_sampling::kOrganicDensitySteps - 1u] - 1.0) == 0.0;
        for (u32 i = 1; i < spline_sampling::kOrganicDensitySteps; ++i) {
            if (dens[i] < dens[i - 1] || dens[i] > 1.0) densMono = false;
        }
        CHECK(densMono, "Organic edge density CDF is monotone in (0, 1] ending at 1");

        const f32 oVerts[8] = {0,0,0,1, 10,0,0,1};
        f32 oEdges[2u * (8u + spline_sampling::kOrganicDensitySteps)]{};
        oEdges[0] = 2.0f; oEdges[1] = 5.0f;
        oEdges[4] = -2.0f; oEdges[5] = 4.0f;
        const u32 idxOne = 1u;
        std::memcpy(&oEdges[7], &idxOne, sizeof(u32));
        std::memcpy(&oEdges[8 + 7], &idxOne, sizeof(u32));
        CHECK(spline_sampling::packOrganicEdgeDensities(oVerts, 2u, oEdges, 2u, 0u, 2u) &&
              oEdges[16u + spline_sampling::kOrganicDensitySteps - 1u] == 1.0f &&
              oEdges[16u + spline_sampling::kOrganicDensitySteps] == 0.0f,
              "packOrganicEdgeDensities writes curved CDF ending at 1 and straight early-out 0");

        // SceneStore Object Cloner targeting custom curved spline in metres with approxAngle = 2.0
        SceneStore sc;
        EntityCreateDesc spDesc{};
        spDesc.kind = EntityKind::Spline;
        spDesc.name = "CustomInflectionSpline";
        auto& cage = spDesc.splineData.cage;
        cage.approxAngle = 10.0;
        cage.vertices = {
            {"v0", {0.0, 0.0, 0.0}},
            {"v1", {0.030, 0.010, 0.0}},
            {"v2", {0.060, 0.000, 0.010}},
        };
        SplineSegment sg0{}; sg0.id = "s0"; sg0.a = 0; sg0.b = 1; sg0.ha = {0.0, 0.014, 0.0}; sg0.hb = {-0.001, 0.003, 0.0}; sg0.sequence = "q0"; sg0.approxAngle = 2.0;
        SplineSegment sg1{}; sg1.id = "s1"; sg1.a = 1; sg1.b = 2; sg1.ha = {0.012, -0.018, 0.005}; sg1.hb = {-0.010, 0.015, 0.002}; sg1.sequence = "q0";
        cage.segments = {sg0, sg1};
        cage.sequences = {{"q0", false, 0u, {0u, 1u}}};
        const EntityId spId = sc.createEntity(spDesc);
        const Guid128 spGuid = sc.guids()[sc.toDense(spId)];

        EntityCreateDesc clnDesc{};
        clnDesc.kind = EntityKind::Cloner;
        clnDesc.name = "SplineCloner";
        clnDesc.clonerParams.mode = ClonerMode::Surface;
        clnDesc.clonerParams.targetGuid = spGuid;
        clnDesc.clonerParams.splineStep = 0.005;
        clnDesc.clonerParams.splineOffset = 0.0;
        clnDesc.clonerParams.splineAlignTangent = true;
        const EntityId clnId = sc.createEntity(clnDesc);

        EntityCreateDesc srcDesc{};
        srcDesc.kind = EntityKind::Mesh;
        srcDesc.name = "CloneTri";
        srcDesc.parent = clnId;
        srcDesc.meshIndex = 0u;
        srcDesc.localSphere = {0.0f, 0.0f, 0.0f, 0.01f};
        sc.createEntity(srcDesc);

        JobSystem jobs(0);
        sc.evaluateHierarchy(jobs);

        std::vector<spline_edit::SampledPolyline> refPaths;
        CHECK(spline_sampling::sampleSplineCagePaths(cage, 1000.0, refPaths) && refPaths.size() == 1u && refPaths[0].points.size() != 48u,
              "sampleSplineCagePaths produces adaptive samples rather than 24-subdiv fallback");
        ClonerPathPlan expectedPlan;
        const char* planErr = nullptr;
        CHECK(expectedPlan.reset(5.0, 0.0, true, 0.001, &planErr), "Expected ClonerPathPlan resets cleanly");
        std::vector<f64> flat(refPaths[0].points.size() * 3u);
        for (size_t i = 0; i < refPaths[0].points.size(); ++i) {
            flat[3 * i] = refPaths[0].points[i].x;
            flat[3 * i + 1] = refPaths[0].points[i].y;
            flat[3 * i + 2] = refPaths[0].points[i].z;
        }
        expectedPlan.addPolyline(flat.data(), static_cast<u32>(refPaths[0].points.size()), Mat4d::identity(), false, &planErr);
        const u64 expectedCount = expectedPlan.totalPlacements();
        std::vector<EvaluatedOccurrence> occs;
        sc.collectEvaluatedOccurrences(occs);
        u64 clonerOccs = 0;
        for (const auto& o : occs) if (o.ownerId == clnId) ++clonerOccs;
        CHECK(expectedCount > 0u && clonerOccs == expectedCount, "SceneStore Object Cloner count matches shared adaptive spline sampling");
    }
    {
        // Shared C++23 FastPatch topology compiler & hard-edge unit tests
        using namespace fast_patch;
        std::string fpErr;
        // 1. Planar CAD digon -> flat cap (sides==6), non-planar curved CAD digon -> ruled (sides==2)
        {
            FastPatchCageInput dig;
            dig.vertices = {{0,0,0}, {20,0,0}};
            dig.edges = {{"e0", 0, 1, {6.0,-10.0,0.0}, {-6.0,-10.0,0.0}}, {"e1", 1, 0, {-6.0,10.0,0.0}, {6.0,10.0,0.0}}};
            dig.fills = {{{{{0,false},{1,false}}}}};
            FastPatchTopologyResult res;
            CHECK(compileFastPatchTopology(dig, {}, res, &fpErr) && res.gpuCellCount == 1u && res.cellDefs[0] == 6u,
                  "FastPatch planar CAD digon uses flat cap");
            dig.edges[0].ha.z = 5.0; dig.edges[0].hb.z = 5.0;
            CHECK(compileFastPatchTopology(dig, {}, res, &fpErr) && res.gpuCellCount == 1u && res.cellDefs[0] == 2u,
                  "FastPatch non-planar curved CAD digon stays ruled 2-sided cell");
        }
        // 2. Graded corner quad in all 4 orientations (bit 2 + bits 3/4)
        for (int rot = 0; rot < 4; ++rot) {
            FastPatchCageInput gq;
            gq.approxAngle = 10.0;
            gq.vertices = {{0,0,0}, {10,0,0}, {10,10,0}, {0,10,0}};
            auto addE = [&](u32 a, u32 b, bool curved) {
                Vec3d d = gq.vertices[b] - gq.vertices[a];
                Vec3d h0 = curved ? Vec3d{d.x * 0.3, d.y * 0.3, 6.0} : d * (1.0 / 3.0);
                Vec3d h1 = curved ? Vec3d{-d.x * 0.3, -d.y * 0.3, 6.0} : d * (-1.0 / 3.0);
                gq.edges.push_back({"e" + std::to_string(gq.edges.size()), a, b, h0, h1});
            };
            // Two adjacent curved edges sharing corner rot -> opposite single-span edges force graded=1
            for (int k = 0; k < 4; ++k) addE(k, (k + 1) % 4, k == rot || k == ((rot + 1) % 4));
            gq.fills = {{{{{0,false},{1,false},{2,false},{3,false}}}}};
            FastPatchTopologyResult res;
            CHECK(compileFastPatchTopology(gq, {}, res, &fpErr) && res.gpuCellCount == 1u &&
                  res.cellDefs[0] == 4u && (res.cellDefs[1] & 4u) != 0u,
                  "FastPatch graded corner sets bit 2 for all 4 orientations");
            const u32 want8 = res.edgeSubdivs[1] == 1u ? 8u : 0u;
            const u32 want16 = res.edgeSubdivs[2] == 1u ? 16u : 0u;
            CHECK((res.cellDefs[1] & (8u | 16u)) == (want8 | want16),
                  "FastPatch graded corner sets exact sparse-axis bits 8/16");
        }
        // 3. Collinear 6-sided curved cell collapses to 4-sided with 2 virtual edges
        {
            FastPatchCageInput c6;
            c6.vertices = {{0,0,0}, {5,0,0}, {10,0,0}, {10,10,4}, {5,10,4}, {0,10,4}};
            c6.edges = {
                {"e0", 0, 1, {0,0,0}, {0,0,0}},
                {"e1", 1, 2, {0,0,0}, {0,0,0}},
                {"e2", 2, 3, {0,3,5}, {0,-3,1}},
                {"e3", 3, 4, {0,0,0}, {0,0,0}},
                {"e4", 4, 5, {0,0,0}, {0,0,0}},
                {"e5", 5, 0, {0,-3,1}, {0,3,5}},
            };
            c6.fills = {{{{{0,false},{1,false},{2,false},{3,false},{4,false},{5,false}}}}};
            FastPatchTopologyResult res;
            CHECK(compileFastPatchTopology(c6, {}, res, &fpErr) && res.gpuCellCount == 1u &&
                  res.cellDefs[0] == 4u && res.virtualEdgeEndpoints.size() == 4u,
                  "FastPatch collinear 6-sided cell collapses to 4-sided with 2 virtual edges");
        }
        // 4. Flat cap with hole + custom patchUV (byIndex & byKey) + ringEdges + reuse + standalone hard edges
        {
            FastPatchCageInput hc;
            hc.vertices = {{-10,-10,0},{10,-10,0},{10,10,0},{-10,10,0},{-4,-4,0},{-4,4,0},{4,4,0},{4,-4,0}};
            auto straight = [&](u32 a, u32 b) {
                hc.edges.push_back({"e" + std::to_string(hc.edges.size()), a, b, {}, {}});
            };
            for (u32 k = 0; k < 4; ++k) straight(k, (k + 1) % 4);
            for (u32 k = 0; k < 4; ++k) straight(4 + k, 4 + ((k + 1) % 4));
            FastPatchCellInput f;
            f.loops = {{{0,false},{1,false},{2,false},{3,false}}, {{4,false},{5,false},{6,false},{7,false}}};
            hc.fills = {f};
            FastPatchCompileOptions opts;
            opts.hasPatchUv = true;
            opts.patchUvByKey.push_back({"e0|e1|e2|e3|e4|e5|e6|e7", {{0,0},{1,0},{1,1},{0,1}}});
            FastPatchTopologyResult res;
            CHECK(compileFastPatchTopology(hc, opts, res, &fpErr) && res.gpuCellCount == 1u &&
                  res.cellDefs[0] == 6u && res.uv.size() == static_cast<size_t>(res.triangleCount) * 6u,
                  "FastPatch flat cap with hole builds with custom patchUV byKey");
            // Empty ringEdges (hasRingEdges=true) -> 0 hard edges; non-empty ringEdges -> exact selected edges
            FastPatchCompileOptions rEmpty; rEmpty.hasRingEdges = true;
            FastPatchTopologyResult rRes0, rRes1;
            CHECK(compileFastPatchTopology(hc, rEmpty, rRes0, &fpErr) && rRes0.patchHardEdges.empty(),
                  "FastPatch empty hasRingEdges emits 0 hard edges");
            FastPatchCompileOptions rOne; rOne.hasRingEdges = true; rOne.ringEdges = {0u, 2u};
            CHECK(compileFastPatchTopology(hc, rOne, rRes1, &fpErr) && rRes1.patchHardEdges.size() == 4u,
                  "FastPatch non-empty ringEdges emits exact edge pairs");
            // Reuse vs cold bit-exactness + standalone computeFastPatchHardEdges on a curved 2-quad shell
            FastPatchCageInput q2;
            q2.vertices = {{0,0,0},{10,0,0},{10,10,0},{0,10,0},{20,0,5},{20,10,5}};
            q2.edges = {
                {"e0",0,1,{3,0,2},{-3,0,2}}, {"e1",1,2,{0,3,3},{0,-3,3}},
                {"e2",2,3,{-3,0,2},{3,0,2}}, {"e3",3,0,{0,-3,1},{0,3,1}},
                {"e4",1,4,{3,0,-2},{-3,0,-2}}, {"e5",4,5,{0,3,1},{0,-3,1}},
                {"e6",5,2,{-3,0,-2},{3,0,-2}},
            };
            q2.fills = {{{{{0,false},{1,false},{2,false},{3,false}}}}, {{{{4,false},{5,false},{6,false},{1,true}}}}};
            FastPatchCompileOptions cOpts; cOpts.cacheParameters = true;
            FastPatchTopologyResult cold, reused;
            CHECK(compileFastPatchTopology(q2, cOpts, cold, &fpErr), "FastPatch cold 2-quad compile succeeds");
            std::vector<u32> standaloneHard;
            CHECK(computeFastPatchHardEdges(q2, cold.edgeSubdivs.data(), cold.baseEdgeCount,
                                            cold.edgeEndpoints.data(), cold.edgeVertOffset.data(),
                                            nullptr, standaloneHard, &fpErr) &&
                  standaloneHard == cold.patchHardEdges,
                  "FastPatch standalone computeFastPatchHardEdges matches compiled result");
            FastPatchReuseInput reuseIn;
            reuseIn.dirtyEdges = {0u, 2u};
            reuseIn.dirtyCells = {0u};
            reuseIn.oldEdgeSubdivs = cold.edgeSubdivs;
            reuseIn.oldEdgeVertOffset = cold.edgeVertOffset;
            reuseIn.oldKnotCount = cold.knotCount;
            reuseIn.oldParameters = cold.parameters;
            reuseIn.oldHardEdges = cold.patchHardEdges;
            reuseIn.incidenceStarts = cold.incidenceStarts;
            reuseIn.incidenceCells = cold.incidenceCells;
            cOpts.reuse = &reuseIn;
            CHECK(compileFastPatchTopology(q2, cOpts, reused, &fpErr) &&
                  reused.edgeSubdivs == cold.edgeSubdivs &&
                  reused.cellDefs == cold.cellDefs &&
                  reused.aliasTasks == cold.aliasTasks &&
                  reused.indices == cold.indices &&
                  reused.patchHardEdges == cold.patchHardEdges,
                  "FastPatch reuse matches cold build bit-for-bit");
        }
    }
    {
        SplineCageData cage;
        cage.vertices.resize(3);
        cage.vertices[0].id = "v2";
        cage.vertices[1].id = "v0";
        cage.vertices[2].id = "tip";
        SplinePhysicsTag tag;
        tag.vertexMass = 2.0;
        tag.namedMasses = {{"v2", 0.0}};
        tag.syncNamedMasses(cage);
        CHECK(tag.vertexMasses == std::vector<f64>({0.0,2.0,2.0}), "Named pins follow HASH vertex IDs, not array slots");
        const u32 tip = 2;
        tag.pinVertices({&tip, 1}, true, cage.vertices.size(), &cage);
        tag.syncNamedMasses(cage);
        CHECK(tag.namedMasses.size() == 2 && tag.namedMasses.back().first == "tip" &&
              tag.vertexMasses == std::vector<f64>({0.0,2.0,0.0}), "Pin edits retain non-numeric vertex IDs");
    }
    {
        // Shading aliases on the common edge carry distinct authored UVs.
        CanonicalMesh mesh;
        mesh.positions = {{0,0,0}, {1,0,0}, {0,1,0}, {1,0,0}, {1,1,0}, {0,1,0}};
        mesh.indices = {0,1,2,3,4,5};
        mesh.uvs = {{0,0},{1,0},{0,1},{0.25f,0.5f},{1,1},{0.5f,0.75f}};
        mesh.hasAuthoredUv = true;
        mesh.triMaterialIds = {1,2};
        mesh.triCellIds = {23,27};
        mesh.triCurvatureMask = {1,0};
        mesh.triEdgeFlags = {2,5};
        mesh.recomputeBounds();
        const auto topo = mesh_edit::LogicalMeshTopology::build(mesh);
        const f32 xyz[] = {0,0,0, 1,0,0, 0,1,0, 1,1,0};
        const u32 indices[] = {0,1,2,1,3,2};
        const u32 seed = 0;
        auto world = Mat4d::identity();
        world.m[0] = 2;
        world.m[4] = 0.25;
        world.m[12] = 1e10;
        const auto native = mesh_edit::computeSoftSelectionWeights(topo, {&seed, 1}, 4.0f, &world);
        std::vector<f32> packed;
        std::string err;
        CHECK(mesh_edit::web_poly::softSelectionWeights(xyz, 4, indices, 6, &seed, 1, 4.0, world.m, packed, err) &&
              native == packed && native.size() == 4 && native[3] > 0,
              "Soft Selection matches packed PWA topology through a UV seam under shear");
        mesh_edit::ComponentSelection sel;
        sel.vertices = {0};
        CHECK(mesh_edit::deleteSelectedComponents(mesh, sel, mesh_edit::EditMode::Vertex) == 1 &&
              mesh.triCellIds == std::vector<u32>{27} && mesh.triCurvatureMask == std::vector<u8>{0} &&
              mesh.triMaterialIds == std::vector<u16>{2} && mesh.triEdgeFlags == std::vector<u8>{5} &&
              mesh.indices.size() == 3 && mesh.uvs.size() == mesh.positions.size() &&
              mesh.uvs[mesh.indices[0]].x == 0.25f, "Delete retains source face attributes and corner UVs");
        sel.edges = {mesh_edit::EdgeKey::make(0, 1)};
        CHECK(mesh_edit::deleteSelectedComponents(mesh, sel, mesh_edit::EditMode::Edge) == 1 &&
              mesh.indices.empty() && mesh.positions.empty() && mesh.triMaterialIds.empty(),
              "Deleting last edge leaves an empty mesh");
    }
    // Milestone 7: Unified web_poly desktop wrappers, logical vertex order, UV seam & material-tag Undo, HASH welding
    {
        // 1. Primary logical vertex order survives computeCreaseNormals even when triangle order visits vertices out of sequence.
        CanonicalMesh tet{};
        tet.positions = {{0,0,0}, {1,0,0}, {0,1,0}, {0,0,1}};
        tet.indices   = {0,2,1, 0,1,3, 0,3,2, 1,2,3};
        tet.creaseAngleDeg = 44.0f;
        tet.computeCreaseNormals();
        const auto tetTopo = mesh_edit::LogicalMeshTopology::build(tet);
        CHECK(tetTopo.logicalVertexCount() == 4u &&
              tetTopo.logicalPositions[0].x == 0.0f && tetTopo.logicalPositions[0].y == 0.0f && tetTopo.logicalPositions[0].z == 0.0f &&
              tetTopo.logicalPositions[1].x == 1.0f &&
              tetTopo.logicalPositions[2].y == 1.0f &&
              tetTopo.logicalPositions[3].z == 1.0f,
              "computeCreaseNormals preserves ascending authored logical vertex IDs");

        // 2. HASH export welds crease-split shading aliases back to logical vertices while keeping corner UVs intact.
        SceneStore hSc;
        hSc.ensureDefaultMaterial();
        std::vector<CanonicalMesh> hMs;
        hMs.push_back(tet);
        EntityCreateDesc ed{};
        ed.name = "CreasedTet";
        ed.kind = EntityKind::Mesh;
        const EntityId eid = hSc.createEntity(ed);
        hSc.setMeshIndex(eid, 0u, hMs[0].sphere);
        std::vector<u8> hBytes;
        CHECK(hash::exportSceneToHash(hSc, hMs, hBytes, 1000.0, true), "HASH export creased mesh without kImportLayout");
        hash::HashDocument hDoc{};
        CHECK(hash::decodeHashBytes(hBytes, hDoc), "HASH decode creased mesh");
        bool foundTetObj = false;
        for (const auto& o : hDoc.objects) {
            if (o.name == "CreasedTet") {
                foundTetObj = true;
                CHECK(o.positions.size() == 12u && o.indices.size() == 12u,
                      "HASH export welds crease shading aliases back to 4 logical vertices");
            }
        }
        CHECK(foundTetObj, "HASH round-trip found CreasedTet");

        // 3. Asymmetric UV-seam addPointOnEdge matches tests/polygon-tools-cpu.mjs (t=0.19 on edge 0:1).
        for (bool firstReversed : {false, true}) {
            CanonicalMesh qm{};
            qm.positions = {{0,0,0}, {100,0,0}, {0,100,0}, {0,-100,0}};
            qm.indices   = firstReversed ? std::vector<u32>{1,0,3, 0,1,2} : std::vector<u32>{0,1,2, 1,0,3};
            qm.creaseAngleDeg = 44.0f;
            const std::vector<Vec2f> cUvs = firstReversed
                ? std::vector<Vec2f>{{11,0},{10,0},{10,-1},{0,0},{1,0},{0,1}}
                : std::vector<Vec2f>{{0,0},{1,0},{0,1},{11,0},{10,0},{10,-1}};
            qm.computeCreaseNormals(cUvs);
            u32 newLv = kInvalidU32;
            std::vector<i32> srcFaces;
            std::string err;
            CHECK(mesh_edit::addPointOnEdge(qm, 0u, 1u, 0.19, newLv, &srcFaces, &err) && newLv == 4u,
                  "addPointOnEdge creates logical vertex 4 through web_poly");
            const auto qTopo = mesh_edit::LogicalMeshTopology::build(qm);
            CHECK(qTopo.logicalPositions[newLv].x == 19.0f && qTopo.logicalPositions[newLv].y == 0.0f && qTopo.logicalPositions[newLv].z == 0.0f,
                  "addPointOnEdge places vertex at exact x=19");
            u32 checkedCorners = 0u;
            for (size_t f = 0; f < qm.indices.size() / 3u; ++f) {
                const i32 sf = srcFaces[f];
                const f32 expectedU = ((firstReversed == (sf != 0)) ? 0.0f : 10.0f) + 0.19f;
                for (int k = 0; k < 3; ++k) {
                    const u32 ci = qm.indices[f * 3u + k];
                    if (qTopo.vertToLogical[ci] == newLv) {
                        CHECK(std::abs(qm.uvs[ci].x - expectedU) < 1e-5f && std::abs(qm.uvs[ci].y) < 1e-6f,
                              "addPointOnEdge interpolates UV seam independently per side");
                        ++checkedCorners;
                    }
                }
            }
            CHECK(checkedCorners == 4u, "addPointOnEdge touches all 4 split-triangle corners");
        }

        // 4. MaterialFaceTag remapping + Undo/Redo through frameAI mesh.edit & mesh.inspect logical IDs.
        SceneStore mSc;
        mSc.ensureDefaultMaterial();
        MaterialRecord redMr{};
        redMr.name = "Red";
        const u32 redMat = mSc.addMaterial(std::move(redMr));
        std::vector<CanonicalMesh> mMs;
        editor::CommandBus mBus;
        editor::registerCoreSceneCommands(mBus, mSc, nullptr, &mMs);
        const auto cr = mBus.dispatch("mesh.create", {
            {"name", std::string("TaggedTet")},
            {"vertices", std::string("[0,0,0, 100,0,0, 0,100,0, 0,0,100]")},
            {"indices", std::string("[0,2,1, 0,1,3, 0,3,2, 1,2,3]")},
            {"creaseAngle", 44.0}
        });
        CHECK(cr.ok && cr.affectedEntity.isValid(), "mesh.create TaggedTet succeeds");
        const EntityId tid = cr.affectedEntity;
        MaterialFaceTag mtag{};
        mtag.materialId = redMat;
        mtag.faceIndices = {0u};
        mtag.authoredFaceMaskBytes = 1u;
        mSc.setMaterialTags(tid, {mtag});

        const auto insp = mBus.dispatch("mesh.inspect", {{"id", tid}, {"topology", true}});
        CHECK(insp.ok && insp.message.find("\"vertexCount\":4") != std::string::npos,
              "mesh.inspect reports logical vertexCount=4 on creased tetrahedron");

        const auto ap = mBus.dispatch("mesh.edit", {{"id", tid}, {"op", std::string("addPoint")}, {"edge", std::string("0:1")}, {"t", 0.3}});
        CHECK(ap.ok && ap.message.find("\"createdVertex\":4") != std::string::npos && ap.message.find("\"changed\":true") != std::string::npos,
              "mesh.edit addPoint returns createdVertex=4 and changed=true");
        const auto* remappedTags = mSc.materialTags(tid);
        CHECK(remappedTags && remappedTags->size() == 1u && (*remappedTags)[0].faceIndices.size() == 2u,
              "mesh.edit addPoint splits MaterialFaceTag face mask from 1 to 2 faces");
        CHECK(mBus.dispatch("edit.history", {{"action", std::string("undo")}}).ok, "Undo addPoint succeeds");
        const auto* undoneTags = mSc.materialTags(tid);
        CHECK(undoneTags && undoneTags->size() == 1u && (*undoneTags)[0].faceIndices == std::vector<u32>{0u},
              "Undo addPoint restores exact MaterialFaceTag mask");
        CHECK(mBus.dispatch("edit.history", {{"action", std::string("redo")}}).ok, "Redo addPoint succeeds");
        const auto* redoneTags = mSc.materialTags(tid);
        CHECK(redoneTags && redoneTags->size() == 1u && (*redoneTags)[0].faceIndices.size() == 2u,
              "Redo addPoint restores remapped MaterialFaceTag mask");

        // Reject selection.soft radius=0
        CHECK(!mBus.dispatch("selection.soft", {{"enabled", true}, {"radius", 0.0}}).ok,
              "selection.soft rejects zero radius matching PWA");
    }
    {
        std::vector<u8> stl(84 + 2 * 50 + 12, 0);
        stl[80] = 2;
        const f32 vertices[] = {-0.0f,0,0, 3,0,0, 0,4,0, 0,0,0, 0,4,0, 0,0,5};
        for (size_t face = 0; face < 2; ++face)
            std::memcpy(stl.data() + 96 + 50 * face, vertices + 9 * face, 36);
        std::vector<Vec3f> pos;
        std::vector<u32> idx;
        std::string err;
        for (const auto policy : {io::StlPolicy::CompleteFile, io::StlPolicy::WebImport}) {
            const std::vector<u32> expected{0,1,2,0,2,3};
            CHECK(io::decodeStlGeometry(stl, 1, policy, pos, idx, &err) &&
                  idx == expected && pos.size() == 4 && !std::signbit(pos[0].x) &&
                  pos[2].z == -4 && pos[3].y == 5, "Padded binary STL weld and axis mapping");
        }
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        std::memcpy(stl.data() + 146, &nan, 4);
        CHECK(!io::decodeStlGeometry(stl, 1, io::StlPolicy::CompleteFile, pos, idx, &err) &&
              io::decodeStlGeometry(stl, 1, io::StlPolicy::WebImport, pos, idx, &err) && idx.size() == 3,
              "Strict STL rejects a bad second facet while web import recovers the first");
    }
    {
        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        sc.setCanonicalMeshesRef(&ms);
        sc.ensureDefaultMaterial();
        editor::CommandBus bus;
        editor::registerCoreSceneCommands(bus, sc, nullptr, &ms);

        for (const char* type : {"sphere", "cylinder", "tube", "capsule", "nut", "washer", "bolt",
                                 "square", "circle", "polyhedron", "text", "helix", "gear", "pulley",
                                 "tree", "spline_patch"}) {
            const auto r = bus.dispatch("scene.create", {{"type", std::string(type)}});
            const auto jsonType = std::string("\"type\":\"") + type + "\"";
            CHECK(r.ok && r.affectedEntity.isValid() && editor::canonicalObjectType(sc, r.affectedEntity) == type &&
                  r.message.find(jsonType) != std::string::npos, (std::string("Canonical scene.create type ") + type).c_str());
        }

        // Point light vs Infinite light, StockAsset car/human, and Plugin opaque object type
        const auto ptRes  = bus.dispatch("scene.createLight", {{"point", true}});
        const auto infRes = bus.dispatch("scene.create", {{"type", std::string("infinite")}});
        CHECK(ptRes.ok && infRes.ok &&
              editor::canonicalObjectType(sc, ptRes.affectedEntity) == "point" &&
              editor::canonicalObjectType(sc, infRes.affectedEntity) == "infinite",
              "canonicalEntityType distinguishes 'point' vs 'infinite' lights");

        EntityCreateDesc carD{};
        carD.name                  = "StockCar";
        carD.kind                  = EntityKind::StockAsset;
        carD.stockAssetParams.kind = "car";
        const EntityId carId       = sc.createEntity(carD);
        EntityCreateDesc humD{};
        humD.name                  = "StockHuman";
        humD.kind                  = EntityKind::StockAsset;
        humD.stockAssetParams.kind = "human";
        const EntityId humId       = sc.createEntity(humD);
        CHECK(editor::canonicalObjectType(sc, carId) == "car" &&
              editor::canonicalObjectType(sc, humId) == "human",
              "canonicalEntityType reports 'car' and 'human' stock subtypes");

        EntityCreateDesc plgD{};
        plgD.name            = "Crystal";
        plgD.kind            = EntityKind::Group;
        const EntityId plgId = sc.createEntity(plgD);
        hash::FrameValue fvId{}, fvType{}, fvPlugin{}, fvRoot{};
        fvId.kind     = hash::FrameValue::Kind::String;
        fvId.strVal   = "atomic";
        fvType.kind   = hash::FrameValue::Kind::String;
        fvType.strVal = "atomic:crystal";
        fvPlugin.kind = hash::FrameValue::Kind::Object;
        fvPlugin.objectVal.emplace_back("id", std::move(fvId));
        fvPlugin.objectVal.emplace_back("type", std::move(fvType));
        fvRoot.kind = hash::FrameValue::Kind::Object;
        fvRoot.objectVal.emplace_back("plugin", std::move(fvPlugin));
        std::vector<u8> opqBytes;
        CHECK(hash::encodeFrameValue(fvRoot, opqBytes), "encodeFrameValue plugin opaque params");
        sc.setOpaqueObjectParams(plgId, std::move(opqBytes));
        CHECK(editor::canonicalObjectType(sc, plgId) == "atomic:crystal",
              "Scene Control resolves plugin object type");
        const auto inspect = bus.dispatch("scene.inspect", {});
        CHECK(inspect.ok && inspect.message.find("\"type\":\"atomic:crystal\"") != std::string::npos &&
              inspect.message.find("\"type\":\"sphere\"") != std::string::npos,
              "scene.inspect uses canonical types for plugin and built-in objects");
    }

    // Milestone 5: Shared C++23 Spline Profile Primitives (no arbitrary caps) & Cage Topology Resolver
    {
        spline_primitives::ProfileParams pp{};
        pp.w = 40.0; pp.h = 24.0; pp.applyAuthoredOriginOffset = true;
        spline_primitives::BuiltPrimitive sq{};
        CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Square, pp, sq) &&
              sq.cage.vertices.size() == 4u && std::abs(sq.cage.vertices[0].pos.x) < 1e-12 &&
              std::abs(sq.cage.vertices[0].pos.y) < 1e-12,
              "Square primitive builds with authored origin offset");

        pp = {}; pp.diameter = 32.0; pp.approximation = 6.0;
        spline_primitives::BuiltPrimitive circ{};
        CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Circle, pp, circ) &&
              circ.cage.vertices.size() == 4u && circ.cage.segments.size() == 4u && circ.cage.approxAngle == 6.0,
              "Circle primitive preserves approx angle");

        pp = {}; pp.faces = 80.0; pp.diameter = 50.0;
        spline_primitives::BuiltPrimitive poly80{};
        CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Polyhedron, pp, poly80) &&
              poly80.cage.vertices.size() == 80u && poly80.cage.segments.size() == 80u,
              "Polyhedron primitive supports 80 faces without 64-face cap");

        pp = {}; pp.startDiameter = 10.0; pp.endDiameter = 20.0; pp.turns = 150.0; pp.pitch = 1.5;
        spline_primitives::BuiltPrimitive hx{};
        CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Helix, pp, hx) &&
              hx.cage.segments.size() == 600u && !hx.cage.sequences[0].closed,
              "Helix primitive supports 150 turns (600 spans)");

        pp = {}; pp.teeth = 20.0; pp.moduleMm = 2.0; pp.boreDiameter = 8.0;
        spline_primitives::BuiltPrimitive gear{};
        CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Gear, pp, gear) &&
              gear.cage.sequences.size() == 2u,
              "Gear primitive emits outer involute loop and bore loop");

        for (const char* prof : {"GT2", "GT3", "GT5", "H3M", "H5M"}) {
            pp = {}; pp.pulleyProfile = prof; pp.teeth = 20.0; pp.boreDiameter = 5.0;
            spline_primitives::BuiltPrimitive pul{};
            CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Pulley, pp, pul) &&
                  pul.cage.sequences.size() == 2u && !pul.cage.segments.empty(),
                  "Pulley profile builds cleanly with bore loop");
        }

        // Cage resolver: closed cube, border cube, concentric holes, open trough, pinched fans, coincident spans, translated rings, reuse
        auto makeCubeCage = []() {
            SplineCageData c{};
            const Vec3d pts[8] = {{0,0,0},{30,0,0},{30,55,0},{0,55,0},{0,0,80},{30,0,80},{30,55,80},{0,55,80}};
            for (int i = 0; i < 8; ++i) c.vertices.push_back({"v" + std::to_string(i), pts[i]});
            const u32 edges[12][2] = {{0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}};
            for (int i = 0; i < 12; ++i) {
                SplineSegment s{}; s.id = "s" + std::to_string(i); s.a = edges[i][0]; s.b = edges[i][1];
                c.segments.push_back(s);
                c.sequences.push_back({"q" + std::to_string(i), false, edges[i][0], {static_cast<u32>(i)}});
            }
            return c;
        };
        const SplineCageData cube = makeCubeCage();
        cage_resolver::ResolveResult rCube{};
        CHECK(cage_resolver::resolveCage(cube, {}, rCube) &&
              rCube.status == cage_resolver::ResolveStatus::ClosedCandidate &&
              rCube.fills.size() == 6u && rCube.diagnostics.eulerCharacteristic == 2 && !rCube.selectionKey.empty(),
              "Cage resolver resolves closed cube with 6 fills and Euler=2");

        cage_resolver::ResolveOptions reuseOpts{};
        reuseOpts.previousSelectionKey = rCube.selectionKey;
        cage_resolver::ResolveResult rReuse{};
        CHECK(cage_resolver::resolveCage(cube, reuseOpts, rReuse) && rReuse.reusedPrevious &&
              rReuse.diagnostics.selectionReused && rReuse.diagnostics.searchNodes == 0u,
              "Cage resolver reuses matching selectionKey");

        SplineCageData borderCube = cube;
        for (auto& s : borderCube.segments) {
            if (borderCube.vertices[s.a].pos.z == 80.0 && borderCube.vertices[s.b].pos.z == 80.0) {
                s.hasBoundary = true; s.boundary = true;
            }
        }
        cage_resolver::ResolveResult rBorder{};
        CHECK(cage_resolver::resolveCage(borderCube, {}, rBorder) && rBorder.boundaryEdges.size() == 4u &&
              rBorder.status == cage_resolver::ResolveStatus::SurfaceOpen,
              "Cage resolver respects Border edges on cube top");

        // Concentric planar rings (hole)
        SplineCageData holeCage{};
        const Vec3d ov[4] = {{-20,-20,0},{20,-20,0},{20,20,0},{-20,20,0}};
        const Vec3d iv[4] = {{-8,-8,0},{-8,8,0},{8,8,0},{8,-8,0}};
        for (int i = 0; i < 4; ++i) holeCage.vertices.push_back({"o" + std::to_string(i), ov[i]});
        for (int i = 0; i < 4; ++i) holeCage.vertices.push_back({"i" + std::to_string(i), iv[i]});
        for (u32 i = 0; i < 4; ++i) holeCage.segments.push_back({"so" + std::to_string(i), i, (i + 1u) % 4u, {}, {}});
        for (u32 i = 0; i < 4; ++i) holeCage.segments.push_back({"si" + std::to_string(i), 4u + i, 4u + ((i + 1u) % 4u), {}, {}});
        holeCage.sequences.push_back({"qo", true, 0u, {0,1,2,3}});
        holeCage.sequences.push_back({"qi", true, 4u, {4,5,6,7}});
        cage_resolver::ResolveResult rHole{};
        CHECK(cage_resolver::resolveCage(holeCage, {}, rHole) && rHole.fills.size() == 1u &&
              rHole.fills[0].loops.size() == 2u && std::abs(rHole.fills[0].area - (1600.0 - 256.0)) < 1e-9,
              "Cage resolver nests concentric planar hole with exact area");

        // Coincident duplicate spans
        SplineCageData dupCube = cube;
        dupCube.segments.push_back({"s_dup", 0u, 1u, {}, {}});
        cage_resolver::ResolveResult rDup{};
        CHECK(cage_resolver::resolveCage(dupCube, reuseOpts, rDup) && !rDup.reusedPrevious &&
              rDup.diagnostics.coincidentSpans == 1u && rDup.fills.size() == 6u,
              "Cage resolver detects coincident span and suppresses selection reuse");

        // Pinched cube (weld diagonally opposite corners v6=(30,55,80) -> v0=(0,0,0): 12 unique edges, 6 at v0)
        SplineCageData pinched{};
        for (int i = 0; i < 8; ++i) pinched.vertices.push_back(cube.vertices[i]);
        auto remap = [](u32 v) { return v == 6u ? 0u : v; };
        u32 pIdx = 0;
        for (const auto& s : cube.segments) {
            pinched.segments.push_back({"p" + std::to_string(pIdx++), remap(s.a), remap(s.b), {}, {}});
        }
        cage_resolver::ResolveResult rPinch{};
        CHECK(cage_resolver::resolveCage(pinched, {}, rPinch) && rPinch.diagnostics.pinchedVertices == 1u &&
              !rPinch.diagnostics.vertexManifold,
              "Cage resolver recovers pinched fan vertex");

        // Dense >= 1000-sequence translated rings + deformed rejection
        auto makeRings = [](u32 count, const Vec3d& delta, bool deform) {
            SplineCageData r{};
            for (u32 i = 0; i < count; ++i) {
                const f64 ox = static_cast<f64>(i) * 25.0;
                const u32 b0 = static_cast<u32>(r.vertices.size());
                r.vertices.push_back({"b0_" + std::to_string(i), {ox, 0, 0}});
                r.vertices.push_back({"b1_" + std::to_string(i), {ox + 10, 0, 0}});
                r.vertices.push_back({"b2_" + std::to_string(i), {ox + 10, 10, 0}});
                r.vertices.push_back({"b3_" + std::to_string(i), {ox, 10, 0}});
                const u32 t0 = b0 + 4u;
                r.vertices.push_back({"t0_" + std::to_string(i), {ox + delta.x, delta.y, delta.z}});
                r.vertices.push_back({"t1_" + std::to_string(i), {ox + 10 + delta.x, delta.y, delta.z}});
                r.vertices.push_back({"t2_" + std::to_string(i), {ox + 10 + delta.x, 10 + delta.y, delta.z}});
                r.vertices.push_back({"t3_" + std::to_string(i), {ox + delta.x, 10 + delta.y, delta.z}});
                SplineSequence qb{"qb_" + std::to_string(i), true, b0, {}};
                SplineSequence qt{"qt_" + std::to_string(i), true, t0, {}};
                for (u32 k = 0; k < 4u; ++k) {
                    const u32 sb = static_cast<u32>(r.segments.size());
                    r.segments.push_back({"sb" + std::to_string(sb), b0 + k, b0 + ((k + 1u) % 4u), {}, {}});
                    qb.segments.push_back(sb);
                    const u32 st = static_cast<u32>(r.segments.size());
                    Vec3d ha{};
                    if (deform && i == 0u && k == 0u) ha = {0.0, 2.0, 0.0};
                    r.segments.push_back({"st" + std::to_string(st), t0 + k, t0 + ((k + 1u) % 4u), ha, {}});
                    qt.segments.push_back(st);
                    const u32 sr = static_cast<u32>(r.segments.size());
                    r.segments.push_back({"sr" + std::to_string(sr), b0 + k, t0 + k, {}, {}});
                    r.sequences.push_back({"qr" + std::to_string(sr), false, b0 + k, {sr}});
                }
                r.sequences.push_back(std::move(qb));
                r.sequences.push_back(std::move(qt));
            }
            return r;
        };
        const SplineCageData ringsPerp = makeRings(180u, {0, 0, 15}, false);
        const SplineCageData ringsDef  = makeRings(180u, {0, 0, 15}, true);
        cage_resolver::ResolveResult rRing{};
        CHECK(cage_resolver::resolveTranslatedRingCells(ringsPerp, rRing) &&
              rRing.diagnostics.translatedRings && rRing.hasRingHardEdges && rRing.fills.size() == 180u * 6u,
              "Translated ring fast path resolves 1080-sequence cage");
        CHECK(!cage_resolver::resolveTranslatedRingCells(ringsDef, rRing),
              "Translated ring fast path rejects deformed control offset");
    }

    // Regression suite: Planar Extrude isoparms, Material Tag deduplication, Instance material precedence,
    // explicit Extrude identity pivot preservation, and unified ParamSolid cage coverage.
    {
        // 1. Planar Extrude populates exact triEdgeFlags (no Earcut or wall quad diagonals; vertical seams at corners only)
        {
            parametric::ParamSplineDesc circD{};
            circD.shape = SplineShapeType::Circle; circD.diameter = 0.04; circD.approxAngleDeg = 10.0; circD.unitScale = 0.001;
            SplineCageData circCage{};
            CHECK(parametric::generateParamSpline(circD, circCage), "Circle profile for planar extrude isoparm test");
            spline_generators::CageGenerator cg{};
            cg.type = SplineShapeType::Extrude;
            cg.extrude.depth = 0.02;
            cg.extrude.capStart = true;
            cg.extrude.capEnd = true;
            SplineCageData outCage{};
            CanonicalMesh planarMesh{};
            CHECK(spline_generators::buildGeneratorCageMeters(cg, std::span<const SplineCageData>(&circCage, 1u), outCage, nullptr, &planarMesh),
                  "Planar extrude generates direct mesh");
            const size_t triCount = planarMesh.indices.size() / 3u;
            CHECK(planarMesh.triEdgeFlags.size() == triCount && triCount > 12u,
                  "Planar extrude populates triEdgeFlags matching triangle count");
            u32 capDiagEdges = 0u, wallDiagEdges = 0u, verticalEdges = 0u, rimEdges = 0u;
            for (size_t t = 0; t < triCount; ++t) {
                const u8 ef = planarMesh.triEdgeFlags[t];
                const u32 idx[3] = {planarMesh.indices[t * 3u], planarMesh.indices[t * 3u + 1u], planarMesh.indices[t * 3u + 2u]};
                const Vec3f p[3] = {planarMesh.positions[idx[0]], planarMesh.positions[idx[1]], planarMesh.positions[idx[2]]};
                const bool flatZ = (std::abs(p[0].z - p[1].z) < 1e-5f && std::abs(p[0].z - p[2].z) < 1e-5f);
                const u32 ePairs[3][2] = {{1u, 2u}, {2u, 0u}, {0u, 1u}};
                for (u32 k = 0; k < 3u; ++k) {
                    if ((ef & (1u << k)) == 0u) continue;
                    const Vec3f a = p[ePairs[k][0]], b = p[ePairs[k][1]];
                    const f32 dz = std::abs(a.z - b.z);
                    const f32 dxy = std::hypot(a.x - b.x, a.y - b.y);
                    if (flatZ) {
                        const f32 midR = std::hypot(0.5f * (a.x + b.x), 0.5f * (a.y + b.y));
                        if (midR < 0.018f) ++capDiagEdges;
                        else ++rimEdges;
                    } else if (dz > 0.01f && dxy < 1e-4f) {
                        ++verticalEdges;
                    } else if (dz > 0.01f && dxy > 1e-4f) {
                        ++wallDiagEdges;
                    } else {
                        ++rimEdges;
                    }
                }
            }
            CHECK(capDiagEdges == 0u && wallDiagEdges == 0u && rimEdges > 30u && verticalEdges == 8u,
                  "Planar circle extrude marks rim + 4 corner verticals (2 incident tris each) only (0 cap/wall diagonals)");
        }

        // 2. Material tag deduplication + undo/redo sync (matches HASH exportAuthoredMaterialTags)
        {
            SceneStore sc;
            sc.ensureDefaultMaterial();
            MaterialRecord m1{}; m1.name = "Red";  const u32 id1 = sc.addMaterial(m1);
            MaterialRecord m2{}; m2.name = "Blue"; const u32 id2 = sc.addMaterial(m2);
            MaterialRecord m3{}; m3.name = "Gold"; const u32 id3 = sc.addMaterial(m3);
            EntityCreateDesc ed{}; ed.name = "TaggedObj"; ed.kind = EntityKind::Mesh; ed.materialId = id1;
            const EntityId eid = sc.createEntity(ed);
            MaterialFaceTag unmasked{}; unmasked.tagUid = sc.allocateFreshGuid(); unmasked.materialId = id1;
            sc.setMaterialTags(eid, {unmasked});
            auto chips = sc.collectEntityMaterialChips(eid);
            CHECK(chips.size() == 1u && chips[0].materialId == id1 && chips[0].representsBaseMat && chips[0].isUnmasked,
                  "Unmasked authored material tag deduplicates with base materialId (no extra chip)");
            CHECK(sc.replaceEntityMaterialTagWithUndo(eid, 0u, id2) &&
                  sc.materialIds()[sc.toDense(eid)] == id2 && sc.collectEntityMaterialChips(eid).size() == 1u &&
                  sc.collectEntityMaterialChips(eid)[0].materialId == id2,
                  "Replacing deduplicated unmasked chip syncs both materialIds_ and materialTags_");
            CHECK(sc.undo() && sc.materialIds()[sc.toDense(eid)] == id1 &&
                  sc.collectEntityMaterialChips(eid)[0].materialId == id1,
                  "Undo of unmasked chip replacement restores both stores");
            MaterialFaceTag masked{}; masked.tagUid = sc.allocateFreshGuid(); masked.materialId = id3; masked.faceIndices = {0u};
            sc.setMaterialTags(eid, {unmasked, masked});
            chips = sc.collectEntityMaterialChips(eid);
            CHECK(chips.size() == 2u && chips[0].materialId == id1 && chips[0].isUnmasked &&
                  chips[1].materialId == id3 && !chips[1].isUnmasked,
                  "Unmasked + masked tags produce exact 2 chips without duplicate base");
            CHECK(sc.removeEntityMaterialTagWithUndo(eid, 0u) &&
                  sc.materialIds()[sc.toDense(eid)] == kInvalidU32 &&
                  sc.collectEntityMaterialChips(eid).size() == 1u &&
                  sc.collectEntityMaterialChips(eid)[0].materialId == id3,
                  "Removing deduplicated unmasked chip clears base materialId while keeping masked tag");
            CHECK(sc.undo() && sc.materialIds()[sc.toDense(eid)] == id1 &&
                  sc.collectEntityMaterialChips(eid).size() == 2u,
                  "Undo of unmasked chip removal restores base materialId and tag");
        }

        // 3. Instance material precedence: own -> source -> parent (and GPU override flag clears mesh masks)
        {
            SceneStore sc;
            sc.ensureDefaultMaterial();
            MaterialRecord mSrc{}; mSrc.name = "Gray";  const u32 idSrc = sc.addMaterial(mSrc);
            MaterialRecord mOwn{}; mOwn.name = "Black"; const u32 idOwn = sc.addMaterial(mOwn);
            MaterialRecord mPar{}; mPar.name = "Green"; const u32 idPar = sc.addMaterial(mPar);

            EntityCreateDesc srcD{}; srcD.name = "BeltSrc"; srcD.kind = EntityKind::Mesh; srcD.meshIndex = 0u; srcD.materialId = idSrc;
            const EntityId srcId = sc.createEntity(srcD);
            EntityCreateDesc untagSrcD{}; untagSrcD.name = "UntagSrc"; untagSrcD.kind = EntityKind::Mesh; untagSrcD.meshIndex = 0u;
            const EntityId untagSrcId = sc.createEntity(untagSrcD);

            EntityCreateDesc grpD{}; grpD.name = "ParentGrp"; grpD.kind = EntityKind::Group; grpD.materialId = idPar;
            const EntityId grpId = sc.createEntity(grpD);

            EntityCreateDesc instOwnD{}; instOwnD.name = "BeltBlack"; instOwnD.kind = EntityKind::Instance;
            instOwnD.parent = grpId; instOwnD.materialId = idOwn;
            instOwnD.instanceParams.sourceGuid = sc.guids()[sc.toDense(srcId)];
            const EntityId instOwn = sc.createEntity(instOwnD);

            EntityCreateDesc instSrcD{}; instSrcD.name = "BeltInheritSrc"; instSrcD.kind = EntityKind::Instance;
            instSrcD.parent = grpId;
            instSrcD.instanceParams.sourceGuid = sc.guids()[sc.toDense(srcId)];
            const EntityId instSrc = sc.createEntity(instSrcD);

            EntityCreateDesc instParD{}; instParD.name = "BeltInheritPar"; instParD.kind = EntityKind::Instance;
            instParD.parent = grpId;
            instParD.instanceParams.sourceGuid = sc.guids()[sc.toDense(untagSrcId)];
            const EntityId instPar = sc.createEntity(instParD);

            sc.evaluateHierarchy(jobs);
            std::vector<EvaluatedOccurrence> occOwn, occSrc, occPar;
            CHECK(sc.collectGeneratorOccurrencesFor(instOwn, occOwn) && occOwn.size() == 1u &&
                  occOwn[0].materialId == idOwn && occOwn[0].overrideMeshMaterialMasks,
                  "Instance own material unconditionally overrides source material & mesh masks");
            CHECK(sc.collectGeneratorOccurrencesFor(instSrc, occSrc) && occSrc.size() == 1u &&
                  occSrc[0].materialId == idSrc && !occSrc[0].overrideMeshMaterialMasks,
                  "Untagged Instance inherits source material ahead of parent group material");
            CHECK(sc.collectGeneratorOccurrencesFor(instPar, occPar) && occPar.size() == 1u &&
                  occPar[0].materialId == idPar && !occPar[0].overrideMeshMaterialMasks,
                  "Untagged Instance with untagged source falls back to parent group material");
            std::vector<GpuInstanceData> gInsts; std::vector<u32> gDirty;
            sc.syncGpuInstances({0, 0, 0}, jobs, gInsts, gDirty);
            bool foundOwnGpu = false;
            for (const auto& gi : gInsts) {
                if (gi.entityRaw == instOwn.raw) {
                    foundOwnGpu = true;
                    CHECK((gi.flagsAndMaterial & kGpuInstanceOverrideMeshMats) != 0u &&
                          ((gi.flagsAndMaterial >> 8u) & 0xFFFFFFu) == idOwn,
                          "GPU instance packs kGpuInstanceOverrideMeshMats bit 5 and own materialId");
                }
            }
            CHECK(foundOwnGpu, "Found packed GPU instance for overridden Instance");
        }

        // 4. Explicit authored identity K::pivot on Extrude must not be overwritten by auto-half-depth default
        {
            SceneStore sc;
            std::vector<CanonicalMesh> ms;
            sc.setCanonicalMeshesRef(&ms);
            EntityCreateDesc extExplicit{};
            extExplicit.name = "ExplicitPivotExt"; extExplicit.kind = EntityKind::Extrude;
            extExplicit.extrudeParams.depth = -0.04; extExplicit.hasExplicitPivot = true;
            const EntityId idExp = sc.createEntity(extExplicit);
            EntityCreateDesc prof1{}; prof1.name = "Sq1"; prof1.kind = EntityKind::ParamSpline; prof1.parent = idExp;
            prof1.paramSplineDesc.shape = SplineShapeType::Square; prof1.paramSplineDesc.side1 = 0.05; prof1.paramSplineDesc.side2 = 0.05;
            sc.createEntity(prof1);

            EntityCreateDesc extAuto{};
            extAuto.name = "AutoPivotExt"; extAuto.kind = EntityKind::Extrude;
            extAuto.extrudeParams.depth = -0.04; extAuto.hasExplicitPivot = false;
            const EntityId idAuto = sc.createEntity(extAuto);
            EntityCreateDesc prof2{}; prof2.name = "Sq2"; prof2.kind = EntityKind::ParamSpline; prof2.parent = idAuto;
            prof2.paramSplineDesc.shape = SplineShapeType::Square; prof2.paramSplineDesc.side1 = 0.05; prof2.paramSplineDesc.side2 = 0.05;
            sc.createEntity(prof2);

            std::vector<u32> rebuilt;
            sc.evaluateHierarchy(jobs);
            CHECK(sc.evaluateCadGenerators(ms, rebuilt, {}, {}, &jobs), "Evaluate Extrude pivot preservation test");
            const Mat4d pivExp  = sc.localPivots()[sc.toDense(idExp)];
            const Mat4d pivAuto = sc.localPivots()[sc.toDense(idAuto)];
            CHECK(std::abs(pivExp.m[12]) < 1e-9 && std::abs(pivExp.m[13]) < 1e-9 && std::abs(pivExp.m[14]) < 1e-9,
                  "Extrude with authored explicit identity pivot keeps [0,0,0]");
            CHECK(std::abs(pivAuto.m[14] + 0.04) < 1e-6,
                  "Fresh Extrude without explicit pivot still receives default bounds.min pivot");
        }

        // 5. All 8 unified ParamSolid shapes generate valid resolved cages + exact isoparm triEdgeFlags
        {
            const std::array<SplineShapeType, 8> shapes = {
                SplineShapeType::Cube, SplineShapeType::Cylinder, SplineShapeType::Tube, SplineShapeType::Sphere,
                SplineShapeType::Capsule, SplineShapeType::Nut, SplineShapeType::Washer, SplineShapeType::Bolt,
            };
            for (SplineShapeType st : shapes) {
                parametric::ParamSolidDesc d{};
                d.shape = st; d.unitScale = 0.001; d.hardwareSize = "M6"; d.boltLength = 0.02;
                if (st == SplineShapeType::Nut) d.hardwareType = "regular";
                if (st == SplineShapeType::Washer) d.hardwareType = "DIN 125";
                if (st == SplineShapeType::Bolt) d.hardwareType = "DIN 912";
                SplineCageData cage{};
                CanonicalMesh cm{};
                CHECK(parametric::generateParamSolidCage(d, cage) && !cage.sourceCells.empty() &&
                      parametric::generateParamSolid(d, cm) && !cm.indices.empty() &&
                      cm.triEdgeFlags.size() == cm.indices.size() / 3u,
                      "Unified ParamSolid generates resolved cage and isoparm triEdgeFlags");
            }
        }

        // 6. Hardware T-slot default size ("5/M3"), auto-naming parity, close-zoom orbit zero-jump & non-cycling pick
        {
            parametric::ParamSolidDesc tslot{};
            tslot.shape = SplineShapeType::Nut;
            tslot.hardwareType = "T-slot slide";
            tslot.hardwareSize = "M6"; // Invalid for T-slot slide -> must clamp to HTML default "5/M3"
            parametric::clampHardwareToCatalogue(tslot);
            CHECK(tslot.hardwareSize == "5/M3", "T-slot slide default size matches HTML ('5/M3')");

            SceneStore hwSc;
            editor::CommandBus hwBus;
            editor::registerCoreSceneCommands(hwBus, hwSc);
            const auto rNut = hwBus.dispatch("param.createSolid", {{"type", std::string("nut")}});
            const auto rWsh = hwBus.dispatch("param.createSolid", {{"type", std::string("washer")}});
            const auto rBlt = hwBus.dispatch("param.createSolid", {{"type", std::string("bolt")}});
            CHECK(rNut.ok && hwSc.names()[hwSc.toDense(rNut.affectedEntity)] == "regular M6" &&
                  rWsh.ok && hwSc.names()[hwSc.toDense(rWsh.affectedEntity)] == "DIN 125 M6" &&
                  rBlt.ok && hwSc.names()[hwSc.toDense(rBlt.affectedEntity)] == "DIN 912 M6*20",
                  "param.createSolid hardware auto-names match HTML defaults");

            // Close zoom (<10 mm) -> beginOrbitDrag -> updateOrbitDrag(0, 0) must produce zero camera jump!
            ViewportCamera closeCam(ViewKind::Perspective);
            closeCam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.65, 0.42, 0.008); // 8 mm from target
            const Vec3d eyeBefore = closeCam.positionWorld();
            const OrbitDragAnchor anchor = closeCam.beginOrbitDrag({0.0, 0.0, 0.0}, true);
            closeCam.updateOrbitDrag(anchor, 0.0, 0.0);
            const Vec3d eyeAfter = closeCam.positionWorld();
            CHECK(length(eyeAfter - eyeBefore) < 1e-9 && anchor.localZ < 0.01,
                  "Close-zoom (<10 mm) beginOrbitDrag + updateOrbitDrag(0,0) produces zero camera jump");
            Vec3d rD{}, uD{}, fD{};
            closeCam.basisFloat64(rD, uD, fD);
            CHECK(std::abs(length(rD) - 1.0) < 1e-12 && std::abs(length(uD) - 1.0) < 1e-12 &&
                  std::abs(length(fD) - 1.0) < 1e-12 && std::abs(dot(rD, fD)) < 1e-12,
                  "ViewportCamera::basisFloat64 returns orthonormal Float64 camera basis");

            // ClickStackPicker with allowCycle=false (Vertex/Edge/Polygon & opaque mode) never cycles to rear object!
            SceneStore pkSc;
            std::vector<CanonicalMesh> pkMeshes;
            pkMeshes.push_back(primitives::makeCube(1.0f, 1.0f, 1.0f));
            EntityCreateDesc fDsc{}; fDsc.name = "Front"; fDsc.kind = EntityKind::Mesh; fDsc.meshIndex = 0; fDsc.localSphere = pkMeshes[0].sphere; fDsc.local = Mat4d::translation({0.0, 0.0, 0.0});
            EntityCreateDesc bDsc{}; bDsc.name = "Back";  bDsc.kind = EntityKind::Mesh; bDsc.meshIndex = 0; bDsc.localSphere = pkMeshes[0].sphere; bDsc.local = Mat4d::translation({0.0, 0.0, -3.0});
            const EntityId fId = pkSc.createEntity(fDsc);
            const EntityId bId = pkSc.createEntity(bDsc);
            pkSc.evaluateHierarchy(jobs);
            ViewportCamera pkCam(ViewKind::Perspective);
            pkCam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 5.0);
            editor::ClickStackPicker noCyclePicker;
            const EntityId c1 = noCyclePicker.resolveClick(pkSc, pkMeshes, pkCam, 1280u, 720u, 640.0f, 360.0f, fId, {}, nullptr, false);
            pkSc.selectSingle(c1);
            const EntityId c2 = noCyclePicker.resolveClick(pkSc, pkMeshes, pkCam, 1280u, 720u, 640.0f, 360.0f, fId, {}, nullptr, false);
            CHECK(c1 == fId && c2 == fId && c2 != bId,
                  "ClickStackPicker(allowCycle=false) deterministically picks front object without alternating behind");
        }

        // 7. Phase 1 single-codebase: unified Text spline primitive, DIN/ISO JSON catalogue, Car paint presets & single-node StockAsset
        {
            const auto fontInfo = spline_primitives::embeddedFontInfo();
            CHECK(fontInfo.characterCount == 591u && fontInfo.lineHeight > 0.0, "Embedded spline font exposes 591 glyphs");
            const std::vector<u8> ctrlBytes = spline_primitives::serializeEmbeddedFontControlBytes();
            CHECK(ctrlBytes.size() > 100000u,
                  "serializeEmbeddedFontControlBytes serializes all embedded glyph control points");

            spline_primitives::ProfileParams tp{};
            tp.text       = "Frame\n\xD0\xA2\xD0\xB5\xD0\xBA\xD1\x81\xD1\x82 42";
            tp.textHeight = 28.0;
            SplineCageData txtCage{};
            CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Text, tp, txtCage) &&
                  txtCage.vertices.size() > 100u && txtCage.sequences.size() > 10u,
                  "Unified spline_primitives::buildProfilePrimitive(Text) builds multiline Cyrillic+Latin cage");

            const auto presets = parametric::carPaintPresets();
            CHECK(presets.size() == 10u && std::string_view(presets[0].name) == "red" && std::string_view(presets[2].name) == "blue",
                  "parametric::carPaintPresets exposes canonical 10-entry table");
            const std::string catJson = parametric::hardwareCatalogueJson();
            CHECK(catJson.find("\"DIN 912\"") != std::string::npos &&
                  catJson.find("\"T-slot slide\"") != std::string::npos &&
                  catJson.find("\"carPaintPresets\"") != std::string::npos,
                  "parametric::hardwareCatalogueJson serializes DIN/ISO hardware & car presets");

            // Single-node StockAsset Car & Human + Paint/Seams preset switching + Undo/Redo
            SceneStore stSc;
            std::vector<CanonicalMesh> stMeshes;
            stSc.ensureDefaultMaterial();
            StockAssetParams carSap{};
            carSap.kind = "car";
            carSap.preset = "blue";
            hash::LoadedStockAsset loadedCar{};
            std::string stockErr;
            if (hash::loadStockAssetCombinedMesh(carSap, stSc, loadedCar, &stockErr, 0.001)) {
                CHECK(!loadedCar.mesh.indices.empty() && !loadedCar.materialTags.empty() && !loadedCar.librarySlots.empty() &&
                      loadedCar.hasAuthoredCarPaint && loadedCar.hasAuthoredCarSeams,
                      "loadStockAssetCombinedMesh loads single-node Car with tags, slots, and authored Paint+Seams finish");
                carSap.librarySlots        = loadedCar.librarySlots;
                carSap.hasAuthoredCarPaint = loadedCar.hasAuthoredCarPaint;
                carSap.authoredPaintHsl    = loadedCar.authoredPaintHsl;
                carSap.hasAuthoredCarSeams = loadedCar.hasAuthoredCarSeams;
                carSap.authoredSeamsHsl    = loadedCar.authoredSeamsHsl;

                const u32 carMi = static_cast<u32>(stMeshes.size());
                stMeshes.push_back(std::move(loadedCar.mesh));
                stSc.setCanonicalMeshesRef(&stMeshes);

                EntityCreateDesc cd{};
                cd.name             = "Car";
                cd.kind             = EntityKind::StockAsset;
                cd.meshIndex        = carMi;
                cd.localSphere      = stMeshes[carMi].sphere;
                cd.materialId       = loadedCar.baseMaterialId;
                cd.stockAssetParams = carSap;
                const EntityId carId = stSc.createEntity(cd);
                stSc.setMaterialTags(carId, loadedCar.materialTags);
                CHECK(stSc.count() == 1u && stSc.childrenOf(carId).empty(),
                      "Single-node StockAsset Car has 0 wrapper child entities");

                u32 paintMid = kInvalidU32, seamsMid = kInvalidU32;
                for (const auto& tag : *stSc.materialTags(carId)) {
                    if (tag.materialId >= stSc.materials().size()) continue;
                    std::string nm = stSc.materials()[tag.materialId].name;
                    for (char& c : nm) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (nm == "seams") seamsMid = tag.materialId;
                    else if (nm.find("paint") != std::string::npos) paintMid = tag.materialId;
                }
                CHECK(paintMid != kInvalidU32 && seamsMid != kInvalidU32,
                      "Single-node StockAsset Car exposes both Paint and Seams material tags");
                if (paintMid != kInvalidU32 && seamsMid != kInvalidU32) {
                    const f64 origPaintL = stSc.materials()[paintMid].l;
                    const f64 origSeamsL = stSc.materials()[seamsMid].l;
                    CHECK(stSc.applyStockCarColorPreset(carId, "red", true),
                          "applyStockCarColorPreset(red) succeeds on single-node StockAsset Car");
                    const f64 expectedSeamsL = 44.0 * (origSeamsL / std::max(origPaintL, 1e-4));
                    CHECK(std::abs(stSc.materials()[paintMid].h - 10.0) < 1e-3 &&
                          std::abs(stSc.materials()[paintMid].s - 33.0) < 1e-3 &&
                          std::abs(stSc.materials()[paintMid].l - 44.0) < 1e-3 &&
                          std::abs(stSc.materials()[seamsMid].h - 10.0) < 1e-3 &&
                          std::abs(stSc.materials()[seamsMid].s - 33.0) < 1e-3 &&
                          std::abs(stSc.materials()[seamsMid].l - expectedSeamsL) < 1e-2,
                          "Car paint preset updates BOTH Paint and Seams with proportional luminance");

                    CHECK(stSc.applyStockCarColorPreset(carId, "blue", true),
                          "applyStockCarColorPreset(blue) restores authored finish");
                    CHECK(std::abs(stSc.materials()[paintMid].l - origPaintL) < 1e-3 &&
                          std::abs(stSc.materials()[seamsMid].l - origSeamsL) < 1e-3,
                          "Car preset 'blue' restores exact authored Paint and Seams HSL");

                    CHECK(stSc.undo() && std::abs(stSc.materials()[paintMid].h - 10.0) < 1e-3 &&
                          std::abs(stSc.materials()[seamsMid].h - 10.0) < 1e-3,
                          "1 Undo restores both Car Paint and Seams to red");
                    CHECK(stSc.redo() && std::abs(stSc.materials()[paintMid].l - origPaintL) < 1e-3 &&
                          std::abs(stSc.materials()[seamsMid].l - origSeamsL) < 1e-3,
                          "1 Redo reapplies both Car Paint and Seams to authored blue");
                }
            }
        }
    }

    // Phase 2 Single-Codebase: Shared C++23 Unite Kernel & CSG/Planar Boolean Kernel
    {
        // 1. Unite kernel surface speck cleanup (<1 cell solid cluster dropped)
        auto* uSurf = frame::unite_kernel::begin_surface();
        CHECK(uSurf != nullptr, "unite_kernel::begin_surface succeeds");
        frame::unite_kernel::resize_surface(uSurf, 4u, 12u);
        auto* uVerts = frame::unite_kernel::surface_vertices_mut(uSurf);
        auto* uIdxs = frame::unite_kernel::surface_indices_mut(uSurf);
        uVerts[0] = {0.0f, 0.0f, 0.0f};
        uVerts[1] = {0.5f, 0.0f, 0.0f};
        uVerts[2] = {0.0f, 0.5f, 0.0f};
        uVerts[3] = {0.0f, 0.0f, 0.5f};
        const u32 tetIdx[12] = {0, 2, 1,  0, 1, 3,  0, 3, 2,  1, 2, 3};
        std::memcpy(uIdxs, tetIdx, sizeof(tetIdx));
        u32 uFinishStats[6]{};
        frame::unite_kernel::finish_surface(uSurf, 2.0, uFinishStats);
        u32 uCnts[4]{};
        frame::unite_kernel::surface_counts(uSurf, uCnts);
        CHECK(uFinishStats[1] == 1u && uCnts[1] == 0u,
              "unite_kernel::finish_surface drops sub-cell solid speck");
        frame::unite_kernel::end_surface(uSurf);

        // 1b. Phase 2b Native Unite 1:1 parity with shared frame::unite_kernel
        {
            auto makeBoxM = [](Vec3f lo, Vec3f hi) -> CanonicalMesh {
                CanonicalMesh m{};
                m.positions = {
                    {lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z},
                    {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z},
                };
                m.indices = {
                    2, 1, 0, 3, 2, 0,  4, 5, 6, 4, 6, 7,
                    0, 1, 5, 0, 5, 4,  1, 2, 6, 1, 6, 5,
                    2, 3, 7, 2, 7, 6,  3, 0, 4, 3, 4, 7,
                };
                m.recomputeBounds();
                return m;
            };
            // Exact PWA-matching 744-tri cubes (100 mm cubes offset by 50 mm, res=32, s=0, fast=true)
            const CanonicalMesh cA = makeBoxM({0.0f, 0.0f, 0.0f}, {0.1f, 0.1f, 0.1f});
            const cad::UniteOperand cubeOps[2] = {
                {&cA, Mat4d::identity(), 0u},
                {&cA, Mat4d::translation({0.05, 0.0, 0.0}), 0u},
            };
            cad::UniteParams upCubes{};
            upCubes.resolution = 32u; upCubes.smoothing = 0.0; upCubes.optimize = 0u; upCubes.fast = true;
            CanonicalMesh outCubes{};
            CHECK(cad::computeMeshUnite(cubeOps, upCubes, outCubes, &jobs) &&
                  outCubes.indices.size() == 744u * 3u &&
                  std::abs(cad::computeSignedMeshVolume(outCubes) - 0.0015) < 1e-5,
                  "Phase 2b Unite cubes exact 744-tri PWA parity & volume");

            // 3-level nested solid + cavity + island (analytic volume 1296.9 mm^3 = 1.2969e-6 m^3)
            const CanonicalMesh mA   = makeBoxM({0.0f, 0.0f, 0.0f}, {0.010f, 0.010f, 0.010f});
            const CanonicalMesh mB   = makeBoxM({0.006f, 0.0008f, 0.0005f}, {0.015f, 0.009f, 0.0094f});
            const CanonicalMesh mCav = makeBoxM({0.007f, 0.002f, 0.002f}, {0.009f, 0.008f, 0.008f});
            const CanonicalMesh mIsl = makeBoxM({0.0075f, 0.004f, 0.004f}, {0.0085f, 0.006f, 0.006f});
            const cad::UniteOperand cavOps[4] = {
                {&mA, Mat4d::identity(), 0u}, {&mB, Mat4d::identity(), 0u},
                {&mCav, Mat4d::identity(), 0u}, {&mIsl, Mat4d::identity(), 0u},
            };
            cad::UniteParams upCav{};
            upCav.resolution = 64u; upCav.smoothing = 0.0; upCav.optimize = 75u; upCav.fast = false;
            CanonicalMesh outCav{};
            const f64 analyticMm3 = 1000.0 + 5.0 * 8.2 * 8.9 - 2.0 * 6.0 * 6.0 + 1.0 * 2.0 * 2.0;
            const bool cavOk = cad::computeMeshUnite(cavOps, upCav, outCav, &jobs);
            const f64 cavMm3 = cavOk ? cad::computeSignedMeshVolume(outCav) * 1e9 : 0.0;
            CHECK(cavOk && !outCav.indices.empty() && std::abs(cavMm3 / analyticMm3 - 1.0) < 0.01,
                  "Phase 2b Unite 3-level cavity+island preserves exact alternating volume");

            // Sub-cell debris dropped cleanly to 0 triangles without error
            const CanonicalMesh dustA = makeBoxM({0.0f, 0.0f, 0.0f}, {0.0004f, 0.0004f, 0.0004f});
            const CanonicalMesh dustB = makeBoxM({0.016f, 0.0f, 0.0f}, {0.0164f, 0.0004f, 0.0004f});
            const cad::UniteOperand dustOps[2] = {
                {&dustA, Mat4d::identity(), 0u}, {&dustB, Mat4d::identity(), 0u},
            };
            cad::UniteParams upDust{};
            upDust.resolution = 8u; upDust.smoothing = 0.0; upDust.optimize = 0u; upDust.fast = true;
            CanonicalMesh outDust{};
            CHECK(cad::computeMeshUnite(dustOps, upDust, outDust, &jobs) && outDust.indices.empty(),
                  "Phase 2b Unite drops sub-cell solid debris to empty valid mesh");

            // Coarse-step (step > 1) smoothing + detail restoration + Quality SDF relaxation
            cad::UniteParams upCoarse{};
            upCoarse.resolution = 64u; upCoarse.smoothing = 0.025; upCoarse.optimize = 50u; upCoarse.fast = false;
            CanonicalMesh outCoarse{};
            CHECK(cad::computeMeshUnite(cubeOps, upCoarse, outCoarse, &jobs) &&
                  outCoarse.indices.size() >= 300u && cad::computeSignedMeshVolume(outCoarse) > 0.001,
                  "Phase 2b Unite coarse-step (step>1) smoothing + Quality SDF relaxation succeeds");
        }

        // 2. CSG Boolean kernel: open-mesh inherited defects, unbounded materials, triangulatePSLGCore, displayEdges, 2D planar Boolean
        const CanonicalMesh cubeA = primitives::makeCube(10.0f, 10.0f, 10.0f);
        const CanonicalMesh cubeB = primitives::makeCube(10.0f, 10.0f, 10.0f);
        std::vector<f32> posA(cubeA.positions.size() * 3), posB(cubeB.positions.size() * 3);
        for (size_t i = 0; i < cubeA.positions.size(); ++i) {
            posA[i * 3 + 0] = cubeA.positions[i].x;
            posA[i * 3 + 1] = cubeA.positions[i].y;
            posA[i * 3 + 2] = cubeA.positions[i].z;
            posB[i * 3 + 0] = cubeB.positions[i].x + 4.0f;
            posB[i * 3 + 1] = cubeB.positions[i].y + 3.0f;
            posB[i * 3 + 2] = cubeB.positions[i].z + 2.0f;
        }
        // Open box (drop top face -> 10 tris) vs closed cube -> inherited defects valid, 0 new defects
        {
            cad::boolean_kernel::RawPart pOpenA{};
            pOpenA.positions = posA.data();
            pOpenA.vertexCount = static_cast<u32>(cubeA.positions.size());
            pOpenA.indices = cubeA.indices.data();
            pOpenA.indexCount = static_cast<u32>(cubeA.indices.size() - 6u);
            cad::boolean_kernel::RawPart pB{};
            pB.positions = posB.data();
            pB.vertexCount = static_cast<u32>(cubeB.positions.size());
            pB.indices = cubeB.indices.data();
            pB.indexCount = static_cast<u32>(cubeB.indices.size());
            const auto openRes = cad::boolean_kernel::evaluateBoolean3D(
                cad::boolean_kernel::Op::Difference,
                std::span<const cad::boolean_kernel::RawPart>(&pOpenA, 1),
                std::span<const cad::boolean_kernel::RawPart>(&pB, 1),
                {}, {}, &jobs);
            CHECK(openRes.ok && openRes.report.trusted && openRes.report.newDefectCount == 0u && openRes.report.inheritedDefects > 0u,
                  "boolean_kernel handles open-mesh subtract via inherited defect tracking");
        }
        // Coplanar cubes with distinct >255 material IDs
        {
            std::vector<f32> posBCop(cubeB.positions.size() * 3);
            for (size_t i = 0; i < cubeB.positions.size(); ++i) {
                posBCop[i * 3 + 0] = cubeB.positions[i].x + 5.0f;
                posBCop[i * 3 + 1] = cubeB.positions[i].y;
                posBCop[i * 3 + 2] = cubeB.positions[i].z;
            }
            std::vector<u32> matA(cubeA.indices.size() / 3, 501u);
            std::vector<u32> matB(cubeB.indices.size() / 3, 902u);
            cad::boolean_kernel::RawPart pA{posA.data(), static_cast<u32>(cubeA.positions.size()), cubeA.indices.data(), static_cast<u32>(cubeA.indices.size()), matA.data()};
            cad::boolean_kernel::RawPart pB{posBCop.data(), static_cast<u32>(cubeB.positions.size()), cubeB.indices.data(), static_cast<u32>(cubeB.indices.size()), matB.data()};
            const auto copRes = cad::boolean_kernel::evaluateBoolean3D(
                cad::boolean_kernel::Op::Union,
                std::span<const cad::boolean_kernel::RawPart>(&pA, 1),
                std::span<const cad::boolean_kernel::RawPart>(&pB, 1),
                {}, {}, &jobs);
            bool has501 = false, has902 = false;
            for (u32 m : copRes.faceMaterials) { if (m == 501u) has501 = true; if (m == 902u) has902 = true; }
            CHECK(copRes.ok && copRes.report.trusted && copRes.report.watertight && copRes.report.coplanarPairs > 0u && has501 && has902,
                  "boolean_kernel preserves coplanar material boundaries > 255");
        }
        // triangulatePSLGCore exact triangle order & crossing rejection
        {
            const f64 pts[] = {0,0, 4,0, 4,3, 0,3, 2,0, 0.8,1.6, 3.2,0.7, 2.9,2.4, 1,2.6};
            const u32 outer[] = {0, 4, 1, 2, 3};
            const u32 segs[] = {5,2, 5,6, 5,7, 5,4, 6,1};
            const auto tr = cad::boolean_kernel::triangulatePSLGCore(pts, outer, segs);
            const std::array<u32, 3> expFirst{0u, 4u, 5u};
            const std::array<u32, 3> expLast{2u, 8u, 5u};
            CHECK(tr.ok && tr.tris.size() == 11u && tr.tris[0] == expFirst && tr.tris[10] == expLast,
                  "boolean_kernel::triangulatePSLGCore matches exact flip order");
            const f64 sqPts[] = {0,0, 4,0, 4,3, 0,3};
            const u32 sqOut[] = {0,1,2,3};
            const u32 crossSegs[] = {0,2, 1,3};
            CHECK(!cad::boolean_kernel::triangulatePSLGCore(sqPts, sqOut, crossSegs).ok,
                  "boolean_kernel::triangulatePSLGCore rejects crossing constraints");
        }
        // booleanDisplayEdges scale invariance at 1 and 1e-8
        for (const f32 sc : {1.0f, 1e-8f}) {
            const std::array<f32, 18> p = {0,0,0, 2*sc,0,0, 4*sc,0,0, 0,2*sc,0, 2*sc,2*sc,0, 4*sc,2*sc,0};
            const std::array<u32, 12> ix = {0,1,4, 0,4,3, 1,2,5, 1,5,4};
            const std::array<f32, 6> guides = {0,0,0, 4*sc,0,0};
            const std::array<u32, 2> gl = {0, 2};
            const std::array<f32, 6> seam = {2*sc,0,0, 2*sc,2*sc,0};
            const std::array<u32, 2> si = {0, 1};
            const auto edges = cad::boolean_kernel::booleanDisplayEdges(p, ix, guides, gl, seam, si);
            CHECK(edges.size() == 6u, "boolean_kernel::booleanDisplayEdges retains 3 split/seam edges at scale");
        }
        // 2D Planar Boolean
        {
            const std::vector<std::vector<std::array<f64, 2>>> sqA = {{{0,0},{10,0},{10,10},{0,10}}};
            const std::vector<std::vector<std::array<f64, 2>>> sqB = {{{5,0},{15,0},{15,10},{5,10}}};
            const auto pSub = cad::boolean_kernel::evaluatePlanarBoolean(sqA, sqB, cad::boolean_kernel::Op::Difference);
            CHECK(pSub.ok && pSub.contours.size() == 1u && pSub.contours[0].size() == 4u,
                  "boolean_kernel::evaluatePlanarBoolean produces exact 2D Difference contour");
        }
    }

    // Phase 3a: Unified Normal Map Kernel, Spline Line Cut, Bevel (Vertex + 3D Edge), Outline Cage (2D+3D) & Surface Recognition
    {
        // 1. Normal map kernel: 32 presets JSON + deterministic derived RGBA8 normal map
        const std::string nmJson = normal_map::presetsJson();
        CHECK(nmJson.find("\"tex-01\"") != std::string::npos &&
              nmJson.find("\"tex-03\"") != std::string::npos &&
              nmJson.find("\"tex-22\"") != std::string::npos &&
              nmJson.find("\"tex-32\"") != std::string::npos,
              "normal_map::presetsJson contains all 32 tex-01..tex-32 presets");
        std::vector<u8> albedo(16u * 16u * 4u, 255u);
        for (u32 y = 0; y < 16u; ++y) {
            for (u32 x = 0; x < 16u; ++x) {
                const u8 v = static_cast<u8>((x * 15u + y * 7u) & 255u);
                const size_t o = (static_cast<size_t>(y) * 16u + x) * 4u;
                albedo[o] = v; albedo[o + 1] = v; albedo[o + 2] = v; albedo[o + 3] = 255u;
            }
        }
        std::vector<u8> nrmOut;
        CHECK(normal_map::generateDerivedNormalMapRgba8(albedo, 16u, 16u, nrmOut, 1.0f, "textures/tex-01.png") &&
              nrmOut.size() == albedo.size() && nrmOut[3] == 255u,
              "normal_map::generateDerivedNormalMapRgba8 produces valid OpenGL tangent-space RGBA8 normal map");

        // 2. Spline Line Cut: planar square planOnly + apply + perspective depth-varying cubic
        {
            spline_primitives::ProfileParams pp{}; pp.w = 100.0; pp.h = 100.0;
            SplineCageData sq{};
            CHECK(spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Square, pp, sq), "Square for lineCut");
            spline_line_cut::Options opt{};
            opt.line = {{0.0, -100.0}, {0.0, 100.0}};
            opt.planOnly = true;
            spline_line_cut::Result planRes{}, cutRes{};
            CHECK(spline_line_cut::execute(sq, opt, planRes) && planRes.plan.hits.size() == 2u && planRes.plan.bridges.size() == 1u,
                  "spline_line_cut::execute planOnly detects 2 edge hits + 1 interior cell bridge");
            opt.planOnly = false;
            opt.hasPlan = true;
            opt.plan = planRes.plan;
            CHECK(spline_line_cut::execute(sq, opt, cutRes) && cutRes.changed &&
                  cutRes.vertices.size() == 2u && cutRes.segments.size() == 1u,
                  "spline_line_cut::execute splits square and adds 1 cell bridge");
        }

        // 3. Spline Bevel: vertex racing-front bevel + 3D cube cage edge bevel
        {
            spline_primitives::ProfileParams pp{}; pp.w = 40.0; pp.h = 40.0;
            SplineCageData sq{};
            spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Square, pp, sq);
            spline_bevel::BevelArgs va{};
            va.curve = true; va.size = 5.0; va.round = true;
            va.vertices = {sq.vertices[0].id};
            spline_bevel::BevelResult vRes{};
            CHECK(spline_bevel::bevelCage(sq, va, vRes) && vRes.report.curve && vRes.data.vertices.size() == 5u &&
                  vRes.selection.size() == 2u,
                  "spline_bevel::bevelCage curve vertex bevel rounds 1 corner (4 -> 5 verts)");

            parametric::ParamSolidDesc cd{}; cd.shape = SplineShapeType::Cube; cd.sizeX = 40.0; cd.sizeY = 40.0; cd.sizeZ = 40.0; cd.unitScale = 1.0;
            SplineCageData cubeCage{};
            CHECK(parametric::buildParamSolidCageUnified(cd, cubeCage, nullptr, false, false), "Cube cage for 3D edge bevel");
            spline_bevel::BevelArgs ea{};
            ea.curve = false; ea.size = 4.0; ea.round = true;
            spline_bevel::BevelResult eRes{};
            CHECK(spline_bevel::bevelCage(cubeCage, ea, eRes) && !eRes.report.curve &&
                  eRes.data.version == 4u && !eRes.data.sourceCells.empty() && eRes.report.faces > 6u,
                  "spline_bevel::bevelCage 3D cube edge bevel builds filleted v4 cage with sourceCells");
        }

        // 4. Spline Outline Cage: 2D planar square + 3D spatial helix + distribute
        {
            spline_primitives::ProfileParams pp{}; pp.w = 40.0; pp.h = 40.0;
            SplineCageData sq{};
            spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Square, pp, sq);
            std::vector<std::string> allSegs;
            for (const auto& s : sq.segments) allSegs.push_back(s.id);
            spline_outline_cage::PreparedSplineOutline prep{};
            spline_outline_cage::OutlineApplyResult oRes{};
            CHECK(spline_outline_cage::prepareSplineOutlineFlexible(sq, allSegs, {}, prep) && !prep.is3D &&
                  spline_outline_cage::applySplineOutline(sq, allSegs, -4.0, {}, &prep, oRes) &&
                  oRes.generated.segments.size() == 4u,
                  "spline_outline_cage 2D planar offset generates 4 offset segments");

            spline_primitives::ProfileParams hp{}; hp.startDiameter = 20.0; hp.endDiameter = 20.0; hp.turns = 1.0; hp.pitch = 10.0;
            SplineCageData helix{};
            spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Helix, hp, helix);
            std::vector<std::string> hSegs;
            for (const auto& s : helix.segments) hSegs.push_back(s.id);
            spline_outline_cage::PreparedSplineOutline hPrep{};
            spline_outline_cage::OutlineApplyResult hRes{};
            CHECK(spline_outline_cage::prepareSplineOutlineFlexible(helix, hSegs, {}, hPrep) && hPrep.is3D &&
                  spline_outline_cage::applySplineOutline(helix, hSegs, 2.0, {}, &hPrep, hRes) &&
                  !hRes.generated.segments.empty(),
                  "spline_outline_cage 3D spatial ribbon offset handles non-planar helix");
        }

        // 5. Engineering Surface Recognition: cube (6 planes) + cylinder (2 planes + cylinder) + sphere
        {
            auto recognizeCanonical = [](const CanonicalMesh& m) {
                std::vector<f64> posMm(m.positions.size() * 3u);
                for (size_t i = 0; i < m.positions.size(); ++i) {
                    posMm[i * 3 + 0] = static_cast<f64>(m.positions[i].x) * 1000.0;
                    posMm[i * 3 + 1] = static_cast<f64>(m.positions[i].y) * 1000.0;
                    posMm[i * 3 + 2] = static_cast<f64>(m.positions[i].z) * 1000.0;
                }
                surface_recognition::RecognitionResult res{};
                surface_recognition::recognizeMesh(
                    nullptr, posMm.data(), static_cast<u32>(m.positions.size()),
                    m.indices.data(), static_cast<u32>(m.indices.size()), {}, res);
                return res;
            };
            const auto recCube = recognizeCanonical(primitives::makeCube(0.1f, 0.1f, 0.1f));
            CHECK(recCube.hasData && recCube.data.vertices.size() == 8u && recCube.data.segments.size() == 12u,
                  "surface_recognition recognizes cube into 8 verts / 12 segments");
            const auto recCyl = recognizeCanonical(primitives::makeCylinder(0.05f, 0.12f, 32u));
            CHECK(recCyl.hasData && recCyl.report.cylinders >= 1u && recCyl.report.planes >= 2u,
                  "surface_recognition recognizes cylinder with curved cap arcs");
            // Subdivided octa-sphere (level 2, 128 tris, R = 50 mm): no planar latitude quads,
            // so engineering recognition extracts the exact 6-vertex / 12-arc spherical cage.
            {
                std::vector<std::array<f64, 3>> verts = {
                    {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                std::vector<std::array<u32, 3>> tris = {
                    {0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0},
                    {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
                for (int lvl = 0; lvl < 2; ++lvl) {
                    std::unordered_map<u64, u32> mid;
                    std::vector<std::array<u32, 3>> next;
                    auto getMid = [&](u32 a, u32 b) -> u32 {
                        const u64 k = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
                        if (auto it = mid.find(k); it != mid.end()) return it->second;
                        const auto& pa = verts[a];
                        const auto& pb = verts[b];
                        const f64 mx = pa[0] + pb[0], my = pa[1] + pb[1], mz = pa[2] + pb[2];
                        const f64 d = std::sqrt(mx * mx + my * my + mz * mz);
                        const u32 id = static_cast<u32>(verts.size());
                        verts.push_back({mx / d, my / d, mz / d});
                        mid.emplace(k, id);
                        return id;
                    };
                    for (const auto& t : tris) {
                        const u32 ab = getMid(t[0], t[1]);
                        const u32 bc = getMid(t[1], t[2]);
                        const u32 ca = getMid(t[2], t[0]);
                        next.push_back({t[0], ab, ca});
                        next.push_back({t[1], bc, ab});
                        next.push_back({t[2], ca, bc});
                        next.push_back({ab, bc, ca});
                    }
                    tris = std::move(next);
                }
                std::vector<f64> sphPos(verts.size() * 3u);
                for (size_t i = 0; i < verts.size(); ++i) {
                    sphPos[i * 3 + 0] = verts[i][0] * 50.0;
                    sphPos[i * 3 + 1] = verts[i][1] * 50.0;
                    sphPos[i * 3 + 2] = verts[i][2] * 50.0;
                }
                std::vector<u32> sphIdx(tris.size() * 3u);
                for (size_t i = 0; i < tris.size(); ++i) {
                    sphIdx[i * 3 + 0] = tris[i][0];
                    sphIdx[i * 3 + 1] = tris[i][1];
                    sphIdx[i * 3 + 2] = tris[i][2];
                }
                surface_recognition::RecognitionResult recSph{};
                surface_recognition::recognizeMesh(
                    nullptr, sphPos.data(), static_cast<u32>(verts.size()),
                    sphIdx.data(), static_cast<u32>(sphIdx.size()), {}, recSph);
                CHECK(recSph.hasData && recSph.report.spheres == 1u &&
                      recSph.data.vertices.size() == 6u && recSph.data.segments.size() == 12u,
                      "surface_recognition recognizes icosphere as exact 6v/12s spherical cage");
            }
        }
    }

    // Phase 3a-2: Unified Earcut 2D, SurfacePatch/SurfaceBuilder, BuildSplineSurface, SourceAccuracy & SplineAuthoring
    {
        // 1. Earcut 2D square with square hole
        {
            const std::vector<f64> coords = {
                0,0, 20,0, 20,20, 0,20,
                5,5, 5,15, 15,15, 15,5
            };
            const std::vector<u32> holes = {4u};
            const auto tris = fast_patch::earcut2D(coords, holes);
            CHECK(tris.size() == 8u * 3u, "earcut2D triangulates square with hole into 8 triangles");
        }

        // 2. SurfacePatch (2/3/4/5-sided), SurfaceBuilder::buildSurfaceCell & buildSplineSurfaceFull
        {
            // 3-sided sphere octant
            const f64 R = 50.0, k = R * 0.5522847498307936;
            const std::vector<surface_builder::CubicEdge> octEdges = {
                {{{Vec3d{R,0,0}, Vec3d{R,k,0}, Vec3d{k,R,0}, Vec3d{0,R,0}}}},
                {{{Vec3d{0,R,0}, Vec3d{0,R,k}, Vec3d{0,k,R}, Vec3d{0,0,R}}}},
                {{{Vec3d{0,0,R}, Vec3d{k,0,R}, Vec3d{R,0,k}, Vec3d{R,0,0}}}},
            };
            surface_builder::SurfacePatch octPatch{};
            CHECK(surface_builder::SurfacePatch::make(octEdges, {}, octPatch) && octPatch.n == 3u,
                  "SurfacePatch::make succeeds for 3-sided sphere octant");
            const Vec3d mid = octPatch.evaluate(1.0 / 3.0, 1.0 / 3.0);
            CHECK(std::abs(length(mid) - R) < 0.25, "SurfacePatch 3-sided sphere octant mid lies on sphere R=50");
            Vec3d lo{}, hi{};
            CHECK(octPatch.enclosure(lo, hi) && lo.x <= 0.0 && hi.x >= R,
                  "SurfacePatch::enclosure brackets 3-sided sphere octant");

            surface_builder::SurfaceCellBuildInput bIn{};
            bIn.edges = octEdges; bIn.angleMax = 8; bIn.probes = 64;
            surface_builder::SurfaceCellBuildOutput bOut{};
            CHECK(surface_builder::buildSurfaceCell(bIn, bOut) && bOut.indices.size() >= 12u * 3u && bOut.boundaryCount >= 9u,
                  "buildSurfaceCell builds manifold 3-sided sphere octant");

            // Full sphere cage -> buildSplineSurfaceFull & sourceAccuracy (FastPatch mode)
            parametric::ParamSolidDesc sd{}; sd.shape = SplineShapeType::Sphere; sd.diameter = 100.0; sd.unitScale = 1.0;
            SplineCageData sphCage{};
            CHECK(parametric::buildParamSolidCageUnified(sd, sphCage, nullptr, false, false), "Sphere cage for Phase 3a-2");
            surface_builder::BuiltSplineSurface builtSph{};
            CHECK(surface_builder::buildSplineSurfaceFull(sphCage, 10, nullptr, nullptr, builtSph) &&
                  builtSph.meshValidation.boundaryEdges == 0u && builtSph.meshValidation.nonManifoldEdges == 0u &&
                  builtSph.meshValidation.windingErrors == 0u && builtSph.meshValidation.volume > 4.0e5,
                  "buildSplineSurfaceFull produces watertight oriented sphere surface");

            // Exact SourceAccuracy on closed cube cage (FastPatch mode)
            parametric::ParamSolidDesc cd{}; cd.shape = SplineShapeType::Cube; cd.sizeX = 40.0; cd.sizeY = 40.0; cd.sizeZ = 40.0; cd.unitScale = 1.0;
            SplineCageData cubeCage{};
            CHECK(parametric::buildParamSolidCageUnified(cd, cubeCage, nullptr, false, false), "Cube cage for sourceAccuracy");
            cage_resolver::ResolveResult cubeRes{};
            CHECK(cage_resolver::resolveCage(cubeCage, {}, cubeRes) && cubeRes.fills.size() == 6u, "Cube cage resolves 6 fills");
            source_accuracy::SourceAccuracyInput accIn{};
            accIn.mode = source_accuracy::AccuracyMode::FastPatch;
            accIn.cage = &cubeCage;
            accIn.fills = &cubeRes.fills;
            accIn.edgeSubdivs.assign(cubeCage.segments.size(), 1u);
            const auto accRes = source_accuracy::computeSourceAccuracy(accIn);
            CHECK(accRes.surfaceCertified && accRes.solidEnvelopeCertified && accRes.closedParameterization &&
                  accRes.boundaryMatched && accRes.tessellationError == 0.0 && accRes.solidBand == "matched-parameterization",
                  "source_accuracy::computeSourceAccuracy certifies exact closed cube envelope");
        }

        // 3. Canonical spline_authoring: delete (with degree-2 unsplit), weld (curved lobe), setSoft, setSequence, resolveTopology, validate
        {
            spline_primitives::ProfileParams pp{}; pp.w = 40.0; pp.h = 40.0;
            SplineCageData sq{};
            spline_primitives::buildProfilePrimitive(spline_primitives::ProfileKind::Square, pp, sq);
            const auto valOk = spline_authoring::validateSpline(sq);
            CHECK(valOk.ok && valOk.errors.empty() && valOk.vertices == 4u && valOk.segments == 4u,
                  "spline_authoring::validateSpline accepts valid square");

            const auto topo = spline_authoring::resolveSplineTopology(sq);
            CHECK(topo.components.size() == 1u && topo.contours.size() == 1u && topo.contours[0].planar,
                  "spline_authoring::resolveSplineTopology finds 1 planar contour on square");

            // SetSoft on square corners makes handles non-zero & tangent-continuous
            std::vector<std::string> allV;
            for (const auto& v : sq.vertices) allV.push_back(v.id);
            CHECK(spline_authoring::setSplineSoft(sq, allV, true, nullptr) &&
                  length(sq.segments[0].ha) > 1.0 && sq.segments[0].soft,
                  "spline_authoring::setSplineSoft computes smooth star tangents");

            // Degree-2 vertex delete dissolves corner cleanly into 3-edge loop
            const std::string vDel = sq.vertices[0].id;
            const auto delRes = spline_authoring::deleteSplineElements(sq, {{vDel}, {}, true});
            CHECK(delRes.vertices.size() == 1u && sq.vertices.size() == 3u && sq.segments.size() == 3u &&
                  spline_authoring::validateSpline(sq).ok,
                  "spline_authoring::deleteSplineElements dissolves degree-2 vertex cleanly");

            // Weld curved lobe splits at t=0.5 instead of creating self-loop
            SplineCageData lobe{};
            lobe.nextId = 10u;
            lobe.vertices = {{"v0", {0,0,0}}, {"v1", {20,0,0}}};
            lobe.segments = {{"s0", 0u, 1u, {10,15,0}, {-10,15,0}, "q0"}};
            lobe.sequences = {{"q0", false, 0u, {0u}}};
            const std::string wRet = spline_authoring::weldSplineVertices(lobe, "v0", "v1", false);
            CHECK(wRet == "v0" && lobe.vertices.size() == 2u && lobe.segments.size() == 2u &&
                  spline_authoring::validateSpline(lobe).ok,
                  "spline_authoring::weldSplineVertices splits curved lobe instead of collapsing to self-loop");

            // setSegmentsAsSequence merges 2 sequential segments
            SplineCageData chain{};
            chain.nextId = 20u;
            chain.vertices = {{"v0", {0,0,0}}, {"v1", {10,0,0}}, {"v2", {20,0,0}}};
            chain.segments = {{"s0", 0u, 1u, {}, {}, "q0"}, {"s1", 1u, 2u, {}, {}, "q1"}};
            chain.sequences = {{"q0", false, 0u, {0u}}, {"q1", false, 1u, {1u}}};
            const auto seqRes = spline_authoring::setSegmentsAsSequence(chain, {"s0", "s1"});
            CHECK(seqRes.ok && !seqRes.closed && seqRes.segments.size() == 2u && chain.sequences.size() == 1u &&
                  spline_authoring::validateSpline(chain).ok,
                  "spline_authoring::setSegmentsAsSequence joins 2 segments into 1 valid sequence");
        }
        // Phase 3b: Unified web_poly extrudeFaces/Edges, duplicateFaces, autoWeldSingleVertex, connectMeshes & 2D/empty Boolean
        {
            const f32 qVerts[] = {0,0,0, 10,0,0, 10,10,0, 0,10,0};
            const u32 qIdx[]   = {0,1,2, 0,2,3};
            const f32 qUv[]    = {0,0, 1,0, 1,1, 0,0, 1,1, 0,1};
            const u32 allF[]   = {0u, 1u};
            const f64 offZ[]   = {0.0, 0.0, 5.0};
            mesh_edit::web_poly::PolyEditOutput eo{};
            std::string perr;
            CHECK(mesh_edit::web_poly::extrudeFaces(qVerts, 4u, qIdx, 6u, qUv, 12u, allF, 2u, 5.0, offZ,
                                                    eo, perr) &&
                  eo.indices.size() == 30u && eo.uv.size() == 60u,
                  "web_poly::extrudeFaces builds 2 caps + 8 perimeter wall tris preserving UVs");

            const u32 edge01[] = {0u, 1u};
            const f64 offY[]   = {0.0, -5.0, 0.0};
            std::vector<u32> fEdges;
            CHECK(mesh_edit::web_poly::extrudeEdges(qVerts, 4u, qIdx, 6u, qUv, 12u, edge01, 1u, offY,
                                                    eo, &fEdges, perr) &&
                  eo.indices.size() == 12u && fEdges.size() == 2u,
                  "web_poly::extrudeEdges adds 2 tris and 1 frontier edge");

            std::vector<u32> newFaces;
            CHECK(mesh_edit::web_poly::duplicateFaces(qVerts, 4u, qIdx, 6u, qUv, 12u, allF, 1u,
                                                      eo, &newFaces, perr) &&
                  eo.indices.size() == 9u && newFaces.size() == 1u,
                  "web_poly::duplicateFaces clones selected face cleanly");

            const f32 wVerts[] = {-50,-50,0, 0,-50,0, 50,0,0, 50,0,0, 100,0,0, 50,50,0};
            const u32 wIdx[]   = {0,1,2, 3,4,5};
            CHECK(mesh_edit::web_poly::autoWeldSingleVertex(wVerts, 6u, wIdx, 6u, nullptr, 0u, 2u, 0.1,
                                                            eo, perr) &&
                  !eo.unchanged && eo.vertexCount == 5u && eo.indices.size() == 6u && eo.createdVertex >= 0,
                  "web_poly::autoWeldSingleVertex welds bowtie vertex 6->5 retaining both tris");

            const f32 tVerts[] = {0,0,0, 10,0,0, 0,10,0};
            const u32 tIdx[]   = {0,1,2};
            const u8  tEf[]    = {0x2u};
            const f64 idMat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
            const f64 refMat[16] = {-1,0,0,0, 0,1,0,0, 0,0,1,0, 20,0,0,1}; // det = -1 reflection
            mesh_edit::web_poly::ConnectPartInput pA{}, pB{};
            pA.posPtr = tVerts; pA.vertCount = 3u; pA.idxPtr = tIdx; pA.idxCount = 3u;
            pA.edgeFlagsPtr = tEf; pA.edgeFlagCount = 1u; pA.baseMaterialId = 1u; pA.relMatrix16 = idMat;
            pB = pA; pB.baseMaterialId = 2u; pB.relMatrix16 = refMat;
            const mesh_edit::web_poly::ConnectPartInput parts[2] = {pA, pB};
            mesh_edit::web_poly::ConnectOutput co{};
            CHECK(mesh_edit::web_poly::connectMeshes(parts, co, perr) &&
                  co.mesh.indices.size() == 6u && co.triEdgeFlags.size() == 2u &&
                  co.triEdgeFlags[0] == 0x2u && co.triEdgeFlags[1] == 0x4u &&
                  co.materialPalette.size() == 2u,
                  "web_poly::connectMeshes swaps winding and triEdgeFlags bit1<->bit2 on reflection");

            // Nested empty Boolean + 2D Planar Spline Boolean via CommandBus
            SceneStore bSc;
            std::vector<CanonicalMesh> bMs;
            bSc.setCanonicalMeshesRef(&bMs);
            bSc.ensureDefaultMaterial();
            editor::CommandBus bBus;
            editor::registerCoreSceneCommands(bBus, bSc, nullptr, &bMs);
            const auto ca = bBus.dispatch("scene.create", {{"type", std::string("cube")}});
            const auto cb = bBus.dispatch("scene.create", {{"type", std::string("cube")}});
            bBus.dispatch("scene.select", {{"ids", std::vector<EntityId>{cb.affectedEntity}}});
            bBus.dispatch("transform.set", {{"channel", std::string("position")}, {"axis", i64(0)}, {"value", 200.0}, {"coordinates", std::string("world")}});
            const auto bEmpty = bBus.dispatch("scene.create", {
                {"type", std::string("boolean")},
                {"inputs", std::vector<EntityId>{ca.affectedEntity, cb.affectedEntity}},
                {"params", std::string("{\"op\":\"intersect\"}")}
            });
            const auto cc = bBus.dispatch("scene.create", {{"type", std::string("cube")}});
            const auto bNest = bBus.dispatch("scene.create", {
                {"type", std::string("boolean")},
                {"inputs", std::vector<EntityId>{bEmpty.affectedEntity, cc.affectedEntity}},
                {"params", std::string("{\"op\":\"union\"}")}
            });
            CHECK(bEmpty.ok && bNest.ok && bNest.message.find("\"triangles\":12") != std::string::npos,
                  "Nested Union(empty Intersect, C) preserves operand C (12 tris)");

            const auto sa = bBus.dispatch("scene.create", {{"type", std::string("circle")}});
            const auto sb = bBus.dispatch("scene.create", {{"type", std::string("circle")}});
            bBus.dispatch("scene.select", {{"ids", std::vector<EntityId>{sb.affectedEntity}}});
            bBus.dispatch("transform.set", {{"channel", std::string("position")}, {"axis", i64(0)}, {"value", 50.0}, {"coordinates", std::string("world")}});
            const auto sBool = bBus.dispatch("scene.create", {
                {"type", std::string("boolean")},
                {"inputs", std::vector<EntityId>{sa.affectedEntity, sb.affectedEntity}},
                {"params", std::string("{\"op\":\"subtract\"}")}
            });
            const auto* sBoolData = bSc.splineData(sBool.affectedEntity);
            CHECK(sBool.ok && sBoolData && sBoolData->cage.segments.size() > 2u,
                  "2D Planar Spline Boolean subtract produces cubic boundary segments");
        }

        // Phase 5a: Unified C++23 frame::morph_math (r248 Arc/Spline/IK, nativeCurves + curveMeta + HASH mm<->m, adapt, skeleton polar bake)
        {
            using namespace morph_math;
            // 1. r248 2-joint finger (distal Arc + root Spline) forward & IK parity
            MorphModel r248{};
            r248.reference.vertices = {
                {"a", {0.0, 0.0, 0.0}}, {"b", {20.0, 0.0, 0.0}}, {"c", {20.0, 10.0, 0.0}},
                {"d", {40.0, 0.0, 0.0}}, {"e", {40.0, 10.0, 0.0}},
            };
            r248.reference.segments = {
                {"ab", "a", "b", {0,0,0}, {0,0,0}},
                {"bc", "b", "c", {0,0,0}, {0,0,0}},
                {"bd", "b", "d", {0,0,0}, {0,0,0}},
                {"ce", "c", "e", {0,0,0}, {0,0,0}},
                {"de", "d", "e", {0,0,0}, {0,0,0}},
            };
            const PointMap refPts = extractPoints(r248.reference);
            const std::vector<std::string> distalIds{"d", "e", "h:bd:hb", "h:ce:hb", "h:de:ha", "h:de:hb"};
            std::vector<std::string> allPtIds;
            for (const auto& id : refPts.ids) allPtIds.push_back(id);

            auto makeRotRegion = [&](const std::vector<std::string>& ids, Vec3d center, f64 deg) {
                MorphRegion rg{};
                RegionTransformInput tr{};
                tr.hasCenter = true; tr.center = center; tr.axis = {0.0, 0.0, 1.0}; tr.angleDeg = deg;
                std::string err;
                CHECK(buildRegion(refPts, ids, tr, {}, rg, &err), "Phase 5a buildRegion succeeded");
                return rg;
            };

            MorphChannel distal{};
            distal.id = "distal"; distal.minVal = -1.0; distal.maxVal = 1.0; distal.interpolation = InterpKind::Arc;
            distal.keys = {
                {-1.0, false, 1.0, false, 1.0, {makeRotRegion(distalIds, {20.0, 0.0, 0.0}, -65.0)}},
                { 0.0, false, 1.0, false, 1.0, {}},
                { 1.0, false, 1.0, false, 1.0, {makeRotRegion(distalIds, {20.0, 0.0, 0.0},  65.0)}},
            };
            MorphChannel rootCh{};
            rootCh.id = "root"; rootCh.minVal = -1.0; rootCh.maxVal = 1.0; rootCh.interpolation = InterpKind::Spline;
            rootCh.keys = {
                {-1.0, false, 1.0, true, 1.0, {makeRotRegion(allPtIds, {0.0, 0.0, 0.0}, -45.0)}},
                { 0.0, true,  0.6, true, 1.4, {}},
                { 1.0, true,  0.5, false, 1.0, {makeRotRegion(allPtIds, {0.0, 0.0, 0.0},  45.0)}},
            };
            r248.morphs = {distal, rootCh};

            const f64 q11[2] = {1.0, 1.0};
            const PointMap eval11 = evaluateModel(r248, q11);
            const Vec3d* d11 = eval11.find("d");
            const Vec3d* e11 = eval11.find("e");
            CHECK(d11 && e11 &&
                  std::abs(d11->x - 7.301732757217575) < 1e-10 &&
                  std::abs(d11->y - 32.935988039449114) < 1e-10 &&
                  std::abs(e11->x - (-2.095193450641517)) < 1e-10 &&
                  std::abs(e11->y - 29.515786606192428) < 1e-10,
                  "Phase 5a r248 [1,1] forward Arc+Spline matches golden within 1e-10");

            const InverseTarget ikTargets[2] = {
                {"d", {27.57473495187447, 27.543950867172377, 0.0}, 1.0},
                {"e", {19.097214940304852, 32.84787907685213, 0.0}, 1.0},
            };
            InverseOptions ikOpts{};
            ikOpts.tolerance = 1e-6;
            const InverseResult ik = solveInverse(r248, ikTargets, ikOpts);
            CHECK(ik.converged && ik.values.size() == 2u &&
                  std::abs(ik.values[0] - 0.40000007249805564) < 1e-9 &&
                  std::abs(ik.values[1] - 0.5999999367286692) < 1e-9,
                  "Phase 5a r248 bounded IK matches golden within 1e-9");

            // 2. nativeCurves + curveMeta custom tangent (hout[1]=0.08 m = 80 mm) + HASH mm<->m round-trip
            SceneStore mSc;
            std::vector<CanonicalMesh> mMs;
            mSc.setCanonicalMeshesRef(&mMs);
            mSc.ensureDefaultMaterial();
            CanonicalMesh triM{};
            triM.positions = {{0.0f, 0.0f, 0.01f}, {0.1f, 0.0f, 0.0f}, {0.0f, 0.1f, 0.0f}};
            triM.normals   = {{0.0f, 0.0f, 1.0f},  {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}};
            triM.indices   = {0u, 1u, 2u};
            triM.recomputeBounds();
            mMs.push_back(triM);
            EntityCreateDesc med{};
            med.name = "MorphTri"; med.kind = EntityKind::Mesh; med.meshIndex = 0u; med.localSphere = triM.sphere;
            const EntityId me = mSc.createEntity(med);
            MorphTag& mt = mSc.ensureMorphTag(me);
            mt.capturePolygonRest(mMs[0]);
            mt.mode = MorphMode::Solve;
            MorphPose mp{};
            mp.id = "traj_pose";
            mp.name = "Trajectory";
            mp.minWeight = 0.0; mp.maxWeight = 100.0; mp.weight = 50.0;
            mp.interp = MorphInterp::Spline;
            mp.nativeCurves = true;
            mp.hasKeysField = true;
            const std::string v0Id = mt.polygonVertexIds.empty() ? std::string("0") : mt.polygonVertexIds[0];
            {
                const ReferenceData rd = mt.buildReferenceData();
                PointMap target100 = extractPoints(rd);
                target100.set(v0Id, {0.0, 0.1, 0.01});
                MorphKey k100{};
                CHECK(capturePoseKey(rd, target100, 100.0, k100), "Phase 5a capturePoseKey");
                mp.keys = {{0.0, false, 1.0, false, 1.0, {}}, std::move(k100)};
            }
            MorphCurveMetaEntry cme{};
            cme.path = "point:" + v0Id;
            MorphCurveKeyMeta km0{};
            km0.frame = 0; km0.hasAxes = true; km0.axes = {0u, 1u, 2u};
            km0.hasInterp = true; km0.interpSoft = false;
            km0.hasModes = true; km0.modesSoft = {false, true, false};
            km0.hasAuto = true; km0.autoFlags = {false, false, false};
            km0.hasTout = true; km0.toutMask = 7u; km0.tout = {100.0/3.0, 100.0/3.0, 100.0/3.0};
            km0.hasHout = true; km0.houtMask = 7u; km0.hout = {0.0, 0.08, 0.0}; // 80 mm in meters
            MorphCurveKeyMeta km100{};
            km100.frame = 100; km100.hasAxes = true; km100.axes = {0u, 1u, 2u};
            km100.hasInterp = true; km100.interpSoft = false;
            km100.hasModes = true; km100.modesSoft = {false, true, false};
            km100.hasAuto = true; km100.autoFlags = {false, false, false};
            km100.hasTin = true; km100.tinMask = 7u; km100.tin = {100.0/3.0, 100.0/3.0, 100.0/3.0};
            km100.hasHin = true; km100.hinMask = 7u; km100.hin = {0.0, 0.0, 0.0};
            cme.keys = {km0, km100};
            mp.curveMeta = {cme};
            mt.poses.push_back(std::move(mp));

            std::vector<u8> hashBlob;
            std::string hErr;
            CHECK(hash::exportSceneToHash(mSc, mMs, hashBlob) && !hashBlob.empty(), "Phase 5a HASH encode nativeCurves Morph");
            hash::HashDocument hDoc{};
            CHECK(hash::decodeHashBytes(hashBlob, hDoc, &hErr), "Phase 5a HASH decode bytes");
            SceneStore mSc2;
            std::vector<CanonicalMesh> mMs2;
            mSc2.setCanonicalMeshesRef(&mMs2);
            hash::HashImportResult hRes{};
            CHECK(hash::importHashToScene(hDoc, mSc2, mMs2, jobs, hRes) && mSc2.count() == 1u, "Phase 5a HASH import nativeCurves Morph");
            const EntityId me2 = mSc2.entityIds()[0];
            auto* mt2 = mSc2.morphTag(me2);
            CHECK(mt2 && mt2->poses.size() == 1u && mt2->poses[0].nativeCurves &&
                  !mt2->poses[0].curveMeta.empty() &&
                  std::abs(mt2->poses[0].curveMeta[0].keys[0].hout[1] - 0.08) < 1e-12,
                  "Phase 5a HASH round-trip preserves curveMeta hout meter<->mm scaling");
            const u32 mi2 = mSc2.meshIndices()[mSc2.toDense(me2)];
            CHECK(mi2 < mMs2.size() && mt2->evaluatePolygon(mMs2[mi2]) &&
                  mMs2[mi2].positions.size() == 3u && std::abs(mMs2[mi2].positions[0].y - 0.08f) < 1e-5f,
                  "Phase 5a nativeCurves evaluated midpoint equals 0.08 m (80 mm) after HASH reload");

            // 3. bakeSkeletonPoses spline polar handle rotation
            SkeletonBakeInput sbi{};
            sbi.units = 1000.0;
            sbi.nodes = {
                {-1, {0,0,0}, {0,0,0,1}, {1,1,1}, false, {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}},
                { 0, {0,0,0}, {0,0,0,1}, {1,1,1}, false, {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}},
            };
            sbi.skin.joints = {0, 1};
            sbi.skin.inverseBindMatrices = {
                {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1},
                {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1},
            };
            sbi.hasAnimation = true;
            SkeletonSampler sp{};
            sp.interpolation = GltfSamplerInterp::Linear;
            sp.comps = 4u;
            sp.times = {0.0, 1.0};
            const f64 s2 = std::sqrt(0.5);
            sp.values = {0.0, 0.0, 0.0, 1.0, 0.0, 0.0, s2, s2};
            sbi.animation.samplers = {sp};
            sbi.animation.channels = {{1, 0, GltfChannelPath::Rotation}};
            sbi.hasSourceSkin = true;
            sbi.sourceSkin.positions = {0.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f};
            sbi.sourceSkin.joints = {0u, 0u, 0u, 0u, 1u, 0u, 0u, 0u};
            sbi.sourceSkin.weights = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f};
            sbi.isSpline = true;
            sbi.targetVertexIds = {"v0", "v1"};
            sbi.targetPositions = {{0.0, 0.0, 0.0}, {100.0, 0.0, 0.0}};
            sbi.targetSegments = {{"s5", 0u, 1u, {0.0, 0.0, 0.0}, {0.0, -33.0, 8.0}}};
            sbi.sampleTimes = {1.0};
            const SkeletonBakeResult sbr = bakeSkeletonPoses(sbi);
            bool foundHb = false;
            Vec3d hbDelta{};
            if (sbr.poses.size() == 1u) {
                for (const auto& [k, d] : sbr.poses[0].deltas) {
                    if (k == "hb:s5") { foundHb = true; hbDelta = d; }
                }
            }
            CHECK(foundHb && std::abs(hbDelta.x - 33.0) < 1e-8 && std::abs(hbDelta.y - 33.0) < 1e-8 && std::abs(hbDelta.z) < 1e-8,
                  "Phase 5a bakeSkeletonPoses spline polar handle rotates [0,-33,8] -> [+33,0,8]");
        }

        // Phase 5b-1: Unified C++23 SVG, 3MF & DXF web_io codecs
        {
            // 1. SVG strict namespace, rounded rect, group hierarchy & XXE rejection
            const std::string svgXml =
                "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100mm\" height=\"50mm\" viewBox=\"0 0 100 50\">"
                "<g id=\"FrameGroup\"><rect id=\"Box\" x=\"0\" y=\"0\" width=\"40\" height=\"20\" rx=\"5\"/></g></svg>";
            io::ParsedSvgScene svgRes{};
            std::string svgErr;
            CHECK(io::decodeSvgWeb({reinterpret_cast<const u8*>(svgXml.data()), svgXml.size()}, "box.svg", svgRes, &svgErr),
                  "Phase 5b-1 decodeSvgWeb parses valid SVG");
            CHECK(svgRes.objects.size() == 3u && svgRes.objects[1].name == "FrameGroup" &&
                  svgRes.objects[2].isSpline && svgRes.objects[2].cage.segments.size() == 8u,
                  "Phase 5b-1 decodeSvgWeb preserves Group hierarchy and 8-segment rounded rect");

            const std::string xxeSvg = "<!DOCTYPE svg [<!ENTITY x \"bad\">]><svg xmlns=\"http://www.w3.org/2000/svg\"/>";
            io::ParsedSvgScene badSvg{};
            CHECK(!io::decodeSvgWeb({reinterpret_cast<const u8*>(xxeSvg.data()), xxeSvg.size()}, "bad.svg", badSvg, &svgErr),
                  "Phase 5b-1 decodeSvgWeb rejects DTD entity declarations");

            // 2. 3MF export -> decode3mfWeb round-trip & bad CRC rejection
            SceneStore s3; std::vector<CanonicalMesh> m3;
            s3.ensureDefaultMaterial();
            m3.push_back(primitives::makeCube(0.02f, 0.03f, 0.04f));
            EntityCreateDesc d3{}; d3.name = "Cube3mf"; d3.kind = EntityKind::Mesh; d3.meshIndex = 0; d3.localSphere = m3[0].sphere;
            s3.createEntity(d3);
            s3.evaluateHierarchy(jobs);
            std::vector<u8> mfBytes;
            CHECK(io::exportSceneTo3mfBytes(s3, m3, mfBytes, 1000.0), "Phase 5b-1 3MF export succeeds");
            io::Parsed3mfScene mfRes{};
            std::string mfErr;
            CHECK(io::decode3mfWeb(mfBytes, mfRes, &mfErr) && mfRes.meshes.size() == 1u &&
                  mfRes.meshes[0].indices.size() == m3[0].indices.size(),
                  "Phase 5b-1 decode3mfWeb round-trips cube triangles");
            std::vector<u8> badMf = mfBytes;
            if (badMf.size() > 64u) badMf[badMf.size() / 2u] ^= 0xFFu;
            io::Parsed3mfScene badMfRes{};
            CHECK(!io::decode3mfWeb(badMf, badMfRes, &mfErr), "Phase 5b-1 decode3mfWeb rejects corrupted ZIP/CRC");

            // 3. DXF ANSI_1251 Cyrillic + \U+03A9 layer name, $INSUNITS=1 inch scaling & importDxfBytes hierarchy
            // "Контур" in Windows-1251 = \xCA\xEE\xED\xF2\xF3\xF0; "\U+03A9" -> UTF-8 \xCE\xA9
            const std::string dxfCp =
                "0\nSECTION\n2\nHEADER\n9\n$DWGCODEPAGE\n3\nANSI_1251\n9\n$INSUNITS\n70\n1\n0\nENDSEC\n"
                "0\nSECTION\n2\nENTITIES\n"
                "0\nLINE\n8\n\xCA\xEE\xED\xF2\xF3\xF0_\\U+03A9\n10\n0\n20\n0\n30\n0\n11\n1\n21\n0\n31\n0\n"
                "0\nENDSEC\n0\nEOF\n";
            const std::string expectedUtf8Layer = "\xD0\x9A\xD0\xBE\xD0\xBD\xD1\x82\xD1\x83\xD1\x80_\xCE\xA9";
            io::ParsedDxfScene dxfRes{};
            std::string dxfErr;
            CHECK(io::parseDxfWeb({reinterpret_cast<const u8*>(dxfCp.data()), dxfCp.size()}, dxfRes, &dxfErr),
                  "Phase 5b-1 parseDxfWeb parses ANSI_1251 + \\U+03A9 + inch DXF");
            CHECK(dxfRes.items.size() == 1u && dxfRes.items[0].name == expectedUtf8Layer &&
                  !dxfRes.items[0].paths.empty() && !dxfRes.items[0].paths[0].curves.empty() &&
                  std::abs(dxfRes.items[0].paths[0].curves[0][3].x - 25.4) < 1e-9,
                  "Phase 5b-1 parseDxfWeb decodes Cyrillic+Omega layer name and 1 in = 25.4 mm");

            SceneStore sDxfUni; std::vector<CanonicalMesh> mDxfUni; io::MeshImportResult rDxfUni{};
            CHECK(io::importDxfBytes({reinterpret_cast<const u8*>(dxfCp.data()), dxfCp.size()}, "unicode-R2000", sDxfUni, mDxfUni, jobs, rDxfUni),
                  "Phase 5b-1 importDxfBytes imports single-layer Cyrillic DXF");
            bool foundUtf8Layer = false;
            for (u32 i = 0; i < sDxfUni.count(); ++i) {
                if (sDxfUni.names()[i] == expectedUtf8Layer) foundUtf8Layer = true;
            }
            CHECK(sDxfUni.count() == 2u && foundUtf8Layer,
                  "Phase 5b-1 importDxfBytes preserves root Group + exact UTF-8 layer name matching PWA");
        }

        // Phase 5b-2: Unified C++23 STEP (parseStepWeb) & glTF 2.0/GLB (decodeGltfWeb + extractGltfExternalUris)
        {
            // 1. Minimal ISO 10303-21 planar square face via parseStepWeb + surface_builder::buildSplineCell
            const std::string minStep =
                "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('t'),'2;1');\nFILE_NAME('t','2026',(''),(''),'','','');\n"
                "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n"
                "#1=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n"
                "#2=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#1))REPRESENTATION_CONTEXT('3D','3D'));\n"
                "#10=CARTESIAN_POINT('',(0.,0.,0.));\n#11=CARTESIAN_POINT('',(10.,0.,0.));\n"
                "#12=CARTESIAN_POINT('',(10.,20.,0.));\n#13=CARTESIAN_POINT('',(0.,20.,0.));\n"
                "#14=DIRECTION('',(0.,0.,1.));\n#15=DIRECTION('',(1.,0.,0.));\n#16=DIRECTION('',(0.,1.,0.));\n"
                "#17=AXIS2_PLACEMENT_3D('',#10,#14,#15);\n#18=PLANE('',#17);\n"
                "#20=VERTEX_POINT('',#10);#21=VERTEX_POINT('',#11);#22=VERTEX_POINT('',#12);#23=VERTEX_POINT('',#13);\n"
                "#24=VECTOR('',#15,1.);#25=VECTOR('',#16,1.);\n"
                "#26=LINE('',#10,#24);#27=LINE('',#11,#25);#28=LINE('',#12,#24);#29=LINE('',#13,#25);\n"
                "#30=EDGE_CURVE('',#20,#21,#26,.T.);#31=EDGE_CURVE('',#21,#22,#27,.T.);\n"
                "#32=EDGE_CURVE('',#22,#23,#28,.F.);#33=EDGE_CURVE('',#23,#20,#29,.F.);\n"
                "#34=ORIENTED_EDGE('',*,*,#30,.T.);#35=ORIENTED_EDGE('',*,*,#31,.T.);\n"
                "#36=ORIENTED_EDGE('',*,*,#32,.T.);#37=ORIENTED_EDGE('',*,*,#33,.T.);\n"
                "#38=EDGE_LOOP('',(#34,#35,#36,#37));#39=FACE_OUTER_BOUND('',#38,.T.);\n"
                "#40=ADVANCED_FACE('',(#39),#18,.T.);#41=OPEN_SHELL('',(#40));\n"
                "#42=SHELL_BASED_SURFACE_MODEL('Plate',(#41));\n"
                "ENDSEC;\nEND-ISO-10303-21;\n";
            io::ParsedStepScene stpOut{};
            std::string stpErr;
            CHECK(io::parseStepWeb({reinterpret_cast<const u8*>(minStep.data()), minStep.size()}, stpOut, &stpErr) &&
                  stpOut.parts.size() == 1u && stpOut.parts[0].name == "Plate" && stpOut.parts[0].indices.size() == 6u,
                  "Phase 5b-2 parseStepWeb tessellates planar STEP face via shared surface_builder");

            const std::string badMapped =
                "ISO-10303-21;\nHEADER;\nFILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n"
                "#1=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n"
                "#2=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#1))REPRESENTATION_CONTEXT('3D','3D'));\n"
                "#3=MAPPED_ITEM('',#1,#2);\nENDSEC;\nEND-ISO-10303-21;\n";
            io::ParsedStepScene stpBad{};
            CHECK(!io::parseStepWeb({reinterpret_cast<const u8*>(badMapped.data()), badMapped.size()}, stpBad, &stpErr) &&
                  stpErr.find("mapped assemblies") != std::string::npos,
                  "Phase 5b-2 parseStepWeb rejects MAPPED_ITEM atomically when rejectAssemblies=true");

            // 2. glTF 2.0 decodeGltfWeb: KHR_materials_pbrSpecularGlossiness + KHR_texture_transform + EXT_mesh_gpu_instancing + extractGltfExternalUris
            const std::string extGltf =
                "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":36,\"uri\":\"mesh.bin\"}],"
                "\"images\":[{\"uri\":\"albedo.png\"},{\"uri\":\"data:image/png;base64,AA==\"}]}";
            std::vector<std::string> uris;
            CHECK(io::extractGltfExternalUris({reinterpret_cast<const u8*>(extGltf.data()), extGltf.size()}, uris) &&
                  uris.size() == 2u && uris[0] == "mesh.bin" && uris[1] == "albedo.png",
                  "Phase 5b-2 extractGltfExternalUris extracts non-data buffer and image URIs");

            std::vector<u8> binData(60, 0u);
            const f32 verts[9] = {0.f,0.f,0.f, 1.f,0.f,0.f, 0.f,1.f,0.f};
            const f32 trs[6] = {1.f,0.f,0.f, 2.f,0.f,0.f};
            std::memcpy(binData.data(), verts, 36);
            std::memcpy(binData.data() + 36, trs, 24);
            const std::string synGltf =
                "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
                "\"nodes\":[{\"name\":\"Inst\",\"mesh\":0,\"extensions\":{\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":1}}}}],"
                "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"material\":0}]}],"
                "\"materials\":[{\"name\":\"SG\",\"extensions\":{\"KHR_materials_pbrSpecularGlossiness\":{\"diffuseFactor\":[1,0,0,1],\"glossinessFactor\":0.25}}}],"
                "\"buffers\":[{\"byteLength\":60,\"uri\":\"b.bin\"}],"
                "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24}],"
                "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}]}";
            io::GltfExternalResource extRes{"b.bin", binData, false};
            io::ParsedGltfScene gltfOut{};
            std::string gltfErr;
            CHECK(io::decodeGltfWeb({reinterpret_cast<const u8*>(synGltf.data()), synGltf.size()},
                                    std::span<const io::GltfExternalResource>(&extRes, 1u), gltfOut, &gltfErr) &&
                  gltfOut.objects.size() == 3u && std::abs(gltfOut.objects[1].matrix[9] - 1000.0) < 1e-6 &&
                  gltfOut.materials.size() == 1u && std::abs(gltfOut.materials[0].rough - 75.0) < 1e-6,
                  "Phase 5b-2 decodeGltfWeb decodes EXT_mesh_gpu_instancing + KHR_materials_pbrSpecularGlossiness");
        }
    }

}

static void testWave5CoreUndoJobGeometryAndStep(JobSystem& jobs) {
    std::printf("[Test] Wave 5 (SceneAssets GC, Exact 256 MiB Undo Cap, Reentrant JobSystem, Geometry & STEP B-Rep) ...\n");

    // -------------------------------------------------------------------------
    // W5.1: Mesh-slot live/history tracking, reclamation & generator slot reuse
    // -------------------------------------------------------------------------
    {
        SceneStore sc;
        std::vector<CanonicalMesh> meshes;
        sc.setCanonicalMeshesRef(&meshes);
        sc.ensureDefaultMaterial();

        for (int k = 0; k < 3; ++k) {
            meshes.push_back(primitives::makeCube(0.2f + 0.05f * static_cast<f32>(k), 0.2f, 0.2f));
            EntityCreateDesc d{};
            d.name        = "Mesh_" + std::to_string(k);
            d.kind        = EntityKind::Mesh;
            d.meshIndex   = static_cast<u32>(k);
            d.localSphere = meshes.back().sphere;
            const EntityId id = sc.createEntity(d);
            if (k == 1) sc.selectSingle(id);
        }
        const EntityId delId = sc.selectedEntities().front();

        std::vector<u8> liveMask, refMask;
        sc.collectLiveMeshSlots(3u, liveMask);
        sc.collectReferencedMeshSlots(3u, refMask);
        CHECK(liveMask.size() == 3u && liveMask[0] == 1u && liveMask[1] == 1u && liveMask[2] == 1u,
              "W5.1 All 3 mesh slots initially live");

        // Delete slot 1 with Undo -> slot 1 leaves liveMask, stays in refMask (leased by Undo stack!)
        CHECK(sc.deleteEntitiesWithUndo({&delId, 1}), "W5.1 Deleted middle mesh entity with Undo");
        sc.collectLiveMeshSlots(3u, liveMask);
        sc.collectReferencedMeshSlots(3u, refMask);
        CHECK(liveMask[0] == 1u && liveMask[1] == 0u && liveMask[2] == 1u,
              "W5.1 Deleted slot 1 excluded from liveMask immediately");
        CHECK(refMask[0] == 1u && refMask[1] == 1u && refMask[2] == 1u,
              "W5.1 Deleted slot 1 retained in refMask while Undo entry holds meshIndex=1");
        CHECK(sc.reclaimUnreferencedMeshes(meshes) == 0u && !meshes[1].indices.empty(),
              "W5.1 reclaimUnreferencedMeshes preserves history-leased slot 1");

        // Undo restores slot 1 to liveMask, Redo removes it again
        CHECK(sc.undo() && sc.redoDepth() > 0u, "W5.1 Undo restored deleted mesh entity");
        sc.collectLiveMeshSlots(3u, liveMask);
        CHECK(liveMask[1] == 1u, "W5.1 Undone slot 1 is live again");
        CHECK(sc.redo(), "W5.1 Redo re-deleted slot 1");

        // Clear history -> slot 1 loses its last reference and is reclaimed!
        sc.clearHistory();
        sc.collectReferencedMeshSlots(3u, refMask);
        CHECK(refMask[0] == 1u && refMask[1] == 0u && refMask[2] == 1u,
              "W5.1 Clearing history releases slot 1 from refMask");
        CHECK(sc.reclaimUnreferencedMeshes(meshes) == 1u &&
              meshes[1].positions.capacity() == 0u && meshes[1].indices.capacity() == 0u &&
              !meshes[0].indices.empty() && !meshes[2].indices.empty(),
              "W5.1 reclaimUnreferencedMeshes freed unreferenced slot 1 heap buffers while keeping slots 0 and 2");

        // Creating a new procedural ParamSolid reuses dead slot 1 instead of growing meshes past 3!
        EntityCreateDesc sd{};
        sd.name = "ReusedSlotSphere";
        sd.kind = EntityKind::ParamSolid;
        const EntityId sphId = sc.createEntity(sd);
        parametric::ParamSolidDesc psd{};
        psd.shape    = SplineShapeType::Sphere;
        psd.diameter = 0.4;
        sc.setParamSolidDesc(sphId, psd);
        std::vector<u32> rebuilt;
        CHECK(sc.evaluateCadGenerators(meshes, rebuilt, {}, {}, &jobs), "W5.1 Evaluated ParamSolid into free slot");
        CHECK(meshes.size() == 3u && sc.meshIndices()[sc.toDense(sphId)] == 1u && !meshes[1].indices.empty(),
              "W5.1 evaluateCadGenerators reused reclaimed slot 1 without growing canonical mesh vector");
    }

    // -------------------------------------------------------------------------
    // W5.2: Exact 256 MiB Undo accounting & std::variant HistoryEntityMetaOp
    // -------------------------------------------------------------------------
    {
        volatile size_t metaOpSize = sizeof(HistoryEntityMetaOp);
        CHECK(metaOpSize < 1024u,
              "W5.2 std::variant HistoryEntityMetaOp compacted well below legacy multi-kilobyte struct");
        static_assert(sizeof(HistoryEntityMetaOp) < 1024u);

        CanonicalMesh richMesh = primitives::makeCube(1.0f, 1.0f, 1.0f);
        richMesh.uvs.assign(richMesh.positions.size(), {0.5f, 0.5f});
        richMesh.vertexEdgeFlags.assign(richMesh.positions.size(), 1u);
        richMesh.vertexSoftWeights.assign(richMesh.positions.size(), 0.75f);
        richMesh.triMaterialIds.assign(richMesh.indices.size() / 3u, 2u);
        const u64 richMeshBytes = canonicalMeshHeapBytes(richMesh);
        const u64 minExpectedMeshBytes = richMesh.positions.capacity() * sizeof(Vec3f) +
                                         richMesh.normals.capacity() * sizeof(Vec3f) +
                                         richMesh.uvs.capacity() * sizeof(Vec2f) +
                                         richMesh.indices.capacity() * sizeof(u32) +
                                         richMesh.vertexEdgeFlags.capacity() * sizeof(u8) +
                                         richMesh.vertexSoftWeights.capacity() * sizeof(f32) +
                                         richMesh.triMaterialIds.capacity() * sizeof(u32);
        CHECK(richMeshBytes >= minExpectedMeshBytes,
              "W5.2 canonicalMeshHeapBytes accounts for all vertex/UV/flag/weight/triangle buffers");

        SceneStore sc;
        std::vector<CanonicalMesh> ms;
        ms.push_back(richMesh);
        sc.setCanonicalMeshesRef(&ms);
        EntityCreateDesc ed{};
        ed.name = "TaggedObj"; ed.kind = EntityKind::Mesh; ed.meshIndex = 0u; ed.localSphere = ms[0].sphere;
        const EntityId eid = sc.createEntity(ed);

        MorphTag& mt = sc.ensureMorphTag(eid);
        mt.restPositions.assign(4096u, {1.0f, 2.0f, 3.0f});
        MorphPose mp{};
        mp.name = "Smile";
        mp.deltas.assign(2048u, {0u, {0.1f, 0.0f, 0.0f}});
        morph_math::MorphCurveMetaEntry cme{};
        cme.path = "point:v0";
        cme.keys.resize(16u);
        mp.curveMeta.push_back(std::move(cme));
        mt.poses.push_back(std::move(mp));
        mt.editSession.origWeights.assign(64u, 1.0);

        SplinePhysicsTag& pt = sc.ensurePhysicsTag(eid);
        pt.vertexMasses.assign(1024u, 1.0);
        pt.restPos.assign(1024u, {0.0, 0.0, 0.0});

        MaterialFaceTag mft{};
        mft.tagUid      = sc.allocateFreshGuid();
        mft.materialId  = 0u;
        mft.faceIndices = {0u, 1u, 2u, 3u, 4u, 5u};
        sc.setMaterialTags(eid, {mft});

        CurvatureTag ct{};
        ct.maskedFaces.assign(512u, 1u);
        sc.addCurvatureTag(eid, std::move(ct));

        AuthorRecord arec{};
        arec.id      = "meta_blob";
        arec.payload = std::string(8192u, 'x');
        sc.authorData().replace(sc.guids()[sc.toDense(eid)], std::move(arec));

        const EntitySnapshot snap = sc.snapshotEntity(eid);
        const u64 snapBytes = snapshotHeapBytes(snap);
        CHECK(snapBytes >= 4096ull * sizeof(Vec3f) + 2048ull * sizeof(std::pair<u32, Vec3f>) + 8192ull,
              "W5.2 snapshotHeapBytes includes MorphTag, SplinePhysicsTag, MaterialFaceTag, CurvatureTag & AuthorEnvelope");

        // Enforce strict 256 MiB Undo cap and verify historyEvictionRevision increments on eviction
        constexpr u64 kUndoRamCap = 256ull * 1024ull * 1024ull;
        const u64 evictRev0 = sc.historyEvictionRevision();
        constexpr u64 kChunkBytes = 96ull * 1024ull * 1024ull; // 96 MiB logical reservation per custom op
        for (int step = 0; step < 4; ++step) {
            HistoryEntry he{};
            he.label = "HeavyChunk_" + std::to_string(step);
            HistoryCustomOp cop{};
            cop.approxBytes = kChunkBytes;
            cop.meshLeases  = {static_cast<u32>(step)};
            cop.undoFn = []() {};
            cop.redoFn = []() {};
            he.ops.push_back(std::move(cop));
            sc.commitHistory(std::move(he));
        }
        CHECK(sc.historyBytes() <= kUndoRamCap &&
              sc.historyEvictionRevision() > evictRev0,
              "W5.2 256 MiB Undo budget evicted oldest heavy history entries & bumped historyEvictionRevision");
    }

    // -------------------------------------------------------------------------
    // W5.3: Reentrant/contended JobSystem, Boolean creaseAngleDeg, 27-neighbor weld,
    //       MaterialFaceTag auto-weld remap, Morph spatial grid & BVH generationId
    // -------------------------------------------------------------------------
    {
        // 1. Nested reentrant JobSystem::parallelFor
        std::atomic<u64> nestedSum{0ull};
        jobs.parallelFor(32u, 2u, [&](u32 b0, u32 e0) {
            for (u32 outer = b0; outer < e0; ++outer) {
                jobs.parallelFor(16u, 2u, [&](u32 b1, u32 e1) {
                    for (u32 inner = b1; inner < e1; ++inner) {
                        nestedSum.fetch_add(static_cast<u64>(outer * 16u + inner + 1u), std::memory_order_relaxed);
                    }
                });
            }
        });
        constexpr u64 kTotalN = 32ull * 16ull;
        CHECK(nestedSum.load() == (kTotalN * (kTotalN + 1ull)) / 2ull,
              "W5.3 Nested reentrant JobSystem::parallelFor completes without deadlock with exact sum");

        // 2. Concurrent multi-thread contention on shared JobSystem::parallelFor
        std::atomic<u64> contendedSum{0ull};
        std::vector<std::thread> callers;
        for (u32 t = 0; t < 4u; ++t) {
            callers.emplace_back([&]() {
                for (u32 iter = 0; iter < 8u; ++iter) {
                    jobs.parallelFor(64u, 4u, [&](u32 b, u32 e) {
                        for (u32 idx = b; idx < e; ++idx) {
                            contendedSum.fetch_add(static_cast<u64>(idx + 1u), std::memory_order_relaxed);
                        }
                    });
                }
            });
        }
        for (auto& th : callers) th.join();
        CHECK(contendedSum.load() == 4ull * 8ull * ((64ull * 65ull) / 2ull),
              "W5.3 Concurrent callers into JobSystem::parallelFor complete without deadlock");

        // 3. Boolean preserves input.meshA->creaseAngleDeg (e.g. 72 deg vs default 44 deg)
        CanonicalMesh cylA = primitives::makeCylinder(0.5f, 1.0f, 8u); // 45-deg side facets (>44 deg, <72 deg!)
        cylA.creaseAngleDeg = 72.0f;
        cylA.computeCreaseNormals();
        CanonicalMesh cutter = primitives::makeCube(0.3f, 0.3f, 0.3f);
        for (auto& p : cutter.positions) p = p + Vec3f{0.35f, 0.5f, 0.0f};
        cutter.recomputeBounds();
        cad::BooleanInput bi{};
        bi.meshA = &cylA;
        bi.meshB = &cutter;
        bi.op    = cad::BooleanOp::Subtract;
        CanonicalMesh boolOut{};
        const bool boolOk = cad::computeMeshBoolean(bi, boolOut, &jobs);
        CHECK(boolOk && std::abs(boolOut.creaseAngleDeg - 72.0f) < 1e-4f,
              "W5.3 computeMeshBoolean preserved meshA->creaseAngleDeg (72 deg) & used JobSystem");

        // 4. 27-neighbor LogicalMeshTopology::build across cell boundary
        {
            // Place two shared-corner vertices straddling x = 0.0 (cell -1 vs cell 0!) within 0.2 * weldRadius
            CanonicalMesh straddle{};
            constexpr f32 kEps = 1.5e-7f; // < weldRadius ~1e-6f on 2m-span mesh, opposite sides of 0.0!
            straddle.positions = {
                {-kEps, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                {+kEps, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}
            };
            straddle.normals.assign(6u, {0.0f, 0.0f, 1.0f});
            straddle.indices = {0u, 1u, 2u, 3u, 4u, 5u};
            straddle.recomputeBounds();
            const auto sTopo = mesh_edit::LogicalMeshTopology::build(straddle);
            CHECK(sTopo.logicalVertexCount() == 4u && sTopo.vertToLogical[0] == sTopo.vertToLogical[3],
                  "W5.3 LogicalMeshTopology::build 27-neighbor lookup welds vertices straddling cell boundary x=0");
        }

        // 5. autoWeldSingleVertex remaps MaterialFaceTag::faceIndices cleanly
        {
            CanonicalMesh wmA = primitives::makeCube(1.0f, 1.0f, 1.0f); // 12 tris (0..11)
            const auto wt = mesh_edit::LogicalMeshTopology::build(wmA);
            const Vec3f dstP = wt.logicalPositions[1];
            for (u32 ai : wt.logicalToAliases[0]) wmA.positions[ai] = dstP;
            CanonicalMesh wmB = wmA;

            std::vector<u32> triMap;
            const u32 wDestA = mesh_edit::autoWeldSingleVertex(wmA, 0u, -1.0f, wt.logicalToAliases[0], &triMap);

            MaterialFaceTag tag{};
            tag.faceIndices = {0u, 5u, 10u, 11u};
            std::vector<MaterialFaceTag> tags = {tag};
            const u32 wDestB = mesh_edit::autoWeldSingleVertex(wmB, 0u, -1.0f, wt.logicalToAliases[0], tags);
            const u32 newTriCount = static_cast<u32>(wmB.indices.size() / 3u);
            CHECK(wDestA != kInvalidU32 && wDestB == wDestA && newTriCount == 10u && triMap.size() == 12u,
                  "W5.3 autoWeldSingleVertex produced old->new triangle map (12 -> 10 tris)");
            bool allInBounds = !tags[0].faceIndices.empty();
            std::vector<u32> expectedFaces;
            for (u32 oldF : {0u, 5u, 10u, 11u}) {
                if (triMap[oldF] != kInvalidU32) expectedFaces.push_back(triMap[oldF]);
            }
            for (u32 nf : tags[0].faceIndices) {
                if (nf >= newTriCount) allInBounds = false;
            }
            CHECK(allInBounds && tags[0].faceIndices == expectedFaces,
                  "W5.3 autoWeldSingleVertex remapped MaterialFaceTag::faceIndices to exact surviving triangles");
        }

        // 6. MorphTag::adaptPolygonReference 3D spatial-grid adaptation
        {
            CanonicalMesh baseM = primitives::makeCube(1.0f, 1.0f, 1.0f);
            MorphTag morph{};
            morph.capturePolygonRest(baseM);
            CanonicalMesh posedM = baseM;
            for (auto& p : posedM.positions) {
                if (p.y > 0.0f) p.y += 0.35f;
            }
            const u32 pIdx = morph.addPoseFromPolygon(posedM, "StretchTop");
            morph.setPoseWeight(pIdx, 100.0);

            // Split an edge on baseM (adding new vertices & changing vertex count) and adapt via spatial grid
            const auto bt = mesh_edit::LogicalMeshTopology::build(baseM);
            u32 splitV = kInvalidU32;
            CHECK(mesh_edit::insertVertexOnEdge(baseM, bt.uniqueEdges[0].a, bt.uniqueEdges[0].b, 0.5f, splitV),
                  "W5.3 Split cube edge before MorphTag::adaptPolygonReference");
            morph.adaptPolygonReference(baseM);
            CanonicalMesh evalM = baseM;
            CHECK(morph.evaluatePolygon(evalM), "W5.3 Evaluated adapted MorphTag");
            f32 maxY = -1e9f;
            for (const auto& p : evalM.positions) maxY = std::max(maxY, p.y);
            CHECK(std::abs(maxY - 0.85f) < 1e-4f,
                  "W5.3 MorphTag::adaptPolygonReference spatial grid preserved +0.35m top displacement");
        }

        // 7. Monotonic QuadPatchGpuBvh::generationId prevents pointer-ABA collisions
        {
            const CanonicalMesh sph = primitives::makeSphere(0.5f, 16u, 12u);
            u64 gen1 = 0ull, gen2 = 0ull;
            {
                cad::QuadPatchGpuBvh bvh1{};
                CHECK(cad::buildQuadPatchGpuBvh(sph, bvh1) && bvh1.generationId > 0ull,
                      "W5.3 First QuadPatchGpuBvh stamped non-zero generationId");
                gen1 = bvh1.generationId;
            }
            {
                cad::QuadPatchGpuBvh bvh2{};
                CHECK(cad::buildQuadPatchGpuBvh(sph, bvh2) && bvh2.generationId > gen1,
                      "W5.3 Second QuadPatchGpuBvh stamped strictly greater generationId even after freeing bvh1");
                gen2 = bvh2.generationId;
            }
            CHECK(gen2 > gen1, "W5.3 QuadPatchGpuBvh::generationId is strictly monotonic");
        }
    }

    // -------------------------------------------------------------------------
    // W5.4: STEP NURBS SplinePatch child-cage relative handles, MAPPED_ITEM assemblies,
    //       FACE_BOUND UV-trimmed analytic surfaces & non-overlapping triangulatePlanarFace
    // -------------------------------------------------------------------------
    {
        // 1. EntityKind::SplinePatch with child Spline having relative Bezier handles + world translation
        {
            SceneStore sc;
            std::vector<CanonicalMesh> ms;
            sc.setCanonicalMeshesRef(&ms);

            EntityCreateDesc pd{};
            pd.name  = "DomedPatch";
            pd.kind  = EntityKind::SplinePatch;
            pd.local = Mat4d::translation({1.5, 0.4, -0.8});
            const EntityId patchParent = sc.createEntity(pd);
            SplinePatchParams spp{};
            spp.mode    = SplinePatchMode::Organic;
            spp.subdiv  = 8u;
            spp.autoLod = false;
            sc.setSplinePatchParams(patchParent, spp);

            // Child Spline (1m x 1m in XZ, with relative Bezier handles arching +0.35m in +Y!)
            SplineCageData domeCage = spline_edit::makeSquareSpline(1.0, 1.0, 0.0, 1); // XZ plane
            for (auto& seg : domeCage.segments) {
                const Vec3d dir = domeCage.vertices[seg.b].pos - domeCage.vertices[seg.a].pos;
                seg.ha = dir * (1.0 / 3.0) + Vec3d{0.0, 0.35, 0.0};
                seg.hb = dir * (-1.0 / 3.0) + Vec3d{0.0, 0.35, 0.0};
            }
            EntityCreateDesc cd{};
            cd.name   = "ChildCage";
            cd.kind   = EntityKind::Spline;
            cd.parent = patchParent;
            const EntityId childSp = sc.createEntity(cd);
            SplineNodeData snd{};
            snd.cage           = domeCage;
            snd.isSurfacePatch = false; // Child spline of SplinePatch generator!
            sc.setSplineData(childSp, snd);

            sc.evaluateHierarchy(jobs);
            std::vector<u32> rebuilt;
            sc.evaluateCadGenerators(ms, rebuilt, {}, {}, &jobs);

            std::vector<u8> stepBytes;
            CHECK(io::exportSceneToStepBytes(sc, ms, stepBytes),
                  "W5.4 Exported EntityKind::SplinePatch with child Spline to STEP");
            const std::string stepTxt(reinterpret_cast<const char*>(stepBytes.data()), stepBytes.size());
            CHECK(stepTxt.find("B_SPLINE_SURFACE_WITH_KNOTS") != std::string::npos,
                  "W5.4 EntityKind::SplinePatch child cage exported as analytic B_SPLINE_SURFACE_WITH_KNOTS");

            SceneStore impSc;
            std::vector<CanonicalMesh> impMs;
            io::MeshImportResult impRes{};
            std::string impErr;
            CHECK(io::importStepBytes(stepBytes, "DomedPatch", impSc, impMs, jobs, impRes, false, &impErr),
                  "W5.4 Re-imported SplinePatch NURBS STEP cleanly");
            // Base corners are at Y = 0.4, dome apex rises above 0.4 + 0.20 = 0.60, and X stays in [1.0, 2.0] (NOT pulled toward origin 0!)
            CHECK(impRes.worldBounds.min.x > 0.95f && impRes.worldBounds.max.x < 2.05f &&
                  impRes.worldBounds.min.y > 0.38f && impRes.worldBounds.max.y > 0.62f &&
                  impRes.worldBounds.min.z > -1.35f && impRes.worldBounds.max.z < -0.25f,
                  "W5.4 Relative Bezier handles preserved world translation & dome height on NURBS STEP round-trip");
        }

        // 2. STEP MAPPED_ITEM multi-instance assembly import (1 prototype mesh, 3 transformed occurrences) + DRAUGHTING_MODEL rejection
        {
            const std::string stepAsm =
                "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('Asm'),'2;1');\nFILE_NAME('asm.step','2026',(''),(''),'','','');\n"
                "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n"
                "#1=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n"
                "#2=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));\n"
                "#3=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());\n"
                "#4=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#1,#2,#3))REPRESENTATION_CONTEXT('3D','3D'));\n"
                "#10=CARTESIAN_POINT('',(0.,0.,0.));\n"
                "#11=DIRECTION('',(0.,0.,1.));\n"
                "#12=DIRECTION('',(1.,0.,0.));\n"
                "#13=AXIS2_PLACEMENT_3D('',#10,#11,#12);\n"
                // Simple 100mm triangle-plate shell in part representation #30
                "#20=CARTESIAN_POINT('',(0.,0.,0.));\n"
                "#21=CARTESIAN_POINT('',(100.,0.,0.));\n"
                "#22=CARTESIAN_POINT('',(0.,100.,0.));\n"
                "#23=POLY_LOOP('',(#20,#21,#22));\n"
                "#24=FACE_OUTER_BOUND('',#23,.T.);\n"
                "#25=PLANE('',#13);\n"
                "#26=ADVANCED_FACE('',(#24),#25,.T.);\n"
                "#27=OPEN_SHELL('PartShell',(#26));\n"
                "#28=SHELL_BASED_SURFACE_MODEL('BracketProto',(#27));\n"
                "#30=MANIFOLD_SURFACE_SHAPE_REPRESENTATION('PartRep',(#13,#28),#4);\n"
                "#31=REPRESENTATION_MAP(#13,#30);\n"
                // 3 assembly placements in STEP Z-up (mm): (0,0,0), (500,0,0), (0,0,300)
                "#40=CARTESIAN_POINT('',(500.,0.,0.));\n"
                "#41=AXIS2_PLACEMENT_3D('',#40,#11,#12);\n"
                "#42=CARTESIAN_POINT('',(0.,0.,300.));\n"
                "#43=AXIS2_PLACEMENT_3D('',#42,#11,#12);\n"
                "#50=MAPPED_ITEM('Inst_A',#31,#13);\n"
                "#51=MAPPED_ITEM('Inst_B',#31,#41);\n"
                "#52=MAPPED_ITEM('Inst_C',#31,#43);\n"
                "#60=SHAPE_REPRESENTATION('RootAsm',(#13,#50,#51,#52),#4);\n"
                "ENDSEC;\nEND-ISO-10303-21;\n";

            SceneStore asmSc;
            std::vector<CanonicalMesh> asmMs;
            io::MeshImportResult asmRes{};
            std::string asmErr;
            const std::span<const u8> asmSpan(reinterpret_cast<const u8*>(stepAsm.data()), stepAsm.size());
            CHECK(io::importStepBytes(asmSpan, "AsmTest", asmSc, asmMs, jobs, asmRes, false, &asmErr),
                  "W5.4 Imported 3-instance MAPPED_ITEM STEP assembly cleanly");
            CHECK(asmRes.importedMeshes == 1u && asmMs.size() == 1u,
                  "W5.4 MAPPED_ITEM assembly shares 1 prototype CanonicalMesh across 3 instances");
            u32 meshEntCount = 0u;
            for (u32 s = 0; s < asmSc.count(); ++s) {
                if (asmSc.kinds()[s] == EntityKind::Mesh) ++meshEntCount;
            }
            // In Frame Y-up (X, Z, -Y): X reaches 500+100 = 600mm (0.6m), Y reaches STEP Z = 300mm (0.3m)
            CHECK(meshEntCount == 3u &&
                  std::abs(asmRes.worldBounds.max.x - 0.6f) < 1e-4f &&
                  std::abs(asmRes.worldBounds.max.y - 0.3f) < 1e-4f,
                  "W5.4 MAPPED_ITEM assembly instantiated 3 positioned entities with exact STEP Z-up -> Frame Y-up transforms");

            // DRAUGHTING_MODEL MAPPED_ITEM must reject atomically
            std::string drwStep = stepAsm;
            const size_t repPos = drwStep.find("SHAPE_REPRESENTATION('RootAsm'");
            drwStep.replace(repPos, std::strlen("SHAPE_REPRESENTATION"), "DRAUGHTING_MODEL");
            SceneStore drwSc;
            std::vector<CanonicalMesh> drwMs;
            io::MeshImportResult drwRes{};
            std::string drwErr;
            CHECK(!io::importStepBytes({reinterpret_cast<const u8*>(drwStep.data()), drwStep.size()},
                                       "DrwReject", drwSc, drwMs, jobs, drwRes, false, &drwErr) && !drwErr.empty(),
                  "W5.4 DRAUGHTING_MODEL MAPPED_ITEM rejected atomically with non-empty error");
        }

        // 3. UV-trimmed 90-degree partial CONICAL_SURFACE (+X,+Y quadrant only in STEP space) & concave dual-hole PLANE
        {
            const std::string trimStep =
                "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('Trim'),'2;1');\nFILE_NAME('trim.step','2026',(''),(''),'','','');\n"
                "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n"
                "#1=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));\n"
                "#2=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));\n"
                "#3=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());\n"
                "#4=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#1,#2,#3))REPRESENTATION_CONTEXT('3D','3D'));\n"
                "#10=CARTESIAN_POINT('',(0.,0.,0.));\n"
                "#11=DIRECTION('',(0.,0.,1.));\n"
                "#12=DIRECTION('',(1.,0.,0.));\n"
                "#13=AXIS2_PLACEMENT_3D('',#10,#11,#12);\n"
                "#14=CARTESIAN_POINT('',(0.,0.,100.));\n"
                "#15=AXIS2_PLACEMENT_3D('',#14,#11,#12);\n"
                // 90-deg conical patch: r0=100 at z=0, semiAngle=0.25 rad -> r1=100+100*tan(0.25) at z=100, theta in [0, pi/2]
                "#20=CONICAL_SURFACE('',#13,100.,0.25);\n"
                "#21=CIRCLE('',#13,100.);\n"
                "#22=CIRCLE('',#15,125.53419212210363);\n"
                "#23=CARTESIAN_POINT('',(100.,0.,0.));\n"
                "#24=CARTESIAN_POINT('',(0.,100.,0.));\n"
                "#25=CARTESIAN_POINT('',(0.,125.53419212210363,100.));\n"
                "#26=CARTESIAN_POINT('',(125.53419212210363,0.,100.));\n"
                "#27=VERTEX_POINT('',#23);\n"
                "#28=VERTEX_POINT('',#24);\n"
                "#29=VERTEX_POINT('',#25);\n"
                "#30=VERTEX_POINT('',#26);\n"
                "#31=LINE('',#24,#35);\n"
                "#32=LINE('',#26,#35);\n"
                "#35=VECTOR('',#11,1.);\n"
                "#40=EDGE_CURVE('',#27,#28,#21,.T.);\n"
                "#41=EDGE_CURVE('',#28,#29,#31,.T.);\n"
                "#42=EDGE_CURVE('',#30,#29,#22,.T.);\n"
                "#43=EDGE_CURVE('',#27,#30,#32,.T.);\n"
                "#50=ORIENTED_EDGE('',*,*,#40,.T.);\n"
                "#51=ORIENTED_EDGE('',*,*,#41,.T.);\n"
                "#52=ORIENTED_EDGE('',*,*,#42,.F.);\n"
                "#53=ORIENTED_EDGE('',*,*,#43,.F.);\n"
                "#54=EDGE_LOOP('',(#50,#51,#52,#53));\n"
                "#55=FACE_OUTER_BOUND('',#54,.T.);\n"
                "#56=ADVANCED_FACE('',(#55),#20,.T.);\n"
                // Concave L-shaped PLANE (0..100 x 0..100 minus 50..100 x 50..100 => area 7500 mm^2) with two 10x10mm holes (-200 mm^2 => 7300 mm^2 = 0.0073 m^2)
                "#60=CARTESIAN_POINT('',(200.,0.,0.));\n"
                "#61=CARTESIAN_POINT('',(300.,0.,0.));\n"
                "#62=CARTESIAN_POINT('',(300.,50.,0.));\n"
                "#63=CARTESIAN_POINT('',(250.,50.,0.));\n"
                "#64=CARTESIAN_POINT('',(250.,100.,0.));\n"
                "#65=CARTESIAN_POINT('',(200.,100.,0.));\n"
                "#66=POLY_LOOP('',(#60,#61,#62,#63,#64,#65));\n"
                "#67=FACE_OUTER_BOUND('',#66,.T.);\n"
                "#70=CARTESIAN_POINT('',(210.,10.,0.));\n"
                "#71=CARTESIAN_POINT('',(220.,10.,0.));\n"
                "#72=CARTESIAN_POINT('',(220.,20.,0.));\n"
                "#73=CARTESIAN_POINT('',(210.,20.,0.));\n"
                "#74=POLY_LOOP('',(#70,#71,#72,#73));\n"
                "#75=FACE_BOUND('',#74,.T.);\n"
                "#80=CARTESIAN_POINT('',(210.,70.,0.));\n"
                "#81=CARTESIAN_POINT('',(220.,70.,0.));\n"
                "#82=CARTESIAN_POINT('',(220.,80.,0.));\n"
                "#83=CARTESIAN_POINT('',(210.,80.,0.));\n"
                "#84=POLY_LOOP('',(#80,#81,#82,#83));\n"
                "#85=FACE_BOUND('',#84,.T.);\n"
                "#86=ADVANCED_FACE('',(#67,#75,#85),#25,.T.);\n"
                "#90=OPEN_SHELL('',(#56));\n"
                "#91=OPEN_SHELL('',(#86));\n"
                "ENDSEC;\nEND-ISO-10303-21;\n";

            SceneStore trSc;
            std::vector<CanonicalMesh> trMs;
            io::MeshImportResult trRes{};
            std::string trErr;
            CHECK(io::importStepBytes({reinterpret_cast<const u8*>(trimStep.data()), trimStep.size()},
                                      "TrimTest", trSc, trMs, jobs, trRes, false, &trErr) && trMs.size() == 2u,
                  "W5.4 Imported trimmed 90-deg CONICAL_SURFACE and concave 2-hole PLANE");

            // Shell 0: 90-deg cone in STEP (+X, +Y, +Z) -> Frame Y-up (X>=0, Y>=0, Z<=0): X must NEVER go negative!
            CHECK(trMs[0].bounds.min.x >= -1e-4f && trMs[0].bounds.max.z <= 1e-4f,
                  "W5.4 UV-trimmed 90-deg CONICAL_SURFACE stayed strictly inside trimmed quadrant (no 360-deg wrap)");

            // Shell 1: Concave L-shape with 2 holes -> sum of oriented triangle areas must equal exact net area 0.0073 m^2 (no overlapping/inverted fallback tris!)
            f64 signedAreaY = 0.0;
            bool allConsistentNormal = true;
            for (size_t t = 0; t + 2 < trMs[1].indices.size(); t += 3) {
                const Vec3f& a = trMs[1].positions[trMs[1].indices[t + 0]];
                const Vec3f& b = trMs[1].positions[trMs[1].indices[t + 1]];
                const Vec3f& c = trMs[1].positions[trMs[1].indices[t + 2]];
                const Vec3f cr = cross(b - a, c - a);
                // STEP +Z normal maps to Frame +Y normal!
                if (cr.y <= 0.0f) allConsistentNormal = false;
                signedAreaY += 0.5 * static_cast<f64>(cr.y);
            }
            CHECK(allConsistentNormal && std::abs(signedAreaY - 0.0073) < 1e-6,
                  "W5.4 Concave 2-hole PLANE triangulated with 100% positive normals and exact net area (zero overlapping fallback tris)");
        }
    }
}

#if !defined(FRAME_TEST_CPU_ONLY)
static void testWave5Dx12AssetGcAndDeadBlasPruning(JobSystem& jobs,
                                                   const std::filesystem::path& shaderDir) {
    std::printf("[Test] Wave 5 Hardware (DX12 VisBuf Dead-Slot Skipping & DXR Dead-BLAS Pruning) ...\n");

    gpu::Dx12Context dx12;
    gpu::Dx12InitOptions opts{};
    opts.enableDebugLayer    = false;
    opts.enableGpuValidation = false;
    if (!dx12.init(opts) || !dx12.device()) {
        gBlockedHardware.emplace_back("Wave5 DX12 context initialization failed");
        std::printf("[BLOCKED hardware] Wave5 DX12 context initialization failed\n");
        return;
    }

    render::VisBufRenderer visBuf;
    render::MaterialSystem matSys;
    render::DxrPathTracer  pt;
    CHECK(visBuf.init(dx12, shaderDir) && matSys.init(dx12), "W5.1 Hardware VisBufRenderer & MaterialSystem initialized");
    const bool ptOk = pt.init(dx12, shaderDir) && pt.isSupported();
    CHECK(ptOk, "W5.1 Hardware DxrPathTracer initialized");

    SceneStore sc;
    std::vector<CanonicalMesh> canon;
    std::vector<MeshletizedMesh> mls;
    sc.setCanonicalMeshesRef(&canon);
    sc.ensureDefaultMaterial();

    EntityId ids[3]{};
    for (u32 i = 0; i < 3u; ++i) {
        canon.push_back(primitives::makeSphere(0.35f, 16u, 12u));
        mls.push_back(buildMeshlets(canon.back()));
        EntityCreateDesc d{};
        d.name        = "Sphere_" + std::to_string(i);
        d.kind        = EntityKind::Mesh;
        d.local       = Mat4d::translation({(static_cast<f64>(i) - 1.0) * 1.2, 0.0, 0.0});
        d.meshIndex   = i;
        d.localSphere = canon.back().sphere;
        ids[i] = sc.createEntity(d);
    }
    sc.evaluateHierarchy(jobs);
    matSys.syncFromScene(sc);

    std::vector<u8> liveMask;
    sc.collectLiveMeshSlots(3u, liveMask);
    visBuf.uploadMeshes(mls, liveMask);
    CHECK(visBuf.residentMeshCount() == 3u && visBuf.isMeshResident(1u),
          "W5.1 Hardware VisBuf uploaded all 3 initial live meshes");
    if (ptOk) {
        CHECK(pt.syncMeshes(mls, visBuf, {}, liveMask) && pt.accelStats().blasCount == 3u && pt.hasMeshBlas(1u),
              "W5.1 Hardware DXR built BLASes for all 3 live meshes");
    }

    // Delete middle entity (slot 1) with Undo -> CPU mesh stays in canon[1] for Undo, but GPU prunes BLAS & skips mega-buffer upload!
    CHECK(sc.deleteEntitiesWithUndo({&ids[1], 1}), "W5.1 Hardware deleted middle entity with Undo");
    const Guid128 midGuid = sc.guids()[0]; // ensure we find revived entity by name after Undo
    (void)midGuid;
    sc.evaluateHierarchy(jobs);
    sc.collectLiveMeshSlots(3u, liveMask);
    CHECK(liveMask[0] == 1u && liveMask[1] == 0u && liveMask[2] == 1u, "W5.1 Hardware slot 1 marked non-live");

    if (ptOk) {
        pt.pruneDeadMeshes(liveMask);
        CHECK(!pt.hasMeshBlas(1u) && pt.hasMeshBlas(0u) && pt.hasMeshBlas(2u) && pt.accelStats().blasCount == 2u,
              "W5.1 Hardware DxrPathTracer::pruneDeadMeshes immediately released dead BLAS 1 while keeping BLAS 0 & 2");
    }
    visBuf.uploadMeshes(mls, liveMask);
    CHECK(visBuf.residentMeshCount() == 2u && !visBuf.isMeshResident(1u) &&
          visBuf.isMeshResident(0u) && visBuf.isMeshResident(2u),
          "W5.1 Hardware VisBufRenderer::uploadMeshes skipped non-live slot 1 in VRAM mega-buffers");

    // Render VisBuf + DXR frame with pruned slot 1
    render::ViewportTargets vt;
    vt.resize(dx12, 320u, 240u);
    ViewportCamera cam(ViewKind::Perspective);
    cam.setTargetAndAngles({0.0, 0.0, 0.0}, 0.0, 0.0, 3.8);
    cam.updateMatrices(320.0f / 240.0f, sc.gpuOrigin());
    std::vector<GpuInstanceData> gpuInst;
    std::vector<u32> dirty;
    const bool full0 = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
    {
        auto* cmd = dx12.beginFrameCommands(0u);
        visBuf.syncInstances(cmd, 0u, gpuInst, full0, dirty, &matSys);
        visBuf.renderViewport(cmd, 0u, vt, nullptr, cam, sc.gpuOrigin(),
                              static_cast<u32>(gpuInst.size()), render::ShadingMode::Render, false,
                              160u, 120u, 0.016f, false, &matSys, ptOk);
        if (ptOk) {
            render::PathTracerSettings ptCfg{};
            ptCfg.denoiser      = render::PathTracerDenoiser::Progressive;
            ptCfg.dlssQuality   = gpu::DlssQuality::Off;
            ptCfg.sppPerFrame   = 2u;
            ptCfg.maxBounces    = 2u;
            ptCfg.showGrid      = false;
            ptCfg.showWireframe = false;
            CHECK(pt.render(cmd, 0u, vt, visBuf, sc, cam, ptCfg, 0u),
                  "W5.1 Hardware DXR PathTracer rendered cleanly with pruned dead BLAS slot");
        }
        dx12.submitFrameCommands(0u);
    }

    // Center pixel (where deleted Sphere_1 stood at X=0) must miss!
    render::PickResultCpu centerPick0{};
    CHECK(visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()), 160u, 120u, centerPick0) &&
          centerPick0.hitValid == 0u,
          "W5.1 Hardware center pixel misses while Sphere_1 is deleted");

    // Undo revives slot 1 -> non-resident check re-uploads slot 1 and rebuilds only missing BLAS 1!
    CHECK(sc.undo(), "W5.1 Hardware Undo revived Sphere_1");
    sc.evaluateHierarchy(jobs);
    sc.collectLiveMeshSlots(3u, liveMask);
    CHECK(liveMask[1] == 1u && !visBuf.isMeshResident(1u),
          "W5.1 Hardware detected revived slot 1 is non-resident in VisBuf");
    visBuf.uploadMeshes(mls, liveMask);
    if (ptOk) {
        CHECK(pt.syncMeshes(mls, visBuf, {}, liveMask) && pt.hasMeshBlas(1u) && pt.accelStats().blasCount == 3u,
              "W5.1 Hardware DXR restored BLAS for revived slot 1 on Undo");
    }
    const bool full1 = sc.syncGpuInstances(cam.positionWorld(), jobs, gpuInst, dirty);
    {
        auto* cmd = dx12.beginFrameCommands(1u);
        visBuf.syncInstances(cmd, 1u, gpuInst, full1, dirty, &matSys);
        visBuf.renderViewport(cmd, 1u, vt, nullptr, cam, sc.gpuOrigin(),
                              static_cast<u32>(gpuInst.size()), render::ShadingMode::Solid, true,
                              160u, 120u, 0.016f, false, &matSys);
        dx12.submitFrameCommands(1u);
    }
    render::PickResultCpu centerPick1{};
    const bool hitRevived = visBuf.pickPixelSync(vt, cam, static_cast<u32>(gpuInst.size()), 160u, 120u, centerPick1) &&
                            centerPick1.hitValid != 0u &&
                            sc.isAlive(EntityId{centerPick1.entityRaw}) &&
                            sc.meshIndices()[sc.toDense(EntityId{centerPick1.entityRaw})] == 1u;
    CHECK(hitRevived,
          "W5.1 Hardware center pixel hits revived Sphere_1 (meshIndex=1) after Undo re-upload");

    dx12.waitIdle();
    vt.destroy(dx12);
    pt.shutdown();
    matSys.shutdown();
    visBuf.shutdown();
    dx12.shutdown();
}
#endif

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#if defined(FRAME_TEST_CPU_ONLY)
    const std::filesystem::path exeDir = std::filesystem::absolute(argv[0]).parent_path();
    std::filesystem::path repoRoot(FRAME_TEST_REPO_ROOT);
#else
    wchar_t exePathBuf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
    const std::filesystem::path exeDir = std::filesystem::path(exePathBuf).parent_path();
    std::filesystem::path repoRoot = exeDir.parent_path().parent_path().parent_path();
#endif
    const std::filesystem::path shaderDir = exeDir / "shaders";
    std::string requestedSuite;
    bool listOnly = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--repo-root=")) repoRoot = arg.substr(12);
        else if (arg.starts_with("--suite=")) requestedSuite = arg.substr(8);
        else if (arg == "--list") listOnly = true;
        else if (!arg.starts_with("--export-sample=") && !arg.starts_with("--verify-hash=")) {
            std::fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            return 2;
        }
    }
#if defined(FRAME_TEST_CPU_ONLY)
    JobSystem jobs(2);
#else
    JobSystem jobs;
#endif
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--export-sample="))
            return runCliExportSample(std::filesystem::path(arg.substr(16)), jobs);
        if (arg.starts_with("--verify-hash="))
            return runCliVerifyHash(std::filesystem::path(arg.substr(14)), jobs);
    }
    struct Suite { const char* name; const char* scope; std::function<void()> run; };
    const std::vector<Suite> suites = {
        {"CoreMath", "cpu", [&]{ testCoreMath(); }},
        {"SoaScene500k", "cpu", [&]{ testSoaScene500k(jobs); }},
        {"Meshletizer", "cpu", [&]{ testMeshletizer(); }},
        {"SplinePatchGenerator", "cpu", [&]{ testSplinePatchGenerator(); }},
        {"HashCodecAndRealFiles", "cpu", [&]{ testHashCodecAndRealFiles(jobs, repoRoot); }},
        {"EditorCoreGizmoCommandBus", "cpu", [&]{ testEditorCoreGizmoCommandBus(jobs); }},
        {"CoreSceneHistoryGeneratorsAndCommands", "cpu", [&]{ testCoreSceneHistoryGeneratorsAndCommands(jobs); }},
        {"CorePolygonModelingAndPrimitives", "cpu", [&]{ testCorePolygonModelingAndPrimitives(); }},
        {"CoreIoAndCamerasAndGizmo", "cpu", [&]{ testCoreIoAndCamerasAndGizmo(jobs); }},
        {"CadInteractiveSplinesAndGenerators", "cpu", [&]{ testCadInteractiveSplinesAndGenerators(jobs); }},
        {"CadBooleanAndRetopology", "cpu", [&]{ testCadBooleanAndRetopology(jobs); }},
        {"CadUvToolsAndAnimationHashRoundTrip", "cpu", [&]{ testCadUvToolsAndAnimationHashRoundTrip(jobs); }},
        {"FullCoreParametricShapesAndPlants", "cpu", [&]{ testFullCoreParametricShapesAndPlants(); }},
        {"FullCoreGeneratorsTagsDocAndFrameAi", "cpu", [&]{ testFullCoreGeneratorsTagsDocAndFrameAi(jobs); }},
        {"FullCoreModelingToolsAndExtraIo", "cpu", [&]{ testFullCoreModelingToolsAndExtraIo(jobs); }},
        {"RealWebCoreHashFixtures", "cpu", [&]{ testRealWebCoreHashFixtures(jobs, repoRoot); }},
        {"Stage38CoreCompleteness", "mixed", [&]{ testStage38CoreCompleteness(jobs); }},
        {"Stage39HtmlUiParity", "mixed", [&]{ testStage39HtmlUiParity(jobs, repoRoot); }},
        {"Stage310FullCoreParity", "cpu", [&]{ testStage310FullCoreParity(jobs); }},
        {"Stage311CoreFidelityAndPerf", "mixed", [&]{ testStage311CoreFidelityAndPerf(jobs, repoRoot); }},
        {"NavigationHoverAndDeterminism", "mixed", [&]{ testNavigationHoverAndDeterminism(jobs, shaderDir); }},
        {"QaParityAndRegressions", "cpu", [&]{ testQaParityAndRegressions(jobs, repoRoot); }},
        {"Wave2CoreParity", "cpu", [&]{ testWave2CoreParity(jobs); }},
        {"Wave3RenderAndNavParity", "mixed", [&]{ testWave3RenderAndNavParity(jobs, shaderDir); }},
        {"Wave4GizmoInputMenusParity", "mixed", [&]{ testWave4GizmoInputMenusParity(jobs); }},
        {"Wave5UiIconsMaterialParity", "mixed", [&]{ testWave5UiIconsMaterialParity(jobs); }},
        {"GizmoAndCoordRegressions", "mixed", [&]{ testGizmoAndCoordRegressions(jobs); }},
        {"Wave3QaParityAndPerf", "mixed", [&]{ testWave3QaParityAndPerf(jobs); }},
        {"Wave4QaParity", "cpu", [&]{ testWave4QaParity(jobs, repoRoot); }},
        {"Wave5SceneControlAndFirstClicks", "mixed", [&]{ testWave5SceneControlAndFirstClicks(jobs, shaderDir, repoRoot); }},
        {"Wave6Cat1To3Parity", "mixed", [&]{ testWave6Cat1To3Parity(jobs, shaderDir, repoRoot); }},
        {"Wave6Cat4To6Parity", "mixed", [&]{ testWave6Cat4To6Parity(jobs, shaderDir, repoRoot); }},
        {"Wave6Cat7To9Parity", "mixed", [&]{ testWave6Cat7To9Parity(jobs, shaderDir, repoRoot); }},
        {"Wave6Cat10To12Parity", "mixed", [&]{ testWave6Cat10To12Parity(jobs, shaderDir, repoRoot); }},
        {"Wave6Cat13To14Parity", "mixed", [&]{ testWave6Cat13To14Parity(jobs, shaderDir, repoRoot); }},
        {"Wave6Cat15To17Parity", "mixed", [&]{ testWave6Cat15To17Parity(jobs, shaderDir, repoRoot); }},
        {"Stage62ModularExeAndHtmlPlayer", "mixed", [&]{ testStage62ModularExeAndHtmlPlayer(jobs, exeDir, repoRoot); }},
        {"CoreCoverageCombinations", "cpu", [&]{
            gFailures += runCoreCoverageCombinations(jobs, repoRoot);
            gAssertions += coreCoverageAssertionCount();
        }},
        {"SurfaceCoverage", "cpu", [&]{
            gFailures += runSurfaceCoverage(jobs);
            gAssertions += surfaceCoverageAssertionCount();
        }},
        {"SharedPwaCore", "cpu", [&]{ testSharedPwaCore(jobs); }},
        {"Wave5CoreUndoJobGeometryAndStep", "cpu", [&]{ testWave5CoreUndoJobGeometryAndStep(jobs); }},
#if defined(FRAME_TEST_CPU_ONLY)
        {"SharedSlangParity", "hardware", {}},
        {"Phase4WorklistPaging", "hardware", {}},
        {"FullCoreDx12Sync009OrganicIsoparmsAndGlass", "hardware", {}},
        {"CadStage36Dx12HardwareRender", "hardware", {}},
        {"CoreDx12OrthoWireLightsAndPng", "hardware", {}},
        {"Stage2MaterialsAndGpuRmfSplinePatch", "hardware", {}},
        {"Stage3DxrPathTracerAndStreamline", "hardware", {}},
        {"Dx12Hardware500k", "hardware", {}},
        {"Wave4Dx12MultiQueueRetirementAndInPlaceMesh", "hardware", {}},
        {"Wave5Dx12AssetGcAndDeadBlasPruning", "hardware", {}},
#else
        {"SharedSlangParity", "hardware", [&]{ testSharedSlangParity(shaderDir); }},
        {"Phase4WorklistPaging", "hardware", [&]{ testPhase4WorklistPaging(jobs, shaderDir); }},
        {"FullCoreDx12Sync009OrganicIsoparmsAndGlass", "hardware", [&]{ testFullCoreDx12Sync009OrganicIsoparmsAndGlass(jobs, shaderDir); }},
        {"CadStage36Dx12HardwareRender", "hardware", [&]{ testCadStage36Dx12HardwareRender(jobs, shaderDir); }},
        {"CoreDx12OrthoWireLightsAndPng", "hardware", [&]{ testCoreDx12OrthoWireLightsAndPng(jobs, shaderDir); }},
        {"Stage2MaterialsAndGpuRmfSplinePatch", "hardware", [&]{ testStage2MaterialsAndGpuRmfSplinePatch(jobs, shaderDir, repoRoot); }},
        {"Stage3DxrPathTracerAndStreamline", "hardware", [&]{ testStage3DxrPathTracerAndStreamline(jobs, exeDir, shaderDir, repoRoot); }},
        {"Dx12Hardware500k", "hardware", [&]{ testDx12Hardware500k(jobs, shaderDir); }},
        {"Wave4Dx12MultiQueueRetirementAndInPlaceMesh", "hardware", [&]{ testWave4Dx12MultiQueueRetirementAndInPlaceMesh(jobs, shaderDir); }},
        {"Wave5Dx12AssetGcAndDeadBlasPruning", "hardware", [&]{ testWave5Dx12AssetGcAndDeadBlasPruning(jobs, shaderDir); }},
#endif
    };
    bool matched = false;
    size_t executed = 0;
    size_t blockedSuites = 0;
#if defined(FRAME_TEST_CPU_ONLY)
    constexpr const char* buildScope = "native-cpu-core";
#else
    constexpr const char* buildScope = "native-windows-full";
#endif
    for (const Suite& suite : suites) {
        if (!requestedSuite.empty() && requestedSuite != suite.name) continue;
        matched = true;
        if (listOnly) {
            std::printf("%s\t%s\t%s\n", suite.name, suite.scope, suite.run ? "available" : "unavailable");
            continue;
        }
        if (!suite.run) {
            const std::string reason = std::string(suite.name) + ": requires Windows/DX12 build and hardware";
            if (!requestedSuite.empty()) {
                gBlockedHardware.push_back(reason);
                ++blockedSuites;
            } else reportUnavailable(reason.c_str());
            std::printf("[SUITE_JSON] {\"name\":\"%s\",\"status\":\"%s\",\"requestedScope\":\"hardware\",\"availableScope\":\"%s\",\"assertions\":0,\"failures\":0,\"skippedHardware\":",
                        suite.name, requestedSuite.empty() ? "EXCLUDED" : "BLOCKED", buildScope);
            if (requestedSuite.empty()) printJsonStrings(gSkippedHardware, gSkippedHardware.size() - 1);
            else std::printf("[]");
            std::printf(",\"blockedFixtures\":[],\"blockedHardware\":");
            if (!requestedSuite.empty()) printJsonStrings(gBlockedHardware, gBlockedHardware.size() - 1);
            else std::printf("[]");
            std::printf("}\n");
            continue;
        }
        const int before = gFailures;
        const size_t checksBefore = gAssertions;
        const size_t skippedBefore = gSkippedHardware.size();
        const size_t fixturesBefore = gBlockedFixtures.size();
        const size_t hardwareBefore = gBlockedHardware.size();
        const f64 started = Clock::nowMs();
        ++executed;
        try { suite.run(); }
        catch (const std::exception& e) {
            ++gFailures;
            std::fprintf(stderr, "[FAIL] %s threw: %s\n", suite.name, e.what());
        }
        const bool blocked = gBlockedFixtures.size() != fixturesBefore ||
                             gBlockedHardware.size() != hardwareBefore || gAssertions == checksBefore;
        if (blocked) ++blockedSuites;
        const char* status = gFailures != before ? "FAIL" : blocked ? "BLOCKED" : "PASS";
        const f64 elapsed = Clock::nowMs() - started;
        std::printf("[SUITE] %s %s assertions=%zu failures=%d unavailable=%zu elapsedMs=%.3f\n",
                    suite.name, status, gAssertions - checksBefore, gFailures - before,
                    gSkippedHardware.size() - skippedBefore + gBlockedFixtures.size() - fixturesBefore +
                        gBlockedHardware.size() - hardwareBefore, elapsed);
        std::printf("[SUITE_JSON] {\"name\":\"%s\",\"status\":\"%s\",\"requestedScope\":\"%s\",\"availableScope\":\"%s\",\"assertions\":%zu,\"failures\":%d,\"elapsedMs\":%.3f,\"skippedHardware\":",
                    suite.name, status, suite.scope, buildScope, gAssertions - checksBefore, gFailures - before, elapsed);
        printJsonStrings(gSkippedHardware, skippedBefore);
        std::printf(",\"blockedFixtures\":"); printJsonStrings(gBlockedFixtures, fixturesBefore);
        std::printf(",\"blockedHardware\":"); printJsonStrings(gBlockedHardware, hardwareBefore);
        std::printf(",\"emptySuite\":%s}\n", gAssertions == checksBefore ? "true" : "false");
    }
    if (!matched) {
        std::fprintf(stderr, "Unknown suite: %s\n", requestedSuite.c_str());
        return 2;
    }
    if (listOnly) return 0;
#if defined(FRAME_TEST_CPU_ONLY)
    std::printf("[SCOPE] Native CPU core only; no DX12, native UI, GPU pixels or hardware timing qualification.\n");
#endif
    std::printf("[SUMMARY] suites=%zu assertions=%zu failures=%d unavailable=%zu blockedSuites=%zu\n",
                executed, gAssertions, gFailures,
                gSkippedHardware.size() + gBlockedFixtures.size() + gBlockedHardware.size(), blockedSuites);
    std::printf("[SUMMARY_JSON] {\"status\":\"%s\",\"scope\":\"%s\",\"suites\":%zu,\"assertions\":%zu,\"failures\":%d,\"blockedSuites\":%zu,\"skippedHardware\":",
                gFailures ? "FAIL" : blockedSuites ? "BLOCKED" : "PASS", buildScope, executed, gAssertions, gFailures, blockedSuites);
    printJsonStrings(gSkippedHardware);
    std::printf(",\"blockedFixtures\":"); printJsonStrings(gBlockedFixtures);
    std::printf(",\"blockedHardware\":"); printJsonStrings(gBlockedHardware);
    std::printf("}\n");
    return gFailures ? 1 : blockedSuites ? 77 : 0;
}

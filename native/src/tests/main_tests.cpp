#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "core/types.hpp"
#include "editor/command_bus.hpp"
#include "editor/selection_tools.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/gpu_geometry_generator.hpp"
#include "geometry/primitives.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/spline_patch.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/streamline_bridge.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
#include "render/dxr_accel.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/gpu_spline_patch.hpp"
#include "render/material_system.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

FRAME_EXPORT_DX12_AGILITY_SDK()

using namespace frame;

static int gFailures = 0;

#define CHECK(cond, msg)                                                              \
    do {                                                                              \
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
    for (u32 f = 0; f < 6; ++f) {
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

    targets.destroy(dx12);
    renderer.shutdown();
    dx12.shutdown();
}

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
        if (!std::filesystem::exists(path)) continue;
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

static void testSharedSlangParity(const std::filesystem::path& shaderDir) {
    std::printf("[Test] SYNC-003 Shared Slang -> DXIL & WGSL Build Outputs ...\n");
    const std::filesystem::path pbrDxil  = shaderDir / "shared_pbr_eval.dxil";
    const std::filesystem::path curvDxil = shaderDir / "shared_curv_eval.dxil";
    const std::filesystem::path pbrWgsl  = shaderDir / "wgsl" / "frame_pbr_shared.wgsl";
    const std::filesystem::path curvWgsl = shaderDir / "wgsl" / "frame_curvature_shared.wgsl";

    CHECK(std::filesystem::exists(pbrDxil) && std::filesystem::file_size(pbrDxil) > 256, "shared_pbr_eval.dxil compiled");
    CHECK(std::filesystem::exists(curvDxil) && std::filesystem::file_size(curvDxil) > 256, "shared_curv_eval.dxil compiled");
    CHECK(std::filesystem::exists(pbrWgsl) && std::filesystem::file_size(pbrWgsl) > 512, "wgsl/frame_pbr_shared.wgsl compiled");
    CHECK(std::filesystem::exists(curvWgsl) && std::filesystem::file_size(curvWgsl) > 512, "wgsl/frame_curvature_shared.wgsl compiled");

    auto readText = [](const std::filesystem::path& p) {
        std::ifstream f(p);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    const std::string pbrText  = readText(pbrWgsl);
    const std::string curvText = readText(curvWgsl);
    CHECK(pbrText.find("@compute") != std::string::npos && pbrText.find("csSharedPbrEval") != std::string::npos,
          "frame_pbr_shared.wgsl contains @compute csSharedPbrEval");
    CHECK(curvText.find("@compute") != std::string::npos && curvText.find("csSharedCurvatureEval") != std::string::npos,
          "frame_curvature_shared.wgsl contains @compute csSharedCurvatureEval");
    std::printf("  Slang dual outputs: PBR WGSL=%zu B, Curvature WGSL=%zu B\n", pbrText.size(), curvText.size());
}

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

    CHECK(bus.dispatch("scene.select", {{"entity", frontId}}).ok, "CommandBus scene.select succeeded");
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
    CHECK(dl.lines.size() > 20 && dl.tris.size() == 9 && dl.quads.size() == 4,
          "TransformGizmo emitted full 3-axis Move/Rotate/Scale artwork");

    // Project X axis midpoint and test hitTest + drag + Escape cancel
    Vec2f originPx{}, xEndPx{};
    CHECK(cam.projectWorldToScreen({0.0, 0.0, 0.0}, 1280, 720, originPx), "Project gizmo origin");
    const f64 armW = cam.worldPerPixelAt({0.0, 0.0, 0.0}, 720) * 78.0;
    CHECK(cam.projectWorldToScreen({armW, 0.0, 0.0}, 1280, 720, xEndPx), "Project gizmo +X tip");
    const Vec2f midX = (originPx + xEndPx) * 0.5f;
    CHECK(gizmo.hitTest(scene, cam, 1280, 720, 1.0f, midX.x, midX.y) == editor::GizmoPart::MoveX, "Gizmo hitTest detects MoveX");

    CHECK(gizmo.beginDrag(scene, cam, 1280, 720, 1.0f, midX.x, midX.y), "Gizmo beginDrag MoveX");
    gizmo.updateDrag(scene, cam, 1280, 720, midX.x + 120.0f, midX.y);
    scene.evaluateHierarchy(jobs);
    CHECK(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x > 0.5, "Gizmo MoveX translated entity");
    gizmo.cancelDrag(scene);
    scene.evaluateHierarchy(jobs);
    CHECK(std::abs(scene.worldTransforms()[scene.toDense(frontId)].translationVec().x) < 1e-9 && scene.undoDepth() == 0,
          "Gizmo Escape cancel restored transform with 0 Undo entries");

    // Drag and commit -> Undo -> Redo
    CHECK(gizmo.beginDrag(scene, cam, 1280, 720, 1.0f, midX.x, midX.y), "Gizmo beginDrag MoveX commit");
    gizmo.updateDrag(scene, cam, 1280, 720, midX.x + 120.0f, midX.y);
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
    gizmo.updateDrag(scene, cam, 1280, 720, midX.x + 80.0f, midX.y);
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
    if (std::filesystem::exists(zooPath)) {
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
    if (std::filesystem::exists(carPath)) {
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
        CHECK(buildRmfRibbonPlan(*blob.data, SplinePatchOptions{.subdiv = 6}, plan), "buildRmfRibbonPlan curved cube");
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
    if (std::filesystem::exists(uniquePath)) {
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
    if (std::filesystem::exists(carPath)) {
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

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t exePathBuf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
    const std::filesystem::path exeDir    = std::filesystem::path(exePathBuf).parent_path();
    const std::filesystem::path shaderDir = exeDir / "shaders";
    // Repo root: exe is at <repo>/native/build/<cfg>/frame_tests.exe
    const std::filesystem::path repoRoot  = exeDir.parent_path().parent_path().parent_path();

    JobSystem jobs;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--export-sample=")) {
            return runCliExportSample(std::filesystem::path(arg.substr(16)), jobs);
        }
        if (arg.starts_with("--verify-hash=")) {
            return runCliVerifyHash(std::filesystem::path(arg.substr(14)), jobs);
        }
    }

    testCoreMath();
    testSoaScene500k(jobs);
    testMeshletizer();
    testSplinePatchGenerator();
    testHashCodecAndRealFiles(jobs, repoRoot);
    testSharedSlangParity(shaderDir);
    testEditorCoreGizmoCommandBus(jobs);
    testStage2MaterialsAndGpuRmfSplinePatch(jobs, shaderDir, repoRoot);
    testStage3DxrPathTracerAndStreamline(jobs, exeDir, shaderDir, repoRoot);
    testDx12Hardware500k(jobs, shaderDir);

    if (gFailures == 0) {
        std::printf("\n=== ALL FRAME NATIVE TESTS PASSED (0 failures) ===\n");
        return 0;
    }
    std::fprintf(stderr, "\n=== FRAME NATIVE TESTS FAILED (%d failures) ===\n", gFailures);
    return 1;
}

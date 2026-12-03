#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/primitives.hpp"
#include "geometry/spline_patch.hpp"
#include "gpu/dx12_context.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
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
    testDx12Hardware500k(jobs, shaderDir);

    if (gFailures == 0) {
        std::printf("\n=== ALL FRAME NATIVE TESTS PASSED (0 failures) ===\n");
        return 0;
    }
    std::fprintf(stderr, "\n=== FRAME NATIVE TESTS FAILED (%d failures) ===\n", gFailures);
    return 1;
}

#include "io/extra_io.hpp"
#include "io/file_policy.hpp"
#include "io/polygon_import.hpp"
#include "io/uri.hpp"

#include "core/utf8_path.hpp"
#include "core/protocol_json.hpp"
#include "editor/plugin_contract.hpp"
#include "geometry/spline_authoring.hpp"
#include "geometry/spline_font.hpp"
#include "geometry/spline_edit.hpp"
#include "io/gltf_io.hpp"
#include "io/three_mf_writer.hpp"
#include "io/hash_codec.hpp"
#include "io/web_io.hpp"
#ifndef __EMSCRIPTEN__
#include "io/player_overlay.hpp"
#ifdef _WIN32
#include "platform/executable_path.hpp"
#endif
#endif
#include "io/step_io.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <limits>
#include <new>
#include <stdexcept>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace frame::io {

namespace {

bool finitePosition(Vec3d p) {
    constexpr f64 limit = static_cast<f64>(std::numeric_limits<f32>::max());
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::abs(p.x) <= limit && std::abs(p.y) <= limit && std::abs(p.z) <= limit;
}

template<class F>
bool checkedExtraImport(F&& parse, MeshImportResult& outResult, std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        return parse();
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (outError) *outError = "Import allocation failed";
    } catch (const std::length_error&) {
        if (outError) *outError = "Import exceeds addressable storage";
    }
    outResult = {};
    return false;
#endif
}

bool finiteImportedSceneMetrics(const SceneStore& scene, size_t entityBase, const MeshImportResult& result) {
    const auto& box = result.worldBounds;
    if (!finitePosition({box.min.x, box.min.y, box.min.z}) ||
        !finitePosition({box.max.x, box.max.y, box.max.z}) ||
        box.min.x > box.max.x || box.min.y > box.max.y || box.min.z > box.max.z) return false;
    for (size_t i = entityBase; i < scene.count(); ++i) {
        const auto& sphere = scene.localSpheres()[i];
        if (!std::isfinite(sphere.x) || !std::isfinite(sphere.y) || !std::isfinite(sphere.z) ||
            !std::isfinite(sphere.r) || sphere.r < 0.0f) return false;
    }
    return true;
}

template<class F>
bool importMeshTransaction(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                           MeshImportResult& outResult, bool merge, std::string* outError,
                           F&& parse) {
    return checkedExtraImport([&] {
        // Stage authoring and new geometry only. Existing polygon buffers stay
        // in place, and invalid input never clears or partially appends a scene.
        SceneStore staged = scene;
        staged.setCanonicalMeshesRef(nullptr);
        staged.setSurfaceClonerMeshes({});
        std::vector<CanonicalMesh> importedMeshes;
        MeshImportResult importedResult{};
        const size_t meshBase = merge ? meshes.size() : 0;
        if (meshBase >= kInvalidU32 ||
            !parse(staged, importedMeshes, importedResult, meshBase)) return false;
        for (const auto& mesh : importedMeshes) {
            if (!finiteImportMeshMetrics(mesh)) {
                if (outError) *outError = "Imported mesh has nonfinite derived geometry";
                return false;
            }
        }
        if (!finiteImportedSceneMetrics(staged, merge ? scene.count() : 0, importedResult)) {
            if (outError) *outError = "Imported geometry has nonfinite bounds or radius";
            return false;
        }
        if (importedMeshes.size() >= kInvalidU32 - meshBase) {
            if (outError) *outError = "Too many imported meshes";
            return false;
        }
        if (merge) {
            if (importedMeshes.size() > meshes.max_size() - meshes.size()) return false;
            meshes.reserve(meshes.size() + importedMeshes.size());
            for (auto& mesh : importedMeshes) meshes.push_back(std::move(mesh));
        } else {
            meshes = std::move(importedMeshes);
        }
        scene = std::move(staged);
        scene.setCanonicalMeshesRef(&meshes);
        scene.setSurfaceClonerMeshes(meshes);
        outResult = std::move(importedResult);
        return true;
    }, outResult, outError);
}

u32 readU32LE(const u8* p) { u32 v; std::memcpy(&v, p, 4); return v; }
void finalizeImportedMesh(CanonicalMesh&& cm,
                          const std::string& entityName,
                          SceneStore& scene,
                          std::vector<CanonicalMesh>& meshes,
                          JobSystem& jobs,
                          MeshImportResult& outResult,
                          bool merge, size_t meshBase = 0) {
    cm.name = entityName;
    cm.computeCreaseNormals();
    cm.recomputeBounds();
    if (!merge) {
        scene.clear();
        meshes.clear();
    }
    const u32 meshIdx = static_cast<u32>(meshBase + meshes.size());
    const BoundingSphere4f sp = cm.sphere;
    const Aabb3f box = cm.bounds;
    meshes.push_back(std::move(cm));

    EntityCreateDesc desc{};
    desc.guid = nextImportGuid();
    desc.name        = entityName;
    desc.kind        = EntityKind::Mesh;
    desc.meshIndex   = meshIdx;
    desc.localSphere = sp;
    const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import " + entityName) : scene.createEntity(desc);
    scene.evaluateHierarchy(jobs);

    outResult.importedEntities = 1;
    outResult.importedMeshes   = 1;
    outResult.rootEntities     = {eid};
    outResult.worldBounds      = box;
}

template<class Position>
bool collectExportableGeometry(const SceneStore& scene,
                               std::span<const CanonicalMesh> meshes,
                               f64 sceneToMmScale,
                               std::vector<Position>& outPos,
                               std::vector<u32>& outIdx) {
    outPos.clear();
    outIdx.clear();
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        if (cm.positions.size() > UINT32_MAX - outPos.size()) return false;
        const u32 base = static_cast<u32>(outPos.size());
        const bool flip = (occ.world.determinant3x3() < 0.0);
        for (const Vec3f& p : cm.positions) {
            const Vec3d wp = occ.world.transformPoint({p.x, p.y, p.z}) * sceneToMmScale;
            if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z) ||
                !std::isfinite(static_cast<f32>(wp.x)) || !std::isfinite(static_cast<f32>(wp.y)) ||
                !std::isfinite(static_cast<f32>(wp.z))) {
                return false;
            }
            using Scalar = decltype(Position{}.x);
            outPos.push_back({static_cast<Scalar>(wp.x), static_cast<Scalar>(wp.y), static_cast<Scalar>(wp.z)});
        }
        for (size_t t = 0; t + 2 < cm.indices.size(); t += 3) {
            outIdx.push_back(base + cm.indices[t + 0]);
            outIdx.push_back(base + cm.indices[t + (flip ? 2 : 1)]);
            outIdx.push_back(base + cm.indices[t + (flip ? 1 : 2)]);
        }
    }
    return true;
}

Mat4d unpackAffine12(const std::array<f64, 12>& a, f64 translationScale = 1.0) {
    Mat4d r{};
    r.m[0]  = a[0]; r.m[1]  = a[1]; r.m[2]  = a[2];  r.m[3]  = 0.0;
    r.m[4]  = a[3]; r.m[5]  = a[4]; r.m[6]  = a[5];  r.m[7]  = 0.0;
    r.m[8]  = a[6]; r.m[9]  = a[7]; r.m[10] = a[8];  r.m[11] = 0.0;
    r.m[12] = a[9]  * translationScale;
    r.m[13] = a[10] * translationScale;
    r.m[14] = a[11] * translationScale;
    r.m[15] = 1.0;
    return r;
}

Aabb3f transformAabb(const Aabb3f& box, const Mat4d& world) {
    Aabb3f out{};
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            for (int iz = 0; iz < 2; ++iz) {
                const Vec3d c{ix ? box.max.x : box.min.x,
                              iy ? box.max.y : box.min.y,
                              iz ? box.max.z : box.min.z};
                const Vec3d w = world.transformPoint(c);
                out.expand({static_cast<f32>(w.x), static_cast<f32>(w.y), static_cast<f32>(w.z)});
            }
        }
    }
    return out;
}

#ifndef __EMSCRIPTEN__
bool extractXmlAttr(std::string_view tag, std::string_view attrName, std::string& outVal) {
    size_t pos = 0;
    while (pos < tag.size()) {
        const size_t found = tag.find(attrName, pos);
        if (found == std::string_view::npos) return false;
        const bool startOk = (found == 0 || std::isspace(static_cast<unsigned char>(tag[found - 1])));
        size_t eq = found + attrName.size();
        while (eq < tag.size() && std::isspace(static_cast<unsigned char>(tag[eq]))) ++eq;
        if (startOk && eq < tag.size() && tag[eq] == '=') {
            ++eq;
            while (eq < tag.size() && std::isspace(static_cast<unsigned char>(tag[eq]))) ++eq;
            if (eq < tag.size() && (tag[eq] == '"' || tag[eq] == '\'')) {
                const char q = tag[eq++];
                const size_t end = tag.find(q, eq);
                if (end != std::string_view::npos) {
                    outVal.assign(tag.substr(eq, end - eq));
                    return true;
                }
            }
        }
        pos = found + 1;
    }
    return false;
}
#endif

} // namespace

// =============================================================================
// 1-2. PLY and VTK readers share the editor import transaction.
// =============================================================================

static bool importPolygons(PolygonReader reader, std::span<const u8> bytes, const std::string& name,
                           SceneStore& scene, std::vector<CanonicalMesh>& meshes, JobSystem& jobs,
                           MeshImportResult& result, bool merge, f64 scale, std::string* error, size_t meshBase) {
    PolygonInput input;
    if (!reader(bytes, scale, input, error)) return false;
    CanonicalMesh cm;
    cm.positions = std::move(input.positions);
    cm.indices = std::move(input.indices);
    finalizeImportedMesh(std::move(cm), name, scene, meshes, jobs, result, merge, meshBase);
    return true;
}

bool writeIndexedMeshHeader(bool vtk, u64 vertices, u64 triangles, std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    if (triangles == 0u || vertices > (vtk ? 0x7fffffffull : 0xffffffffull) ||
        (vtk && triangles * 4ull > 0x7fffffffull)) {
        if (outError) *outError = "Export geometry exceeds index limits";
        return false;
    }
    std::ostringstream hdr;
    if (vtk) {
        hdr << "# vtk DataFile Version 3.0\nFrame millimeters Y-up\nBINARY\nDATASET POLYDATA\nPOINTS "
            << vertices << " float\n";
    } else {
        hdr << "ply\nformat binary_little_endian 1.0\ncomment Frame millimeters Y-up\nelement vertex "
            << vertices << "\nproperty float x\nproperty float y\nproperty float z\nelement face "
            << triangles << "\nproperty list uchar uint vertex_indices\nend_header\n";
    }
    const std::string hs = hdr.str();
    outBytes.assign(hs.begin(), hs.end());
    return true;
}

void writeIndexedMeshVtkPolygonsHeader(u32 triangles, std::vector<u8>& outBytes) {
    const std::string s = "\nPOLYGONS " + std::to_string(triangles) + " " + std::to_string(static_cast<u64>(triangles) * 4ull) + "\n";
    outBytes.assign(s.begin(), s.end());
}

bool writeIndexedMeshVertices(bool vtk, std::span<const f32> xyz, const f64* world16OrNull,
                              std::vector<u8>& outBytes, std::string* outError) {
    outBytes.clear();
    if (xyz.size() % 3u != 0u) {
        if (outError) *outError = "Invalid vertex coordinate buffer";
        return false;
    }
    const size_t n = xyz.size() / 3u;
    outBytes.resize(n * 12u);
    auto writeF32 = [&](size_t off, f32 v) {
        u32 bits = 0u;
        std::memcpy(&bits, &v, 4u);
        if (vtk) {
            outBytes[off + 0] = static_cast<u8>((bits >> 24) & 0xFFu);
            outBytes[off + 1] = static_cast<u8>((bits >> 16) & 0xFFu);
            outBytes[off + 2] = static_cast<u8>((bits >> 8) & 0xFFu);
            outBytes[off + 3] = static_cast<u8>(bits & 0xFFu);
        } else {
            std::memcpy(outBytes.data() + off, &bits, 4u);
        }
    };
    constexpr f64 kMaxF32 = 3.402823466e38;
    for (size_t i = 0; i < n; ++i) {
        const f64 x = xyz[i * 3u + 0u], y = xyz[i * 3u + 1u], z = xyz[i * 3u + 2u];
        f64 q[3] = {x, y, z};
        if (world16OrNull) {
            const f64* m = world16OrNull;
            q[0] = m[0] * x + m[4] * y + m[8]  * z + m[12];
            q[1] = m[1] * x + m[5] * y + m[9]  * z + m[13];
            q[2] = m[2] * x + m[6] * y + m[10] * z + m[14];
        }
        for (int k = 0; k < 3; ++k) {
            if (!std::isfinite(q[k]) || std::abs(q[k]) > kMaxF32) {
                outBytes.clear();
                if (outError) *outError = "PLY coordinate exceeds Float32 range";
                return false;
            }
            writeF32(i * 12u + static_cast<size_t>(k) * 4u, static_cast<f32>(q[k]));
        }
    }
    return true;
}

void writeIndexedMeshFaces(bool vtk, std::span<const u32> indices, u32 baseVertex, bool flipWinding,
                           std::vector<u8>& outBytes) {
    outBytes.clear();
    const size_t tc = indices.size() / 3u;
    const size_t stride = vtk ? 16u : 13u;
    outBytes.resize(tc * stride);
    auto writeU32 = [&](size_t off, u32 v) {
        if (vtk) {
            outBytes[off + 0] = static_cast<u8>((v >> 24) & 0xFFu);
            outBytes[off + 1] = static_cast<u8>((v >> 16) & 0xFFu);
            outBytes[off + 2] = static_cast<u8>((v >> 8) & 0xFFu);
            outBytes[off + 3] = static_cast<u8>(v & 0xFFu);
        } else {
            std::memcpy(outBytes.data() + off, &v, 4u);
        }
    };
    for (size_t i = 0; i < tc; ++i) {
        const size_t off = i * stride;
        if (vtk) writeU32(off, 3u);
        else outBytes[off] = 3u;
        const size_t iOff = off + (vtk ? 4u : 1u);
        writeU32(iOff + 0u, baseVertex + indices[i * 3u + 0u]);
        writeU32(iOff + 4u, baseVertex + indices[i * 3u + (flipWinding ? 2u : 1u)]);
        writeU32(iOff + 8u, baseVertex + indices[i * 3u + (flipWinding ? 1u : 2u)]);
    }
}

bool exportSceneToPlyBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, bool binary, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<Vec3f> pos;
    std::vector<u32> idx;
    if (!collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx)) return false;
    if (pos.empty() || idx.size() < 3) return false;
    const size_t tc = idx.size() / 3;

    if (binary) {
        std::vector<u8> hdr, verts, faces;
        if (!writeIndexedMeshHeader(false, pos.size(), tc, hdr)) return false;
        const std::span<const f32> xyz(reinterpret_cast<const f32*>(pos.data()), pos.size() * 3u);
        if (!writeIndexedMeshVertices(false, xyz, nullptr, verts)) return false;
        writeIndexedMeshFaces(false, idx, 0u, false, faces);
        outBytes.reserve(hdr.size() + verts.size() + faces.size());
        outBytes.insert(outBytes.end(), hdr.begin(), hdr.end());
        outBytes.insert(outBytes.end(), verts.begin(), verts.end());
        outBytes.insert(outBytes.end(), faces.begin(), faces.end());
    } else {
        std::ostringstream hdr;
        hdr << "ply\nformat ascii 1.0\ncomment Frame millimeters Y-up\nelement vertex " << pos.size()
            << "\nproperty float x\nproperty float y\nproperty float z\nelement face " << tc
            << "\nproperty list uchar uint vertex_indices\nend_header\n";
        std::ostringstream body;
        body << std::setprecision(std::numeric_limits<f32>::max_digits10);
        for (const auto& p : pos) body << p.x << ' ' << p.y << ' ' << p.z << '\n';
        for (size_t t = 0; t < tc; ++t) body << "3 " << idx[t * 3 + 0] << ' ' << idx[t * 3 + 1] << ' ' << idx[t * 3 + 2] << '\n';
        const std::string all = hdr.str() + body.str();
        outBytes.assign(all.begin(), all.end());
    }
    return true;
}

// =============================================================================
// 3. 3MF (Unified C++23 Web-Contract Decoder -> SceneStore)
// =============================================================================

static bool import3mfBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};
    auto fail = [&](const char* why) { if (outError) *outError = why; return false; };
    if (!std::isfinite(mmToSceneScale) || mmToSceneScale <= 0.0) return fail("Invalid 3MF unit scale");

    Parsed3mfScene parsed{};
    if (!decode3mfWeb(bytes, parsed, outError)) return false;

    for (const auto& m : parsed.meshes) {
        for (size_t i = 0; i + 2 < m.positions.size(); i += 3) {
            const Vec3d p{m.positions[i] * mmToSceneScale, m.positions[i + 1] * mmToSceneScale, m.positions[i + 2] * mmToSceneScale};
            if (!finitePosition(p)) return fail("3MF vertex outside finite Float32 range");
        }
    }

    if (!merge) { scene.clear(); meshes.clear(); }
    const size_t matsBefore = merge ? scene.materials().size() : 0u;

    std::vector<u32> createdMats;
    createdMats.reserve(parsed.materials.size());
    for (const auto& m : parsed.materials) {
        MaterialRecord mr{};
        mr.uid       = nextImportGuid();
        mr.name      = m.name;
        mr.h         = m.h;
        mr.s         = m.s;
        mr.l         = m.l;
        mr.rough     = m.rough;
        mr.metal     = m.metal;
        mr.opac      = m.opac;
        mr.alphaMode = m.alphaMode;
        createdMats.push_back(scene.addMaterial(std::move(mr)));
    }

    struct BuiltMeshInfo {
        u32              meshIdx = kInvalidU32;
        BoundingSphere4f sphere{};
        Aabb3f           bounds{};
        i32              primaryMat = -1;
    };
    std::vector<BuiltMeshInfo> builtMeshes(parsed.meshes.size());
    for (size_t mi = 0; mi < parsed.meshes.size(); ++mi) {
        const auto& src = parsed.meshes[mi];
        CanonicalMesh cm{};
        cm.positions.resize(src.positions.size() / 3u);
        for (size_t v = 0; v < cm.positions.size(); ++v) {
            cm.positions[v] = {
                static_cast<f32>(static_cast<f64>(src.positions[v * 3u + 0u]) * mmToSceneScale),
                static_cast<f32>(static_cast<f64>(src.positions[v * 3u + 1u]) * mmToSceneScale),
                static_cast<f32>(static_cast<f64>(src.positions[v * 3u + 2u]) * mmToSceneScale)
            };
        }
        cm.indices = src.indices;
        const size_t triCount = cm.indices.size() / 3u;
        cm.triMaterialIds.assign(triCount, 0u);
        i32 primaryMat = -1;
        MaterialSlotMap slots;
        for (const auto& r : src.ranges) {
            if (r.material < 0 || static_cast<size_t>(r.material) >= createdMats.size()) continue;
            if (primaryMat < 0) primaryMat = r.material;
            const u32 matId = createdMats[static_cast<size_t>(r.material)];
            const auto slot = cm.materialSlot(matId, slots);
            if (!slot) {
                if (outError) *outError = "Invalid 3MF material";
                return false;
            }
            const size_t endTri = std::min<size_t>(triCount, static_cast<size_t>(r.start) + r.count);
            if (r.start < endTri) cm.triMaterialIds.fill(r.start, endTri - r.start, slot);
        }
        cm.computeCreaseNormals();
        cm.recomputeBounds();
        BuiltMeshInfo info{};
        info.meshIdx    = static_cast<u32>(meshBase + meshes.size());
        info.sphere     = cm.sphere;
        info.bounds     = cm.bounds;
        info.primaryMat = primaryMat;
        builtMeshes[mi] = info;
        meshes.push_back(std::move(cm));
    }

    size_t meshObjCount = 0;
    size_t soleMeshObj = 0;
    size_t rootCount = 0;
    for (size_t i = 0; i < parsed.objects.size(); ++i) {
        if (parsed.objects[i].parentIndex < 0) ++rootCount;
        if (parsed.objects[i].meshIndex >= 0) { ++meshObjCount; soleMeshObj = i; }
    }

    HistoryEntry mergeHist{};
    mergeHist.label = "Import 3MF";
    if (merge) {
        for (size_t mi = matsBefore; mi < scene.materials().size(); ++mi) {
            mergeHist.ops.push_back(HistoryMaterialOp{static_cast<u32>(mi), true, MaterialRecord{}, scene.materials()[mi]});
        }
    }
    std::vector<std::pair<EntityId, Aabb3f>> meshBoundsList;

    if (meshObjCount == 1u) {
        const auto& obj = parsed.objects[soleMeshObj];
        Mat4d combined = unpackAffine12(obj.matrix, mmToSceneScale);
        i32 p = obj.parentIndex;
        while (p >= 0 && static_cast<size_t>(p) < parsed.objects.size()) {
            combined = Mat4d::mulAffine(unpackAffine12(parsed.objects[static_cast<size_t>(p)].matrix, mmToSceneScale), combined);
            p = parsed.objects[static_cast<size_t>(p)].parentIndex;
        }
        const auto& info = builtMeshes[static_cast<size_t>(obj.meshIndex)];
        const std::string effName = !name.empty() ? name : obj.name;
        meshes[info.meshIdx - meshBase].name = effName;
        EntityCreateDesc desc{};
        desc.guid        = nextImportGuid();
        desc.name        = effName;
        desc.kind        = EntityKind::Mesh;
        desc.local       = combined;
        desc.meshIndex   = info.meshIdx;
        desc.localSphere = info.sphere;
        if (info.primaryMat >= 0) {
            desc.materialId = createdMats[static_cast<size_t>(info.primaryMat)];
            desc.colorRgba8 = parsed.materials[static_cast<size_t>(info.primaryMat)].rgba8;
        }
        const EntityId eid = scene.createEntity(desc);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        outResult.rootEntities.push_back(eid);
        outResult.importedEntities = 1;
        outResult.importedMeshes   = 1;
        meshBoundsList.emplace_back(eid, info.bounds);
    } else {
        EntityId wrapperGroup = EntityId::invalid();
        if (rootCount > 1u) {
            EntityCreateDesc gd{};
            gd.guid = nextImportGuid();
            gd.name = name.empty() ? "3MF_Assembly" : name;
            gd.kind = EntityKind::Group;
            wrapperGroup = scene.createEntity(gd);
            if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(wrapperGroup)});
            outResult.rootEntities.push_back(wrapperGroup);
            ++outResult.importedEntities;
        }
        std::vector<EntityId> createdIds(parsed.objects.size(), EntityId::invalid());
        for (size_t i = 0; i < parsed.objects.size(); ++i) {
            const auto& obj = parsed.objects[i];
            const EntityId parent = (obj.parentIndex >= 0 && static_cast<size_t>(obj.parentIndex) < i)
                                        ? createdIds[static_cast<size_t>(obj.parentIndex)]
                                        : wrapperGroup;
            EntityCreateDesc desc{};
            desc.guid   = nextImportGuid();
            desc.name   = obj.name;
            desc.parent = parent;
            desc.local  = unpackAffine12(obj.matrix, mmToSceneScale);
            if (obj.meshIndex >= 0) {
                const auto& info = builtMeshes[static_cast<size_t>(obj.meshIndex)];
                if (meshes[info.meshIdx - meshBase].name.empty()) meshes[info.meshIdx - meshBase].name = obj.name;
                desc.kind        = EntityKind::Mesh;
                desc.meshIndex   = info.meshIdx;
                desc.localSphere = info.sphere;
                if (info.primaryMat >= 0) {
                    desc.materialId = createdMats[static_cast<size_t>(info.primaryMat)];
                    desc.colorRgba8 = parsed.materials[static_cast<size_t>(info.primaryMat)].rgba8;
                }
                ++outResult.importedMeshes;
            } else {
                desc.kind = EntityKind::Group;
            }
            const EntityId eid = scene.createEntity(desc);
            createdIds[i] = eid;
            if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
            if (!parent.isValid()) outResult.rootEntities.push_back(eid);
            ++outResult.importedEntities;
            if (obj.meshIndex >= 0) {
                meshBoundsList.emplace_back(eid, builtMeshes[static_cast<size_t>(obj.meshIndex)].bounds);
            }
        }
    }

    if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    scene.evaluateHierarchy(jobs);

    Aabb3f totalBounds{};
    for (const auto& [eid, box] : meshBoundsList) {
        const u32 slot = scene.toDense(eid);
        if (slot != kInvalidU32) {
            const Aabb3f wb = transformAabb(box, scene.worldTransforms()[slot]);
            totalBounds.expand(wb.min);
            totalBounds.expand(wb.max);
        }
    }
    outResult.worldBounds = totalBounds;
    return true;
}

bool exportSceneTo3mfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<EvaluatedOccurrence> occurrences;
    if (!scene.collectEvaluatedOccurrences(occurrences, false)) return false;

    std::vector<ThreeMfMaterial> materials;
    std::unordered_map<u32, u32> byColor;
    auto color = [&](u32 rgba, std::string_view name) {
        auto [it, inserted] = byColor.try_emplace(rgba, static_cast<u32>(materials.size()));
        if (inserted) materials.push_back({.name = name.empty() ? "Mat_" + std::to_string(materials.size() + 1) : std::string(name), .rgba8 = rgba});
        return it->second;
    };
    std::unordered_map<u32, u32> byMaterial;
    auto material = [&](u32 id, u32 fallback) {
        if (id >= scene.materials().size()) return fallback;
        auto [it, inserted] = byMaterial.try_emplace(id);
        if (inserted) {
            const auto& m = scene.materials()[id];
            it->second = color(m.previewRgba8(), m.name);
        }
        return it->second;
    };

    std::vector<ThreeMfNode> nodes;
    std::unordered_map<u32, u32> owners;
    std::vector<ThreeMfPart> parts;
    struct Source { const CanonicalMesh* mesh; u32 material; };
    std::vector<Source> sources;
    for (const auto& occ : occurrences) {
        if (occ.meshIndex >= meshes.size()) continue;
        const auto& mesh = meshes[occ.meshIndex];
        if (mesh.positions.empty() || mesh.indices.empty()) continue;
        if (mesh.positions.size() > UINT32_MAX || mesh.indices.size() % 3 || mesh.indices.size() / 3 > UINT32_MAX)
            return false;

        auto id = occ.ownerId;
        const bool alive = id.isValid() && scene.isAlive(id);
        const u32 mid = alive ? scene.effectiveMaterialId(id) : UINT32_MAX;
        const u32 base = mid < scene.materials().size() ? material(mid, 0) : color(occ.colorRgba8, {});
        const u32 faceMaterial = material(occ.materialId, base);
        for (u32 m : mesh.materialPalette) material(m, base);

        u32 owner = UINT32_MAX, child = UINT32_MAX;
        while (id.isValid() && scene.isAlive(id)) {
            const u32 slot = scene.toDense(id);
            auto [it, inserted] = owners.try_emplace(slot, static_cast<u32>(nodes.size()));
            if (child == UINT32_MAX) owner = it->second;
            else nodes[child].parent = it->second;
            if (!inserted) break;
            child = it->second;
            nodes.push_back({scene.names()[slot]});
            id = scene.parentOf(id);
        }
        if (owner == UINT32_MAX) {
            owner = static_cast<u32>(nodes.size());
            nodes.push_back({mesh.name});
        }
        parts.push_back({owner, static_cast<u32>(mesh.positions.size()), static_cast<u32>(mesh.indices.size() / 3),
                         base, mesh.indices.size() < 12, occ.world});
        sources.push_back({&mesh, faceMaterial});
    }

    ThreeMfWriter writer;
    std::vector<u8> bytes;
    if (!writer.begin(materials, nodes, std::move(parts), sceneToMmScale, bytes)) return false;
    std::array<u32, 4096> faceColors;
    for (const auto& source : sources) {
        const auto& mesh = *source.mesh;
        if (!writer.vertices(mesh.positions, bytes)) return false;
        const size_t count = mesh.indices.size() / 3;
        for (size_t first = 0; first < count; first += faceColors.size()) {
            const size_t n = std::min(faceColors.size(), count - first);
            for (size_t i = 0; i < n; ++i) {
                const size_t face = first + i;
                const u32 slot = face < mesh.triMaterialIds.size() ? mesh.triMaterialIds[face] : 0;
                faceColors[i] = slot && slot <= mesh.materialPalette.size()
                    ? material(mesh.materialPalette[slot - 1], source.material) : source.material;
            }
            if (!writer.triangles(std::span(mesh.indices).subspan(first * 3, n * 3),
                                  std::span(faceColors).first(n), bytes)) return false;
        }
    }
    if (!writer.finish(bytes)) return false;
    outBytes = std::move(bytes);
    return true;
}

// =============================================================================
// 4. SVG (Unified C++23 Web-Contract Decoder -> SceneStore)
// =============================================================================

static bool importSvgBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    if (!std::isfinite(mmToSceneScale) || mmToSceneScale <= 0.0) {
        if (outError) *outError = "Invalid SVG document or scale";
        return false;
    }

    ParsedSvgScene parsed{};
    SvgDecodeOptions opts{};
    opts.strictNamespace = false;
    opts.preserveGroups  = false;
    if (!decodeSvgWeb(bytes, name, parsed, outError, opts)) return false;

    size_t splineCount = 0;
    size_t soleSplineIdx = 0;
    for (size_t i = 0; i < parsed.objects.size(); ++i) {
        auto& o = parsed.objects[i];
        if (!o.isSpline) continue;
        ++splineCount;
        soleSplineIdx = i;
        rescaleSplineCage(o.cage, mmToSceneScale);
        for (const auto& v : o.cage.vertices) {
            if (!finitePosition(v.pos)) {
                if (outError) *outError = "Malformed or nonfinite SVG geometry";
                return false;
            }
        }
        for (const auto& e : o.cage.segments) {
            if (!finitePosition(e.ha) || !finitePosition(e.hb)) {
                if (outError) *outError = "Malformed or nonfinite SVG geometry";
                return false;
            }
        }
    }
    if (splineCount == 0u) {
        if (outError) *outError = "SVG contained no supported contours";
        return false;
    }

    if (!merge) scene.clear();

    std::vector<EntityId> splineIds;
    if (splineCount == 1u) {
        auto& o = parsed.objects[soleSplineIdx];
        Mat4d combined = unpackAffine12(o.matrix, mmToSceneScale);
        i32 p = o.parentIndex;
        while (p >= 0 && static_cast<size_t>(p) < parsed.objects.size()) {
            combined = Mat4d::mulAffine(unpackAffine12(parsed.objects[static_cast<size_t>(p)].matrix, mmToSceneScale), combined);
            p = parsed.objects[static_cast<size_t>(p)].parentIndex;
        }
        EntityCreateDesc desc{};
        desc.guid            = nextImportGuid();
        desc.name            = !name.empty() ? name : o.name;
        desc.kind            = EntityKind::Spline;
        desc.local           = combined;
        desc.splineData.cage = std::move(o.cage);
        desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
        const EntityId eid   = merge ? scene.createEntityWithUndo(desc, "Import SVG") : scene.createEntity(desc);
        splineIds.push_back(eid);
        outResult.importedEntities = 1;
        outResult.rootEntities     = {eid};
    } else {
        HistoryEntry mergeHist{};
        mergeHist.label = "Import SVG";
        std::vector<EntityId> created(parsed.objects.size(), EntityId::invalid());
        for (size_t i = 0; i < parsed.objects.size(); ++i) {
            auto& o = parsed.objects[i];
            EntityCreateDesc desc{};
            desc.guid   = nextImportGuid();
            desc.name   = (i == 0 && !name.empty()) ? name : o.name;
            desc.parent = (o.parentIndex >= 0 && static_cast<size_t>(o.parentIndex) < i)
                              ? created[static_cast<size_t>(o.parentIndex)]
                              : EntityId::invalid();
            desc.local  = unpackAffine12(o.matrix, mmToSceneScale);
            if (o.isSpline) {
                desc.kind            = EntityKind::Spline;
                desc.splineData.cage = std::move(o.cage);
                desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
            } else {
                desc.kind = EntityKind::Group;
            }
            const EntityId eid = scene.createEntity(desc);
            created[i] = eid;
            if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
            if (!desc.parent.isValid()) outResult.rootEntities.push_back(eid);
            if (o.isSpline) splineIds.push_back(eid);
            ++outResult.importedEntities;
        }
        if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    }

    scene.evaluateHierarchy(jobs);
    Aabb3f totalBounds{};
    for (EntityId eid : splineIds) {
        const u32 slot = scene.toDense(eid);
        const auto* sd = scene.splineData(eid);
        if (slot != kInvalidU32 && sd) {
            const Aabb3f wb = transformAabb(spline_edit::computeCageAabb(sd->cage), scene.worldTransforms()[slot]);
            totalBounds.expand(wb.min);
            totalBounds.expand(wb.max);
        }
    }
    outResult.worldBounds = totalBounds;
    return true;
}

static bool isExportableVisibleSpline(const SceneStore& scene, u32 slot) {
    if (!scene.isSlotVisibleEffective(slot)) return false;
    const EntityKind k = scene.kinds()[slot];
    if (k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
        k == EntityKind::SplinePatch || k == EntityKind::ParamSolid ||
        k == EntityKind::Boolean || k == EntityKind::Unite) {
        return false;
    }
    const EntityId eid = scene.entityIds()[slot];
    const u32 pSlot = scene.parentSlots()[slot];
    if (pSlot != kInvalidU32 && pSlot < scene.count()) {
        const EntityId pid = scene.entityIds()[pSlot];
        const EntityKind pk = scene.kinds()[pSlot];
        const bool pEnabled = (scene.flags()[pSlot] & kEntityEnabled) != 0;
        const bool isGen = (pk == EntityKind::Extrude || pk == EntityKind::Lathe || pk == EntityKind::Sweep ||
                            pk == EntityKind::SplinePatch || pk == EntityKind::Boolean || pk == EntityKind::Unite);
        if (pEnabled && isGen && scene.entityError(pid) == nullptr) {
            if (pk == EntityKind::Unite || scene.meshIndices()[pSlot] != kInvalidU32) return false;
        }
    }
    (void)eid;
    return true;
}

bool exportSceneToSvgBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    if (!std::isfinite(sceneToMmScale) || sceneToMmScale <= 0.0) return false;
    auto fin3 = [](const Vec3d& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    std::ostringstream paths;
    paths << std::setprecision(std::numeric_limits<f64>::max_digits10);
    f64 minX = std::numeric_limits<f64>::infinity(), minY = minX, maxX = -minX, maxY = -minX;
    auto expand2 = [&](f64 x, f64 y) {
        minX = std::min(minX, x); maxX = std::max(maxX, x);
        minY = std::min(minY, y); maxY = std::max(maxY, y);
    };
    bool exported = false;

    // 1. Export all visible, unconsumed editable Splines & ParamSplines as exact cubic Bezier paths (XZ plane, SVG Y-down)!
    for (u32 i = 0; i < scene.count(); ++i) {
        if (!isExportableVisibleSpline(scene, i)) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* sd = scene.splineData(eid);
        if (!sd || sd->cage.segments.empty()) continue;
        const Mat4d& w = scene.worldTransforms()[i];
        paths << " <path fill=\"none\" stroke=\"#111\" stroke-width=\"0.5\" d=\"";
        for (const auto& seg : sd->cage.segments) {
            if (seg.a >= sd->cage.vertices.size() || seg.b >= sd->cage.vertices.size()) continue;
            const Vec3d pa = w.transformPoint(sd->cage.vertices[seg.a].pos) * sceneToMmScale;
            const Vec3d pb = w.transformPoint(sd->cage.vertices[seg.b].pos) * sceneToMmScale;
            const Vec3d c1 = w.transformPoint(sd->cage.vertices[seg.a].pos + seg.ha) * sceneToMmScale;
            const Vec3d c2 = w.transformPoint(sd->cage.vertices[seg.b].pos + seg.hb) * sceneToMmScale;
            if (!fin3(pa) || !fin3(pb) || !fin3(c1) || !fin3(c2)) return false;
            expand2(pa.x, -pa.z); expand2(pb.x, -pb.z);
            expand2(c1.x, -c1.z); expand2(c2.x, -c2.z);
            paths << "M" << pa.x << "," << (-pa.z) << " C" << c1.x << "," << (-c1.z) << " "
                  << c2.x << "," << (-c2.z) << " " << pb.x << "," << (-pb.z) << " ";
            exported = true;
        }
        paths << "\"/>\n";
    }

    // Project every visible mesh triangle into the XZ plane.
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        const size_t tc = cm.indices.size() / 3;
        paths << " <path fill=\"none\" stroke=\"#444\" stroke-width=\"0.35\" d=\"";
        for (size_t t = 0; t < tc; ++t) {
            if (cm.indices[3*t] >= cm.positions.size() || cm.indices[3*t+1] >= cm.positions.size() ||
                cm.indices[3*t+2] >= cm.positions.size()) return false;
            const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
            const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
            const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
            const Vec3d wa = occ.world.transformPoint({a.x, a.y, a.z}) * sceneToMmScale;
            const Vec3d wb = occ.world.transformPoint({b.x, b.y, b.z}) * sceneToMmScale;
            const Vec3d wc = occ.world.transformPoint({c.x, c.y, c.z}) * sceneToMmScale;
            if (!fin3(wa) || !fin3(wb) || !fin3(wc)) return false;
            expand2(wa.x, -wa.z); expand2(wb.x, -wb.z); expand2(wc.x, -wc.z);
            paths << "M" << wa.x << "," << (-wa.z) << " L" << wb.x << "," << (-wb.z)
                  << " L" << wc.x << "," << (-wc.z) << " Z ";
            exported = true;
        }
        paths << "\"/>\n";
    }

    if (!exported || !paths) return false;
    if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) || !std::isfinite(maxY)) return false;
    const f64 pad = std::max(5.0, std::max(maxX - minX, maxY - minY) * 0.05);
    const f64 vx = 0.0, vy = 0.0;
    const f64 vw = std::max(1.0, maxX + pad);
    const f64 vh = std::max(1.0, maxY + pad);
    if (!std::isfinite(pad) || !std::isfinite(vw) || !std::isfinite(vh)) return false;
    std::ostringstream svg;
    svg << std::setprecision(std::numeric_limits<f64>::max_digits10);
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<svg xmlns=\"http://www.w3.org/2000/svg\" overflow=\"visible\" width=\"" << vw << "mm\" height=\"" << vh
        << "mm\" viewBox=\"" << vx << " " << vy << " " << vw << " " << vh << "\">\n";
    if (!svg) return false;
    const auto header = svg.view(), body = paths.view();
    constexpr std::string_view footer = "</svg>\n";
    if (header.size() > outBytes.max_size() - footer.size() ||
        body.size() > outBytes.max_size() - header.size() - footer.size()) return false;
    outBytes.reserve(header.size() + body.size() + footer.size());
    for (const auto part : {header, body, footer}) outBytes.insert(outBytes.end(), part.begin(), part.end());
    return true;
}

// =============================================================================
// 5. DXF (Unified C++23 Web-Contract Decoder -> SceneStore)
// =============================================================================

static bool importDxfBytesImpl(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};
    if (!std::isfinite(mmToSceneScale) || mmToSceneScale <= 0.0) {
        if (outError) *outError = "Invalid DXF unit scale";
        return false;
    }

    ParsedDxfScene parsed{};
    if (!parseDxfWeb(bytes, parsed, outError)) return false;

    struct PreparedItem {
        std::string    name;
        bool           visible = true;
        bool           isMesh  = false;
        SplineCageData cage{};
        CanonicalMesh  mesh{};
    };
    std::vector<PreparedItem> prepared;
    prepared.reserve(parsed.items.size());

    for (const auto& item : parsed.items) {
        PreparedItem pi{};
        pi.name    = item.name;
        pi.visible = item.visible;
        pi.isMesh  = item.isMesh;
        if (item.isMesh) {
            pi.mesh.positions.resize(item.vertices.size() / 3u);
            for (size_t v = 0; v < pi.mesh.positions.size(); ++v) {
                const Vec3d p{static_cast<f64>(item.vertices[v * 3u + 0u]) * mmToSceneScale,
                              static_cast<f64>(item.vertices[v * 3u + 1u]) * mmToSceneScale,
                              static_cast<f64>(item.vertices[v * 3u + 2u]) * mmToSceneScale};
                if (!finitePosition(p)) {
                    if (outError) *outError = "DXF mesh vertex outside finite Float32 range";
                    return false;
                }
                pi.mesh.positions[v] = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)};
            }
            pi.mesh.indices = item.indices;
            pi.mesh.name    = item.name;
            pi.mesh.computeCreaseNormals();
            pi.mesh.recomputeBounds();
        } else {
            pi.cage.version     = 2;
            pi.cage.approxAngle = 5.0;
            pi.cage.nextId      = 1;
            for (const auto& path : item.paths) {
                if (path.curves.empty()) continue;
                SplineSequence seq{};
                seq.id     = spline_authoring::nextBase36Id(pi.cage.nextId, 'q');
                seq.closed = path.closed;
                seq.first  = kInvalidU32;
                u32 firstV = kInvalidU32, lastV = kInvalidU32;
                for (size_t ci = 0; ci < path.curves.size(); ++ci) {
                    const auto& c = path.curves[ci];
                    const Vec3d p0 = c[0] * mmToSceneScale;
                    const Vec3d p3 = c[3] * mmToSceneScale;
                    const Vec3d ha = (c[1] - c[0]) * mmToSceneScale;
                    const Vec3d hb = (c[2] - c[3]) * mmToSceneScale;
                    if (!finitePosition(p0) || !finitePosition(p3) || !finitePosition(ha) || !finitePosition(hb)) {
                        if (outError) *outError = "DXF curve outside finite Float32 range";
                        return false;
                    }
                    if (lastV == kInvalidU32) {
                        firstV = lastV = static_cast<u32>(pi.cage.vertices.size());
                        pi.cage.vertices.push_back({spline_authoring::nextBase36Id(pi.cage.nextId, 'v'), p0});
                    }
                    u32 endV = kInvalidU32;
                    if (path.closed && ci + 1 == path.curves.size()) {
                        endV = firstV;
                    } else {
                        endV = static_cast<u32>(pi.cage.vertices.size());
                        pi.cage.vertices.push_back({spline_authoring::nextBase36Id(pi.cage.nextId, 'v'), p3});
                    }
                    if (lastV != endV) {
                        SplineSegment seg{};
                        seg.id       = spline_authoring::nextBase36Id(pi.cage.nextId, 's');
                        seg.a        = lastV;
                        seg.b        = endV;
                        seg.ha       = ha;
                        seg.hb       = hb;
                        seg.sequence = seq.id;
                        const u32 segIdx = static_cast<u32>(pi.cage.segments.size());
                        pi.cage.segments.push_back(std::move(seg));
                        seq.segments.push_back(segIdx);
                        if (seq.first == kInvalidU32) seq.first = lastV;
                    }
                    lastV = endV;
                }
                if (!seq.segments.empty()) pi.cage.sequences.push_back(std::move(seq));
            }
        }
        prepared.push_back(std::move(pi));
    }
    if (prepared.empty()) {
        if (outError) *outError = "DXF contained no supported geometry";
        return false;
    }

    if (!merge) { scene.clear(); meshes.clear(); }

    HistoryEntry mergeHist{};
    mergeHist.label = "Import DXF";
    EntityCreateDesc gd{};
    gd.guid = nextImportGuid();
    gd.name = name.empty() ? "DXF" : name;
    gd.kind = EntityKind::Group;
    const EntityId parentGroup = scene.createEntity(gd);
    if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(parentGroup)});
    outResult.rootEntities.push_back(parentGroup);
    ++outResult.importedEntities;

    Aabb3f totalBounds{};
    for (auto& pi : prepared) {
        EntityCreateDesc desc{};
        desc.guid    = nextImportGuid();
        desc.name    = pi.name.empty() ? "0" : pi.name;
        desc.parent  = parentGroup;
        desc.flags   = pi.visible ? (kEntityVisible | kEntityEnabled) : kEntityEnabled;
        if (pi.isMesh) {
            const u32 meshIdx = static_cast<u32>(meshBase + meshes.size());
            const BoundingSphere4f sp = pi.mesh.sphere;
            totalBounds.expand(pi.mesh.bounds.min);
            totalBounds.expand(pi.mesh.bounds.max);
            pi.mesh.name = desc.name;
            meshes.push_back(std::move(pi.mesh));
            desc.kind        = EntityKind::Mesh;
            desc.meshIndex   = meshIdx;
            desc.localSphere = sp;
            ++outResult.importedMeshes;
        } else {
            const Aabb3f cb = spline_edit::computeCageAabb(pi.cage);
            totalBounds.expand(cb.min);
            totalBounds.expand(cb.max);
            desc.kind            = EntityKind::Spline;
            desc.splineData.cage = std::move(pi.cage);
            desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
        }
        const EntityId eid = scene.createEntity(desc);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        if (!parentGroup.isValid()) outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
    }
    if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    scene.evaluateHierarchy(jobs);
    outResult.worldBounds = totalBounds;
    return true;
}

// =============================================================================
// 6. glTF 2.0 (.gltf JSON + External or Base64 Data-URI .bin -> GLB bridge!)
// =============================================================================

// =============================================================================
// Unified File Dispatch Wrappers
// =============================================================================

bool importPlyBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return importMeshTransaction(scene, meshes, outResult, merge, outError,
        [&](SceneStore& staged, std::vector<CanonicalMesh>& imported, MeshImportResult& result, size_t meshBase) {
            return importPolygons(parsePly, bytes, name.empty() ? "PLY_Mesh" : name,
                                  staged, imported, jobs, result, merge, mmToSceneScale, outError, meshBase);
        });
}

bool importVtkBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return importMeshTransaction(scene, meshes, outResult, merge, outError,
        [&](SceneStore& staged, std::vector<CanonicalMesh>& imported, MeshImportResult& result, size_t meshBase) {
            return importPolygons(parseVtk, bytes, name.empty() ? "VTK_Mesh" : name,
                                  staged, imported, jobs, result, merge, mmToSceneScale, outError, meshBase);
        });
}

bool import3mfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return importMeshTransaction(scene, meshes, outResult, merge, outError,
        [&](SceneStore& staged, std::vector<CanonicalMesh>& imported, MeshImportResult& result, size_t meshBase) {
            return import3mfBytesImpl(bytes, name, staged, imported, jobs, result, merge,
                                      mmToSceneScale, outError, meshBase);
        });
}

bool importDxfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return importMeshTransaction(scene, meshes, outResult, merge, outError,
        [&](SceneStore& staged, std::vector<CanonicalMesh>& imported, MeshImportResult& result, size_t meshBase) {
            return importDxfBytesImpl(bytes, name, staged, imported, jobs, result, merge,
                                      mmToSceneScale, outError, meshBase);
        });
}

bool importSvgBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    return checkedExtraImport([&] {
        SceneStore staged = scene;
        MeshImportResult result{};
        if (!importSvgBytesImpl(bytes, name, staged, jobs, result, merge, mmToSceneScale, outError)) return false;
        if (!finiteImportedSceneMetrics(staged, merge ? scene.count() : 0, result)) {
            if (outError) *outError = "Imported SVG has nonfinite bounds or radius";
            return false;
        }
        scene = std::move(staged);
        outResult = std::move(result);
        return true;
    }, outResult, outError);
}

bool loadExtraFormatFile(const std::filesystem::path& path, SceneStore& scene,
                         std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                         bool merge, f64 mmToSceneScale, std::string* outError,
                         std::optional<std::span<const u8>> payload, const FileReadObserver& observe) {
    return checkedExtraImport([&] {
        std::string ext = pathToUtf8(path.extension());
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string stem = pathToUtf8(path.stem());
        const auto parser = policy::modelParser(ext);
        if (parser.empty() || parser == "hash") {
            if (outError) *outError = "Unsupported file format: " + ext;
            return false;
        }
        const ImportFiles* files = nullptr;
#ifdef __EMSCRIPTEN__
        (void)observe;
        if (!payload) {
            if (outError) *outError = "Filesystem import unavailable in WASM";
            return false;
        }
#else
        ImportFiles disk{path.parent_path(), observe};
        std::vector<u8> storage;
        if (!payload) {
            files = &disk;
            if (!readFileBytes(path, storage, outError, files, ext == ".glb" ? UINT32_MAX : UINT64_MAX)) return false;
            payload = storage;
        }
#endif
        const auto bytes = *payload;
        if (parser == "obj") return importObjBytes(bytes, stem, files, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
        if (parser == "stl") return importStlBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
        if (parser == "gltf")
            return importGlbBytes(bytes, stem, scene, meshes, jobs, outResult, merge, outError, files);
        if (parser == "step") return importStepBytes(bytes, stem, scene, meshes, jobs, outResult, merge, outError);
        if (parser == "ply") return importPlyBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
        if (parser == "vtk") return importVtkBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
        if (parser == "3mf") return import3mfBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
        if (parser == "svg") {
            const bool ok = importSvgBytes(bytes, stem, scene, jobs, outResult, merge, mmToSceneScale, outError);
            if (ok && !merge) meshes.clear();
            return ok;
        }
        return importDxfBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
    }, outResult, outError);
}

bool exportSceneToVtkBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<Vec3f> pos;
    std::vector<u32> idx;
    if (!collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx)) return false;
    if (pos.empty() || idx.size() < 3) return false;
    const size_t tc = idx.size() / 3;

    std::vector<u8> hdr, verts, polyHdr, faces;
    if (!writeIndexedMeshHeader(true, pos.size(), tc, hdr)) return false;
    const std::span<const f32> xyz(reinterpret_cast<const f32*>(pos.data()), pos.size() * 3u);
    if (!writeIndexedMeshVertices(true, xyz, nullptr, verts)) return false;
    writeIndexedMeshVtkPolygonsHeader(static_cast<u32>(tc), polyHdr);
    writeIndexedMeshFaces(true, idx, 0u, false, faces);
    outBytes.reserve(hdr.size() + verts.size() + polyHdr.size() + faces.size());
    outBytes.insert(outBytes.end(), hdr.begin(), hdr.end());
    outBytes.insert(outBytes.end(), verts.begin(), verts.end());
    outBytes.insert(outBytes.end(), polyHdr.begin(), polyHdr.end());
    outBytes.insert(outBytes.end(), faces.begin(), faces.end());
    return true;
}

bool exportSceneToDxfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    if (!std::isfinite(sceneToMmScale) || sceneToMmScale <= 0.0) return false;
    auto fin3 = [](const Vec3d& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    std::ostringstream ss;
    ss << std::setprecision(std::numeric_limits<f64>::max_digits10);
    auto toDxf=[](Vec3d p){return Vec3d{p.x,-p.z,p.y};};
    ss << "0\nSECTION\n2\nHEADER\n9\n$INSUNITS\n70\n4\n0\nENDSEC\n"
       << "0\nSECTION\n2\nENTITIES\n";
    u32 emitted = 0;

    // 1. Export visible, unconsumed splines as cubic SPLINE or LINE entities in physical mm
    for (u32 i = 0; i < scene.count(); ++i) {
        if (!isExportableVisibleSpline(scene, i)) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* sd = scene.splineData(eid);
        if (!sd || sd->cage.segments.empty()) continue;
        const Mat4d& w = scene.worldTransforms()[i];
        for (const auto& seg : sd->cage.segments) {
            if (seg.a >= sd->cage.vertices.size() || seg.b >= sd->cage.vertices.size()) continue;
            const Vec3d pa = toDxf(w.transformPoint(sd->cage.vertices[seg.a].pos) * sceneToMmScale);
            const Vec3d pb = toDxf(w.transformPoint(sd->cage.vertices[seg.b].pos) * sceneToMmScale);
            if (!fin3(pa) || !fin3(pb)) return false;
            const bool curved = (length(seg.ha)>0.0 || length(seg.hb)>0.0);
            if (!curved) {
                ss << "0\nLINE\n8\n0\n"
                   << "10\n" << pa.x << "\n20\n" << pa.y << "\n30\n" << pa.z << "\n"
                   << "11\n" << pb.x << "\n21\n" << pb.y << "\n31\n" << pb.z << "\n";
            } else {
                const Vec3d c1 = toDxf(w.transformPoint(sd->cage.vertices[seg.a].pos + seg.ha) * sceneToMmScale);
                const Vec3d c2 = toDxf(w.transformPoint(sd->cage.vertices[seg.b].pos + seg.hb) * sceneToMmScale);
                if (!fin3(c1) || !fin3(c2)) return false;
                ss << "0\nSPLINE\n8\n0\n70\n8\n71\n3\n72\n8\n73\n4\n74\n0\n"
                   << "40\n0\n40\n0\n40\n0\n40\n0\n40\n1\n40\n1\n40\n1\n40\n1\n"
                   << "10\n" << pa.x << "\n20\n" << pa.y << "\n30\n" << pa.z << "\n"
                   << "10\n" << c1.x << "\n20\n" << c1.y << "\n30\n" << c1.z << "\n"
                   << "10\n" << c2.x << "\n20\n" << c2.y << "\n30\n" << c2.z << "\n"
                   << "10\n" << pb.x << "\n20\n" << pb.y << "\n30\n" << pb.z << "\n";
            }
            ++emitted;
        }
    }

    // 2. Export triangle meshes as 3DFACE entities in physical mm
    std::vector<Vec3d> pos;
    std::vector<u32> idx;
    if (!collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx)) return false;
    for(auto& p:pos)p={p.x,-p.z,p.y};
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const Vec3d& a = pos[idx[t + 0]];
        const Vec3d& b = pos[idx[t + 1]];
        const Vec3d& c = pos[idx[t + 2]];
        ss << "0\n3DFACE\n8\n0\n"
           << "10\n" << a.x << "\n20\n" << a.y << "\n30\n" << a.z << "\n"
           << "11\n" << b.x << "\n21\n" << b.y << "\n31\n" << b.z << "\n"
           << "12\n" << c.x << "\n22\n" << c.y << "\n32\n" << c.z << "\n"
           << "13\n" << c.x << "\n23\n" << c.y << "\n33\n" << c.z << "\n";
        ++emitted;
    }

    if (emitted == 0) return false;
    ss << "0\nENDSEC\n0\nEOF\n";
    const std::string s = ss.str();
    outBytes.assign(s.begin(), s.end());
    return true;
}

bool exportSceneToGltfJsonBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                std::vector<u8>& outBytes, const GltfImageSource& source, std::string* error) {
    outBytes.clear();
    std::vector<u8> glb;
    if (!exportSceneToGlbBytes(scene, meshes, glb, source, error) || glb.size() < 20) return false;
    const u32 jsonLen  = readU32LE(glb.data() + 12);
    const u32 jsonType = readU32LE(glb.data() + 16);
    if (jsonType != 0x4E4F534Au || 20u + jsonLen > glb.size()) return false;
    std::string jsonStr(reinterpret_cast<const char*>(glb.data() + 20), jsonLen);
    while (!jsonStr.empty() && std::isspace(static_cast<unsigned char>(jsonStr.back()))) jsonStr.pop_back();

    const size_t binHdr = 20u + jsonLen;
    if (binHdr + 8 <= glb.size()) {
        const u32 binLen  = readU32LE(glb.data() + binHdr);
        const u32 binType = readU32LE(glb.data() + binHdr + 4);
        if (binType == 0x004E4942u && binHdr + 8 + binLen <= glb.size()) {
            const std::string b64 = hash::encodeBase64(std::span<const u8>(glb.data() + binHdr + 8, binLen));
            const std::string dataUri = "\"uri\":\"data:application/octet-stream;base64," + b64 + "\",";
            const size_t bPos = jsonStr.find("\"buffers\":[{");
            if (bPos != std::string::npos) {
                jsonStr.insert(bPos + 12, dataUri);
            }
        }
    }
    outBytes.assign(jsonStr.begin(), jsonStr.end());
    return !outBytes.empty();
}

bool exportSceneToHtmlPlayerBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title) {
    return exportSceneToHtmlPlayerBytes(scene, meshes, outBytes, title, nullptr, {}, nullptr);
}

bool exportSceneToHtmlPlayerBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title,
                                  const ViewportCamera* perspectiveCamera, std::string* outError) {
    return exportSceneToHtmlPlayerBytes(scene, meshes, outBytes, title, perspectiveCamera, {}, outError);
}

bool exportSceneToHtmlPlayerBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title,
                                  const ViewportCamera* perspectiveCamera,
                                  const std::filesystem::path& sceneBaseDir,
                                  std::string* outError) {
    outBytes.clear();
    if (outError) outError->clear();
    auto fail = [&](const std::string& message) {
        if (outError) *outError = message;
        return false;
    };
#ifdef __EMSCRIPTEN__
    (void)scene; (void)meshes; (void)title; (void)perspectiveCamera; (void)sceneBaseDir;
    return fail("HTML Player export requires the matching application source and local resources");
#else
#if defined(__cpp_exceptions)
    try {
#endif
    // The exported document must run the same application. A geometry-only
    // fallback cannot retain the saved camera, authoring, programs or materials.
    std::filesystem::path templatePath;
    std::filesystem::path selfExePath;
    std::vector<u8> templateBytes;
    std::vector<std::filesystem::path> templateCandidates = {
        std::filesystem::path("index.html"),
        std::filesystem::path("../index.html"),
        std::filesystem::path("../../index.html"),
    };
#if defined(_WIN32)
    {
        selfExePath = platform::executablePath();
        if (!selfExePath.empty()) {
            const std::filesystem::path exeDir = selfExePath.parent_path();
            templateCandidates.push_back(exeDir / "index.html");
            templateCandidates.push_back(exeDir / ".." / "index.html");
            templateCandidates.push_back(exeDir / ".." / ".." / "index.html");
        }
    }
#endif
    for (const auto& candidate : templateCandidates) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(candidate, ec) || ec) continue;
        if (!readFileBytes(candidate, templateBytes, nullptr)) continue;
        templatePath = std::filesystem::canonical(candidate, ec);
        if (!ec) break;
        templatePath.clear();
    }
    auto readEmbeddedFallback = [&](std::string_view relPath, std::vector<u8>& dst) -> bool {
        if (lookupEmbeddedAsset(relPath, dst)) return true;
        if (!selfExePath.empty() && readOverlayEntry(selfExePath, relPath, dst)) return true;
        return false;
    };
    const bool hasDiskRoot = !templatePath.empty();
    if (!hasDiskRoot) {
        if (!readEmbeddedFallback("index.html", templateBytes) || templateBytes.empty()) {
            return fail("Matching Frame index.html is unavailable for HTML Player export");
        }
    }
    const std::filesystem::path rootDir = hasDiskRoot ? templatePath.parent_path() : std::filesystem::path{};
    std::filesystem::path canonicalSceneBase;
    if (!sceneBaseDir.empty()) {
        std::error_code sec;
        canonicalSceneBase = std::filesystem::canonical(sceneBaseDir, sec);
        if (sec) canonicalSceneBase.clear();
    }
    const std::string_view source(reinterpret_cast<const char*>(templateBytes.data()), templateBytes.size());
    const size_t head = source.find("<head");
    const size_t startAt = head == std::string::npos ? std::string::npos : source.find('>', head);
    const size_t headEnd = startAt == std::string::npos ? std::string::npos : source.find("</head>", startAt);
    if (startAt == std::string::npos || headEnd == std::string::npos ||
        source.find("<!doctype html>") == std::string::npos || source.find("</html>") == std::string::npos)
        return fail("Incomplete or already packaged Frame application source");

    // Inspect real markup only; strings inside the pristine scripts and styles
    // are not resource tags. Remove the editor's icon/manifest links in the head.
    std::string_view bootstrap, policy;
    std::vector<std::pair<size_t, size_t>> removeLinks;
    for (size_t cursor = 0; cursor < source.size();) {
        const size_t at = source.find('<', cursor);
        if (at == std::string::npos) break;
        if (source.compare(at, 4, "<!--") == 0) {
            const size_t end = source.find("-->", at + 4);
            if (end == std::string::npos) return fail("Unterminated application HTML comment");
            cursor = end + 3; continue;
        }
        size_t pos = at + 1;
        while (pos < source.size() && (std::isalnum(static_cast<unsigned char>(source[pos])) || source[pos] == '-')) ++pos;
        std::string tag(source.substr(at + 1, pos - at - 1));
        for (char& ch : tag) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        char quote = 0;
        size_t end = pos;
        for (; end < source.size(); ++end) {
            const char ch = source[end];
            if (quote) { if (ch == quote) quote = 0; }
            else if (ch == '\'' || ch == '"') quote = ch;
            else if (ch == '>') break;
        }
        if (end == source.size()) return fail("Unterminated application HTML tag");
        const std::string_view markup(source.data() + at, end - at + 1);
        std::string rel, resource;
        if (tag == "meta" && extractXmlAttr(markup, "name", resource) && resource == "frame-player")
            return fail("Use the original Frame application for HTML Player export");
        const bool removable = tag == "link" && extractXmlAttr(markup, "rel", rel) &&
                               (rel == "icon" || rel == "manifest");
        if (removable && at > startAt && end < headEnd) removeLinks.emplace_back(at, end + 1);
        else if (tag == "script" || tag == "link" || tag == "img" || tag == "source" ||
                 tag == "video" || tag == "audio" || tag == "iframe" || tag == "object" || tag == "embed") {
            if (extractXmlAttr(markup, "src", resource) || extractXmlAttr(markup, "href", resource) ||
                extractXmlAttr(markup, "data", resource)) {
                if (!resource.empty() && !resource.starts_with("data:") && !resource.starts_with("blob:") && resource[0] != '#')
                    return fail("Frame application has an external resource: " + resource);
            }
        }
        cursor = end + 1;
        if (tag == "script" || tag == "style") {
            const size_t close = source.find("</" + tag, cursor);
            if (close == std::string::npos) return fail("Unterminated application script or style");
            // The matching editor template owns the single offline bootstrap.
            // Extract it only from within its script, never from another shell.
            if (tag == "script") {
                const auto script = source.substr(cursor, close - cursor);
                constexpr std::string_view begin = "/*!frame-player-start*/", endMark = "/*!frame-player-end*/";
                constexpr std::string_view csp = "/*!frame-player-csp*/\"";
                const auto first = script.find(begin);
                if (first != script.npos) {
                    const auto last = script.find(endMark, first + begin.size());
                    const auto key = script.find(csp, last);
                    if (!bootstrap.empty() || last == script.npos || key == script.npos)
                        return fail("Invalid HTML Player bootstrap");
                    bootstrap = script.substr(first + begin.size(), last - first - begin.size());
                    const auto value = key + csp.size(), finish = script.find('"', value);
                    if (finish == script.npos) return fail("Invalid HTML Player policy");
                    policy = script.substr(value, finish - value);
                }
            }
            cursor = source.find('>', close);
            if (cursor == std::string::npos) return fail("Unterminated application script or style");
            ++cursor;
        }
    }
    if (!bootstrap.starts_with("function ") || !bootstrap.ends_with('}') ||
        !policy.starts_with("default-src 'none';") || !policy.contains("connect-src blob: data:;") ||
        policy.find_first_of("<>&\\\r\n") != policy.npos)
        return fail("Missing or invalid HTML Player bootstrap and isolation policy");
    std::string cleanHead;
    size_t cursor = startAt + 1;
    for (const auto& [begin, end] : removeLinks) {
        cleanHead.append(source, cursor, begin - cursor); cursor = end;
    }
    cleanHead.append(source, cursor, headEnd - cursor);

    struct EmbeddedBlob { std::string path, mime; std::vector<u8> data; };
    std::vector<EmbeddedBlob> blobs(1);
    blobs[0].mime = "application/x-frame-hash";
    if (!hash::exportSceneToHash(scene, meshes, blobs[0].data, 1000.0, true, perspectiveCamera))
        return fail("Cannot encode the HTML Player scene");
    std::unordered_map<std::string, size_t> embedded;
    auto mimeFor = [](std::string path) -> std::string {
        for (char& c : path) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (path.ends_with(".json")) return "application/json";
        if (path.ends_with(".js") || path.ends_with(".mjs")) return "text/javascript";
        if (path.ends_with(".wasm")) return "application/wasm";
        if (path.ends_with(".hash")) return "application/x-frame-hash";
        if (path.ends_with(".svg")) return "image/svg+xml";
        if (path.ends_with(".png")) return "image/png";
        if (path.ends_with(".jpg") || path.ends_with(".jpeg")) return "image/jpeg";
        if (path.ends_with(".webp")) return "image/webp";
        return "application/octet-stream";
    };
    auto readResourceBytes = [&](const std::filesystem::path& relative, std::vector<u8>& outData) -> bool {
        outData.clear();
        std::error_code ec;
        if (hasDiskRoot) {
            const auto resolved = std::filesystem::canonical(rootDir / relative, ec);
            if (!ec) {
                const auto within = resolved.lexically_relative(rootDir);
                if (!within.empty() && !within.is_absolute() && *within.begin() != "..") {
                    if (readFileBytes(resolved, outData, nullptr)) return true;
                }
            }
        }
        if (!canonicalSceneBase.empty()) {
            ec.clear();
            const auto resolved = std::filesystem::canonical(canonicalSceneBase / relative, ec);
            if (!ec) {
                const auto within = resolved.lexically_relative(canonicalSceneBase);
                if (!within.empty() && !within.is_absolute() && *within.begin() != "..") {
                    if (readFileBytes(resolved, outData, nullptr)) return true;
                }
            }
        }
        std::string normKey = pathToUtf8(relative);
        for (char& ch : normKey) if (ch == '\\') ch = '/';
        if (readEmbeddedFallback(normKey, outData)) return true;
        return false;
    };
    auto embed = [&](const std::string& resource) -> bool {
        if (resource.empty() || resource.find_first_of("\\:#") != std::string::npos || resource[0] == '/' ||
            std::any_of(resource.begin(), resource.end(), [](unsigned char ch) { return ch < 32; }))
            return fail("Invalid application-relative Player resource: " + resource);
        const size_t query = resource.find('?');
        std::string decoded;
        if (!decodeUriComponent(std::string_view(resource).substr(0, query), decoded))
            return fail("Invalid escape in Player resource path");
        if (std::any_of(decoded.begin(), decoded.end(), [](unsigned char ch) {
                return ch < 32 || ch == '\\' || ch == ':' || ch == '#';
            })) return fail("Invalid Player resource path");
        const auto relative = pathFromUtf8(decoded).lexically_normal();
        if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") return fail("Player resource escapes application root");
        std::string genericRel = pathToUtf8(relative);
        for (char& ch : genericRel) if (ch == '\\') ch = '/';
        std::string key;
        constexpr char hexDigits[] = "0123456789ABCDEF";
        for (unsigned char ch : genericRel) {
            if (std::isalnum(ch) || ch == '/' || ch == '-' || ch == '_' || ch == '.' || ch == '~') key.push_back(static_cast<char>(ch));
            else { key.push_back('%'); key.push_back(hexDigits[ch >> 4]); key.push_back(hexDigits[ch & 15]); }
        }
        if (query != std::string::npos) key += resource.substr(query);
        if (!embedded.emplace(key, blobs.size()).second) return true;
        std::vector<u8> bytes;
        if (!readResourceBytes(relative, bytes)) return fail("Cannot embed Player resource: " + resource);
        blobs.push_back({key, mimeFor(genericRel), std::move(bytes)});
        return true;
    };
    auto addText = [&](const std::string& path, const std::string& text) {
        embedded.emplace(path, blobs.size());
        blobs.push_back({path, "application/json", std::vector<u8>(text.begin(), text.end())});
    };
    bool cjk = spline_font::usesSupplement(scene.documentation().text());
    for (u32 i=0; !cjk && i<scene.count(); ++i) {
        const auto* param=scene.paramSplineDesc(scene.entityIds()[i]);
        cjk=spline_font::usesSupplement(scene.names()[i]) ||
            (param && param->shape==SplineShapeType::Text && spline_font::usesSupplement(param->text));
    }
    if (!cjk) {
        for (const auto& material : scene.materials()) {
            if (spline_font::usesSupplement(material.name)) { cjk = true; break; }
        }
    }
    if (cjk) {
        const auto bytes=spline_font::supplementData();
        if (bytes.empty()) return fail("Missing the CJK font pack required by this Player");
        embedded.emplace("font", blobs.size());
        blobs.push_back({"font","application/octet-stream",{bytes.begin(),bytes.end()}});
    }

    SceneAssetUsage usage{};
    if (!analyzeSceneAssetUsage(scene, usage, outError)) return false;

    for (u32 i = 0; i < scene.count(); ++i) {
        const EntityId id = scene.entityIds()[i];
        if (const auto* instance = scene.instanceParams(id); instance && !instance->externalFile.empty())
            return fail("Make linked file instances editable before native HTML Player export");
        if (const auto* camera = scene.cameraParams(id); camera && !camera->envImagePath.empty()) {
            const auto& path = camera->envImagePath;
            const auto guid = Guid128::fromHex(path);
            if (guid && scene.findTextureAssetByGuid(*guid) != kInvalidU32) continue;
            if (path.starts_with("data:")) continue;
            if (path.starts_with("blob:")) return fail("Camera environment must have persistent image bytes");
            if (!embed(path)) return false;
        }
    }
    for (const auto& asset : scene.textureAssets()) {
        if (asset.path.empty() || asset.path.starts_with("data:")) continue;
        if (!asset.encodedBytes.empty()) continue; // HASH contains the authoritative image bytes.
        if (asset.path.starts_with("blob:")) return fail("Temporary image is missing its embedded bytes");
        if (!embed(asset.path)) return false;
    }
    if (usage.needCar && !embed("models/car.hash")) return false;
    if (usage.needHuman) for (const char* sex : {"male", "female"}) for (const char* pose : {"standing", "sitting", "walking"})
        if (!embed(std::string("models/human-") + sex + "-1-" + pose + ".hash")) return false;
    for (const auto& path : usage.declaredResources) if (!embed(path)) return false;

    // The editor and HTML exporter validate the same external plugin contract.
    auto neededPlugins = std::move(usage.usedPlugins);
    neededPlugins.insert(neededPlugins.end(), usage.declaredPlugins.begin(), usage.declaredPlugins.end());
    std::sort(neededPlugins.begin(), neededPlugins.end());
    neededPlugins.erase(std::unique(neededPlugins.begin(), neededPlugins.end()), neededPlugins.end());

    std::ostringstream pluginIndexOss, pluginIconsOss;
    pluginIndexOss << '[';
    pluginIconsOss << '[';
    bool firstPlug = true;
    for (const std::string& pid : neededPlugins) {
        if (!editor::plugin::isValidPluginId(pid)) return fail("Invalid Player plugin id: " + pid);
        const auto prefix = "plugins/" + pid + "/";
        const std::string manifestRel = prefix + "plugin.json";
        if (!embed(manifestRel)) return false;
        const auto& bytes = blobs[embedded.at(manifestRel)].data;
        hash::FrameValue manifest;
        std::string error;
        if (bytes.empty() || !protocol::JsonParser({reinterpret_cast<const char*>(bytes.data()), bytes.size()}).parse(manifest) ||
            editor::plugin::validateManifest(manifest, pid, {}, {}, error, true) != editor::plugin::PluginStatus::Ok)
            return fail("Invalid Player plugin manifest: " + pid + " " + error);
        const auto icon = manifest.getString("icon");
        if (icon.empty()) return fail("Invalid Player plugin manifest (missing icon): " + pid);
        if (!embed(prefix + manifest.getString("module")) || !embed(prefix + icon)) return false;
        if (const auto* assets = manifest.findKey("assets")) {
            for (const auto& asset : assets->arrayVal) if (!embed(prefix + asset.strVal)) return false;
        }
        if (!firstPlug) { pluginIndexOss << ','; pluginIconsOss << ','; }
        firstPlug = false;
        pluginIndexOss << unicode::jsonEscape(pid + "/plugin.json");
        pluginIconsOss << "{\"id\":" << unicode::jsonEscape(pid)
                       << ",\"name\":" << unicode::jsonEscape(manifest.getString("name"))
                       << ",\"icon\":" << unicode::jsonEscape(pid + "/" + icon) << '}';
    }
    pluginIndexOss << ']';
    pluginIconsOss << ']';
    addText("plugins/index.json", pluginIndexOss.str());
    addText("plugins/icons.json", pluginIconsOss.str());
    std::string sceneName = title.empty() ? "scene" : title;
    for (const char* extension : {".html", ".htm", ".hash"}) if (sceneName.ends_with(extension)) {
        sceneName.resize(sceneName.size() - std::strlen(extension)); break;
    }
    sceneName += ".hash";
    // Script data is ordinary JSON with literal '<' escaped to prevent a
    // document title or resource name from closing the manifest element.
    const auto scriptJson = [](std::string_view value) {
        auto encoded = unicode::jsonEscape(value);
        for (auto pos = encoded.find('<'); pos != encoded.npos; pos = encoded.find('<', pos + 6))
            encoded.replace(pos, 1, "\\u003c");
        return encoded;
    };
    std::ostringstream metadata;
    metadata << "{\"name\":" << scriptJson(sceneName)
             << ",\"sourceURL\":\"https://frame.local/index.html\",\"links\":null,\"files\":[";
    for (size_t i = 0; i < blobs.size(); ++i) {
        if (i) metadata << ',';
        metadata << "{\"path\":" << (i == 0 ? "null" : scriptJson(blobs[i].path))
                 << ",\"type\":\"" << blobs[i].mime << "\",\"size\":" << blobs[i].data.size() << '}';
    }
    metadata << "]}";

    std::ostringstream out;
    out << source.substr(0, startAt + 1)
        << "\n<meta charset=\"utf-8\">\n<meta name=\"frame-player\" content=\"1\">\n"
        << "<meta http-equiv=\"Content-Security-Policy\" content=\"" << policy << "\">\n"
        << "<link rel=\"icon\" href=\"data:,\">\n<script id=\"frame-player-manifest\" type=\"application/json\">"
        << metadata.view() << "</script>\n";
    constexpr size_t blockBytes = 192u * 1024u;
    for (size_t i = 0; i < blobs.size(); ++i) {
        const auto& data = blobs[i].data;
        for (size_t offset = 0; offset < data.size(); offset += blockBytes) {
            const size_t size = std::min(blockBytes, data.size() - offset);
            out << "<script type=\"application/octet-stream\" data-frame-player-bytes=\"" << i << "\">"
                << hash::encodeBase64(std::span<const u8>(data.data() + offset, size)) << "</script>\n";
        }
    }
    out << "<script>(" << bootstrap << ")();</script>\n" << cleanHead << source.substr(headEnd);
    if (!out) return fail("Cannot write HTML Player output");
    const auto result = out.view();
    outBytes.assign(result.begin(), result.end());
    return true;
#if defined(__cpp_exceptions)
    } catch (const std::exception& e) { return fail(std::string("HTML Player export failed: ") + e.what()); }
#endif
#endif
}

bool saveExtraFormatFile(const std::filesystem::path& path, const SceneStore& scene,
                         std::span<const CanonicalMesh> meshes, f64 sceneToMmScale,
                         std::string* outError, const GltfImageSource& source) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)sceneToMmScale; (void)source;
    if (outError) *outError = "Filesystem export unavailable in WASM";
    return false;
#else
    std::string ext = pathToUtf8(path.extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::vector<u8> out;
    if (ext == ".ply") {
        if (!exportSceneToPlyBytes(scene, meshes, out, true, sceneToMmScale)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".vtk") {
        if (!exportSceneToVtkBytes(scene, meshes, out, sceneToMmScale)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".3mf") {
        if (!exportSceneTo3mfBytes(scene, meshes, out, sceneToMmScale)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".svg") {
        if (!exportSceneToSvgBytes(scene, meshes, out, sceneToMmScale)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".dxf") {
        if (!exportSceneToDxfBytes(scene, meshes, out, sceneToMmScale)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".step" || ext == ".stp") {
        return saveStepFile(path, scene, meshes, sceneToMmScale, outError);
    }
    if (ext == ".gltf") {
        if (!exportSceneToGltfJsonBytes(scene, meshes, out, source, outError)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".html" || ext == ".htm") {
        if (!exportSceneToHtmlPlayerBytes(scene, meshes, out, pathToUtf8(path.stem()), nullptr, outError)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (outError) *outError = "Unsupported export format: " + ext;
    return false;
#endif
}

} // namespace frame::io

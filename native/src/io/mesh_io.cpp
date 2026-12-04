#include "io/mesh_io.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace frame::io {

namespace {

bool readFileAllBytes(const std::filesystem::path& path, std::vector<u8>& out, std::string* err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (err) *err = "Failed to open file: " + pathToUtf8(path);
        return false;
    }
    const auto sz = f.tellg();
    if (sz < 0) {
        if (err) *err = "Failed to read file size";
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
    return true;
}

bool writeFileAllBytes(const std::filesystem::path& path, std::span<const u8> bytes, std::string* err) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        if (err) *err = "Failed to create file: " + pathToUtf8(path);
        return false;
    }
    if (!bytes.empty()) {
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!f.good()) {
        if (err) *err = "Failed to write file: " + pathToUtf8(path);
        return false;
    }
    return true;
}

struct ExactVec3Key {
    u32 x, y, z;
    bool operator==(const ExactVec3Key&) const = default;
};
struct ExactVec3KeyHash {
    size_t operator()(const ExactVec3Key& k) const noexcept {
        u64 h = static_cast<u64>(k.x) * 0x9e3779b97f4a7c15ull;
        h ^= static_cast<u64>(k.y) * 0xbf58476d1ce4e5b9ull + (h << 6) + (h >> 2);
        h ^= static_cast<u64>(k.z) * 0x94d049bb133111ebull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

ExactVec3Key makeExactPosKey(Vec3f p) {
    // Normalize -0.0f -> +0.0f so coincident vertices hash identically without tolerance chaining
    if (p.x == 0.0f) p.x = 0.0f;
    if (p.y == 0.0f) p.y = 0.0f;
    if (p.z == 0.0f) p.z = 0.0f;
    ExactVec3Key k{};
    std::memcpy(&k.x, &p.x, 4);
    std::memcpy(&k.y, &p.y, 4);
    std::memcpy(&k.z, &p.z, 4);
    return k;
}

void rgbToFrameHsl(f32 r, f32 g, f32 b, f64& outH, f64& outS, f64& outL) {
    const f64 rf = std::clamp<f64>(r, 0.0, 1.0);
    const f64 gf = std::clamp<f64>(g, 0.0, 1.0);
    const f64 bf = std::clamp<f64>(b, 0.0, 1.0);
    const f64 mx = std::max({rf, gf, bf});
    const f64 mn = std::min({rf, gf, bf});
    const f64 d  = mx - mn;
    outL = (mx + mn) * 0.5;
    if (d < 1e-9) {
        outH = 0.0;
        outS = 0.0;
    } else {
        outS = (outL > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
        if (mx == rf)      outH = (gf - bf) / d + (gf < bf ? 6.0 : 0.0);
        else if (mx == gf) outH = (bf - rf) / d + 2.0;
        else               outH = (rf - gf) / d + 4.0;
        outH *= 60.0;
    }
    outS *= 100.0;
    outL *= 100.0;
}

bool parseMtlFile(const std::filesystem::path& mtlPath,
                  SceneStore& scene,
                  std::unordered_map<std::string, u32>& outMatByName,
                  u32& outAddedMats) {
    std::ifstream f(mtlPath);
    if (!f.is_open()) return false;

    std::string line;
    std::string curName;
    MaterialRecord curMat{};
    bool hasCur = false;

    auto flush = [&]() {
        if (!hasCur || curName.empty()) return;
        curMat.name = curName;
        const u32 idx = scene.addMaterial(curMat);
        outMatByName[curName] = idx;
        ++outAddedMats;
    };

    while (std::getline(f, line)) {
        std::istringstream iss(line);
        std::string tok;
        if (!(iss >> tok) || tok[0] == '#') continue;
        if (tok == "newmtl") {
            flush();
            std::getline(iss >> std::ws, curName);
            while (!curName.empty() && (curName.back() == '\r' || curName.back() == ' ')) curName.pop_back();
            curMat = MaterialRecord{};
            hasCur = !curName.empty();
        } else if (hasCur && tok == "Kd") {
            f32 r = 0.7f, g = 0.7f, b = 0.7f;
            if (iss >> r >> g >> b) rgbToFrameHsl(r, g, b, curMat.h, curMat.s, curMat.l);
        } else if (hasCur && tok == "d") {
            f64 alpha = 1.0;
            if (iss >> alpha) curMat.opac = std::clamp((1.0 - alpha) * 100.0, 0.0, 100.0);
        } else if (hasCur && tok == "Tr") {
            f64 tr = 0.0;
            if (iss >> tr) curMat.opac = std::clamp(tr * 100.0, 0.0, 100.0);
        } else if (hasCur && tok == "Pr") {
            f64 pr = 0.5;
            if (iss >> pr) curMat.rough = std::clamp(pr * 100.0, 0.0, 100.0);
        } else if (hasCur && tok == "Pm") {
            f64 pm = 0.0;
            if (iss >> pm) curMat.metal = std::clamp(pm * 100.0, 0.0, 100.0);
        } else if (hasCur && tok == "Ns") {
            f64 ns = 32.0;
            if (iss >> ns) curMat.rough = std::clamp(std::sqrt(2.0 / (std::max(ns, 1.0) + 2.0)) * 100.0, 4.0, 100.0);
        } else if (hasCur && tok == "Ni") {
            f64 ni = 1.5;
            if (iss >> ni) curMat.ior = std::clamp(ni, 1.0, 4.0);
        }
    }
    flush();
    return true;
}

} // namespace

// =============================================================================
// STL Import / Export
// =============================================================================

bool importStlBytes(std::span<const u8> bytes,
                    const std::string& meshName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    f64 mmToSceneScale,
                    std::string* outError) {
    outResult = MeshImportResult{};
    if (bytes.size() < 15) {
        if (outError) *outError = "STL buffer too small";
        return false;
    }

    // Binary STL check: exact size match (84 + triCount * 50)
    bool isBinary = false;
    u32 binaryTriCount = 0;
    if (bytes.size() >= 84) {
        std::memcpy(&binaryTriCount, bytes.data() + 80, 4);
        const u64 expected = 84ull + static_cast<u64>(binaryTriCount) * 50ull;
        if (expected == bytes.size() && binaryTriCount > 0) {
            isBinary = true;
        }
    }

    CanonicalMesh cm{};
    cm.name = meshName.empty() ? "STL_Mesh" : meshName;
    std::unordered_map<ExactVec3Key, u32, ExactVec3KeyHash> vertWeld;

    auto addWeldedVert = [&](f32 sx, f32 sy, f32 sz) -> u32 {
        // Frame contract: STL Z-up -> Frame Y-up: (x, y, z)_stl -> (x, z, -y)_frame
        const Vec3f p{
            static_cast<f32>(static_cast<f64>(sx) * mmToSceneScale),
            static_cast<f32>(static_cast<f64>(sz) * mmToSceneScale),
            static_cast<f32>(static_cast<f64>(-sy) * mmToSceneScale)
        };
        const ExactVec3Key key = makeExactPosKey(p);
        auto [it, inserted] = vertWeld.emplace(key, static_cast<u32>(cm.positions.size()));
        if (inserted) cm.positions.push_back(p);
        return it->second;
    };

    if (isBinary) {
        cm.positions.reserve(binaryTriCount);
        cm.indices.reserve(static_cast<size_t>(binaryTriCount) * 3u);
        vertWeld.reserve(binaryTriCount);
        const u8* ptr = bytes.data() + 84;
        for (u32 t = 0; t < binaryTriCount; ++t) {
            // Skip 12-byte STL stored normal (Frame contract: stored STL normals are not authoritative!)
            f32 v[9]{};
            std::memcpy(v, ptr + 12, 36);
            ptr += 50;
            bool finite = true;
            for (f32 f : v) if (!std::isfinite(f)) { finite = false; break; }
            if (!finite) continue;
            const u32 i0 = addWeldedVert(v[0], v[1], v[2]);
            const u32 i1 = addWeldedVert(v[3], v[4], v[5]);
            const u32 i2 = addWeldedVert(v[6], v[7], v[8]);
            if (i0 == i1 || i1 == i2 || i2 == i0) continue;
            cm.indices.push_back(i0);
            cm.indices.push_back(i1);
            cm.indices.push_back(i2);
        }
    } else {
        // ASCII STL parser
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::istringstream iss(text);
        std::string tok;
        u32 triVerts[3]{};
        u32 vc = 0;
        while (iss >> tok) {
            if (tok == "vertex") {
                f32 x = 0.0f, y = 0.0f, z = 0.0f;
                if (iss >> x >> y >> z) {
                    if (std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) {
                        triVerts[vc++] = addWeldedVert(x, y, z);
                        if (vc == 3) {
                            if (triVerts[0] != triVerts[1] && triVerts[1] != triVerts[2] && triVerts[2] != triVerts[0]) {
                                cm.indices.push_back(triVerts[0]);
                                cm.indices.push_back(triVerts[1]);
                                cm.indices.push_back(triVerts[2]);
                            }
                            vc = 0;
                        }
                    }
                }
            } else if (tok == "endloop" || tok == "endfacet") {
                vc = 0;
            }
        }
    }

    if (cm.indices.size() < 3) {
        if (outError) *outError = "STL contains no valid triangles";
        return false;
    }

    cm.creaseAngleDeg = 44.0f;
    cm.computeCreaseNormals();
    cm.recomputeBounds();

    if (!merge) {
        scene.clear();
        meshes.clear();
    }

    const u32 meshIdx = static_cast<u32>(meshes.size());
    const BoundingSphere4f sph = cm.sphere;
    const Aabb3f box = cm.bounds;
    meshes.push_back(std::move(cm));

    EntityCreateDesc desc{};
    desc.name        = meshes[meshIdx].name;
    desc.kind        = EntityKind::Mesh;
    desc.meshIndex   = meshIdx;
    desc.localSphere = sph;
    desc.colorRgba8  = packRgba8(186, 198, 214, 255);
    const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import STL") : scene.createEntity(desc);
    scene.evaluateHierarchy(jobs);

    outResult.importedEntities = 1;
    outResult.importedMeshes   = 1;
    outResult.rootEntities.push_back(eid);
    outResult.worldBounds = box;
    return true;
}

bool loadStlFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge,
                 f64 mmToSceneScale,
                 std::string* outError) {
    std::vector<u8> bytes;
    if (!readFileAllBytes(path, bytes, outError)) return false;
    return importStlBytes(bytes, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
}

bool exportSceneToStlBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes,
                           f64 sceneToMmScale) {
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);

    u64 totalTris = 0;
    for (const auto& occ : occs) {
        if (occ.meshIndex < meshes.size()) totalTris += meshes[occ.meshIndex].indices.size() / 3;
    }
    if (totalTris == 0 || totalTris > 0xFFFFFFFFull) return false;

    outBytes.assign(84u + static_cast<size_t>(totalTris) * 50u, 0u);
    const char hdr[] = "Frame Native Binary STL Export (mm, Z-up)";
    std::memcpy(outBytes.data(), hdr, sizeof(hdr) - 1);
    const u32 triCountU32 = static_cast<u32>(totalTris);
    std::memcpy(outBytes.data() + 80, &triCountU32, 4);

    u8* dst = outBytes.data() + 84;
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[occ.meshIndex];
        const size_t tc = m.indices.size() / 3;
        const bool flipWinding = (occ.world.determinant3x3() < 0.0);

        auto toStlZUp = [&](const Vec3f& lp) -> Vec3f {
            const Vec3d wp = occ.world.transformPoint({lp.x, lp.y, lp.z}) * sceneToMmScale;
            // Inverse of STL Z-up -> Frame Y-up: (x, y, z)_frame -> (x, -z, y)_stl
            return {static_cast<f32>(wp.x), static_cast<f32>(-wp.z), static_cast<f32>(wp.y)};
        };

        for (size_t t = 0; t < tc; ++t) {
            Vec3f p0 = toStlZUp(m.positions[m.indices[t * 3 + 0]]);
            Vec3f p1 = toStlZUp(m.positions[m.indices[t * 3 + (flipWinding ? 2 : 1)]]);
            Vec3f p2 = toStlZUp(m.positions[m.indices[t * 3 + (flipWinding ? 1 : 2)]]);
            Vec3f fn = normalize(cross(p1 - p0, p2 - p0));
            const f32 rec[12] = {fn.x, fn.y, fn.z, p0.x, p0.y, p0.z, p1.x, p1.y, p1.z, p2.x, p2.y, p2.z};
            std::memcpy(dst, rec, 48);
            dst[48] = 0;
            dst[49] = 0;
            dst += 50;
        }
    }
    return true;
}

bool saveStlFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 f64 sceneToMmScale,
                 std::string* outError) {
    std::vector<u8> bytes;
    if (!exportSceneToStlBytes(scene, meshes, bytes, sceneToMmScale)) {
        if (outError) *outError = "No visible geometry to export as STL";
        return false;
    }
    return writeFileAllBytes(path, bytes, outError);
}

// =============================================================================
// Wavefront OBJ (+ optional .mtl) Import / Export
// =============================================================================

bool importObjBytes(std::span<const u8> bytes,
                    const std::string& baseName,
                    const std::filesystem::path& searchDir,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    f64 mmToSceneScale,
                    std::string* outError) {
    outResult = MeshImportResult{};
    if (bytes.empty()) {
        if (outError) *outError = "OBJ buffer is empty";
        return false;
    }

    if (!merge) {
        scene.clear();
        meshes.clear();
    }

    std::vector<Vec3f> allPos;
    std::vector<Vec2f> allUv;

    struct ObjPart {
        std::string              name;
        std::vector<u32>         posIdx;
        std::vector<u32>         uvIdx; // kInvalidU32 if absent
        std::vector<std::string> triMatNames;
        bool                     hasAnyUv = false;
    };

    std::vector<ObjPart> parts;
    parts.push_back(ObjPart{baseName.empty() ? "OBJ_Mesh" : baseName, {}, {}, {}, false});
    std::string activeMatName;
    std::unordered_map<std::string, u32> matByName;
    u32 addedMats = 0;

    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::istringstream stream(text);
    std::string line;

    auto resolveIndex = [](i64 raw, size_t count) -> u32 {
        if (raw > 0) {
            const size_t idx = static_cast<size_t>(raw - 1);
            return idx < count ? static_cast<u32>(idx) : kInvalidU32;
        }
        if (raw < 0) {
            const i64 idx = static_cast<i64>(count) + raw;
            return (idx >= 0 && static_cast<size_t>(idx) < count) ? static_cast<u32>(idx) : kInvalidU32;
        }
        return kInvalidU32;
    };

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line[first] == '#') continue;

        std::istringstream iss(line.substr(first));
        std::string tok;
        iss >> tok;

        if (tok == "v") {
            f64 x = 0, y = 0, z = 0;
            if (iss >> x >> y >> z) {
                allPos.push_back({
                    static_cast<f32>(x * mmToSceneScale),
                    static_cast<f32>(y * mmToSceneScale),
                    static_cast<f32>(z * mmToSceneScale)
                });
            }
        } else if (tok == "vt") {
            f32 u = 0, v = 0;
            if (iss >> u >> v) allUv.push_back({u, 1.0f - v}); // Flip V to Frame/DX top-left convention
        } else if (tok == "mtllib" && !searchDir.empty()) {
#ifndef __EMSCRIPTEN__
            std::string mtlRel;
            std::getline(iss >> std::ws, mtlRel);
            if (!mtlRel.empty()) {
                parseMtlFile(searchDir / pathFromUtf8(mtlRel), scene, matByName, addedMats);
            }
#endif
        } else if (tok == "usemtl") {
            std::getline(iss >> std::ws, activeMatName);
        } else if (tok == "o" || tok == "g") {
            std::string grpName;
            std::getline(iss >> std::ws, grpName);
            if (grpName.empty()) grpName = "Group_" + std::to_string(parts.size());
            if (!parts.back().posIdx.empty()) {
                parts.push_back(ObjPart{grpName, {}, {}, {}, false});
            } else {
                parts.back().name = grpName;
            }
        } else if (tok == "f") {
            std::vector<u32> polyP;
            std::vector<u32> polyT;
            std::string corner;
            while (iss >> corner) {
                i64 vi = 0, ti = 0;
                const size_t s1 = corner.find('/');
                if (s1 == std::string::npos) {
                    vi = std::strtoll(corner.c_str(), nullptr, 10);
                } else {
                    vi = std::strtoll(corner.substr(0, s1).c_str(), nullptr, 10);
                    const size_t s2 = corner.find('/', s1 + 1);
                    const std::string tSub = (s2 == std::string::npos) ? corner.substr(s1 + 1) : corner.substr(s1 + 1, s2 - s1 - 1);
                    if (!tSub.empty()) ti = std::strtoll(tSub.c_str(), nullptr, 10);
                }
                const u32 rp = resolveIndex(vi, allPos.size());
                if (rp == kInvalidU32) continue;
                const u32 rt = (ti != 0) ? resolveIndex(ti, allUv.size()) : kInvalidU32;
                polyP.push_back(rp);
                polyT.push_back(rt);
            }
            if (polyP.size() >= 3) {
                auto& part = parts.back();
                for (size_t k = 1; k + 1 < polyP.size(); ++k) {
                    part.posIdx.push_back(polyP[0]);
                    part.posIdx.push_back(polyP[k]);
                    part.posIdx.push_back(polyP[k + 1]);
                    part.uvIdx.push_back(polyT[0]);
                    part.uvIdx.push_back(polyT[k]);
                    part.uvIdx.push_back(polyT[k + 1]);
                    if (polyT[0] != kInvalidU32 || polyT[k] != kInvalidU32 || polyT[k + 1] != kInvalidU32) {
                        part.hasAnyUv = true;
                    }
                    part.triMatNames.push_back(activeMatName);
                }
            }
        }
    }

    HistoryEntry mergeHist{};
    mergeHist.label = "Import OBJ";

    for (const auto& part : parts) {
        if (part.posIdx.size() < 3) continue;

        CanonicalMesh cm{};
        cm.name = part.name;
        std::unordered_map<u32, u32> localVertMap;
        std::vector<Vec2f> cornerUvs;
        if (part.hasAnyUv) cornerUvs.reserve(part.posIdx.size());

        const size_t triCount = part.posIdx.size() / 3;
        cm.indices.reserve(part.posIdx.size());
        for (size_t c = 0; c < part.posIdx.size(); ++c) {
            const u32 gp = part.posIdx[c];
            auto [it, ins] = localVertMap.emplace(gp, static_cast<u32>(cm.positions.size()));
            if (ins) cm.positions.push_back(allPos[gp]);
            cm.indices.push_back(it->second);
            if (part.hasAnyUv) {
                const u32 gt = part.uvIdx[c];
                cornerUvs.push_back((gt != kInvalidU32 && gt < allUv.size()) ? allUv[gt] : Vec2f{0.0f, 0.0f});
            }
        }

        // Map per-triangle material names into K.faces materialPalette
        u32 baseMatId = kInvalidU32;
        std::unordered_map<u32, u16> matToLocalSlot;
        bool hasMultipleMats = false;
        for (size_t t = 0; t < triCount; ++t) {
            const std::string& mn = part.triMatNames[t];
            if (mn.empty()) continue;
            auto mit = matByName.find(mn);
            if (mit == matByName.end()) continue;
            if (baseMatId == kInvalidU32) baseMatId = mit->second;
            else if (baseMatId != mit->second) hasMultipleMats = true;
        }
        if (hasMultipleMats) {
            cm.triMaterialIds.assign(triCount, 0u);
            for (size_t t = 0; t < triCount; ++t) {
                auto mit = matByName.find(part.triMatNames[t]);
                if (mit == matByName.end()) continue;
                const u32 gid = mit->second;
                u16 slot = 0;
                if (auto sit = matToLocalSlot.find(gid); sit != matToLocalSlot.end()) {
                    slot = sit->second;
                } else if (cm.materialPalette.size() < 254) {
                    cm.materialPalette.push_back(gid);
                    slot = static_cast<u16>(cm.materialPalette.size());
                    matToLocalSlot.emplace(gid, slot);
                }
                cm.triMaterialIds[t] = slot;
            }
        }

        cm.creaseAngleDeg = 44.0f;
        cm.computeCreaseNormals(part.hasAnyUv ? std::span<const Vec2f>(cornerUvs) : std::span<const Vec2f>{});
        cm.recomputeBounds();

        const u32 meshIdx = static_cast<u32>(meshes.size());
        const BoundingSphere4f sph = cm.sphere;
        outResult.worldBounds.expand(cm.bounds.min);
        outResult.worldBounds.expand(cm.bounds.max);
        meshes.push_back(std::move(cm));

        EntityCreateDesc desc{};
        desc.name        = meshes[meshIdx].name;
        desc.kind        = EntityKind::Mesh;
        desc.meshIndex   = meshIdx;
        desc.materialId  = baseMatId;
        desc.localSphere = sph;
        desc.colorRgba8  = (baseMatId != kInvalidU32 && baseMatId < scene.materials().size())
                               ? scene.materials()[baseMatId].previewRgba8()
                               : packRgba8(186, 198, 214, 255);
        const EntityId eid = scene.createEntity(desc);
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
        ++outResult.importedMeshes;
    }

    if (outResult.importedMeshes == 0) {
        if (outError) *outError = "OBJ contains no valid geometry";
        return false;
    }

    if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));
    scene.evaluateHierarchy(jobs);
    outResult.importedMaterials = addedMats;
    return true;
}

bool loadObjFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge,
                 f64 mmToSceneScale,
                 std::string* outError) {
    std::vector<u8> bytes;
    if (!readFileAllBytes(path, bytes, outError)) return false;
    return importObjBytes(bytes, pathToUtf8(path.stem()), path.parent_path(), scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
}

bool exportSceneToObjText(const SceneStore& scene,
                          std::span<const CanonicalMesh> meshes,
                          std::string& outObjText,
                          std::string* outMtlText,
                          const std::string& mtlFileName,
                          f64 sceneToMmScale) {
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);
    if (occs.empty()) return false;

    auto sanitizeObjIdent = [](std::string_view raw, const std::string& fallback) -> std::string {
        std::string out;
        out.reserve(raw.size());
        for (char c : raw) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.') out.push_back(c);
            else if (c == ' ' || c == '\t') out.push_back('_');
        }
        return out.empty() ? fallback : out;
    };

    std::vector<std::string> matNames(scene.materials().size());
    std::unordered_map<std::string, u32> matNameCounts;
    for (size_t i = 0; i < scene.materials().size(); ++i) {
        std::string base = sanitizeObjIdent(scene.materials()[i].name, "mat_" + std::to_string(i));
        u32& cnt = matNameCounts[base];
        matNames[i] = (cnt == 0) ? base : (base + "_" + std::to_string(cnt));
        ++cnt;
    }

    std::ostringstream obj;
    obj << "# Frame Native OBJ Export (mm)\n";
    if (!mtlFileName.empty()) obj << "mtllib " << mtlFileName << "\n";

    if (outMtlText) {
        std::ostringstream mtl;
        mtl << "# Frame Native MTL Export\n";
        for (size_t i = 0; i < scene.materials().size(); ++i) {
            const auto& m = scene.materials()[i];
            const Vec3f rgb = MaterialRecord::hslToSrgb(m.h, m.s, m.l);
            mtl << "newmtl " << matNames[i] << "\n";
            mtl << "Kd " << rgb.x << " " << rgb.y << " " << rgb.z << "\n";
            mtl << "d " << (1.0 - std::clamp(m.opac * 0.01, 0.0, 1.0)) << "\n";
            mtl << "Pr " << (m.rough * 0.01) << "\n";
            mtl << "Pm " << (m.metal * 0.01) << "\n";
            mtl << "Ni " << m.ior << "\n\n";
        }
        *outMtlText = mtl.str();
    }

    u64 vOffset = 1;
    u64 vtOffset = 1;
    u64 vnOffset = 1;
    u32 exportedTris = 0;

    for (size_t oi = 0; oi < occs.size(); ++oi) {
        const auto& occ = occs[oi];
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[occ.meshIndex];
        const size_t vc = m.positions.size();
        const size_t tc = m.indices.size() / 3;
        if (vc == 0 || tc == 0) continue;

        const bool flipWinding = (occ.world.determinant3x3() < 0.0);
        const bool hasUv = (m.uvs.size() == vc);
        const bool hasN  = (m.normals.size() == vc);

        std::string objName = "obj_" + std::to_string(oi);
        if (occ.ownerId.isValid() && scene.isAlive(occ.ownerId)) {
            objName = sanitizeObjIdent(scene.names()[scene.toDense(occ.ownerId)], objName);
        }
        obj << "o " << objName << "\n";
        for (size_t v = 0; v < vc; ++v) {
            const Vec3d wp = occ.world.transformPoint({m.positions[v].x, m.positions[v].y, m.positions[v].z}) * sceneToMmScale;
            obj << "v " << wp.x << " " << wp.y << " " << wp.z << "\n";
        }
        if (hasUv) {
            for (size_t v = 0; v < vc; ++v) {
                obj << "vt " << m.uvs[v].x << " " << (1.0f - m.uvs[v].y) << "\n";
            }
        }
        if (hasN) {
            const Mat4d invT = Mat4d::inverseAffine(occ.world);
            for (size_t v = 0; v < vc; ++v) {
                const Vec3f& ln = m.normals[v];
                // Inverse transpose row transform
                Vec3d wn{
                    invT.m[0] * ln.x + invT.m[1] * ln.y + invT.m[2]  * ln.z,
                    invT.m[4] * ln.x + invT.m[5] * ln.y + invT.m[6]  * ln.z,
                    invT.m[8] * ln.x + invT.m[9] * ln.y + invT.m[10] * ln.z
                };
                if (flipWinding) wn = -wn;
                wn = normalize(wn);
                obj << "vn " << wn.x << " " << wn.y << " " << wn.z << "\n";
            }
        }

        u32 lastMat = kInvalidU32;
        const bool hasTriMats = (m.triMaterialIds.size() == tc) && !m.materialPalette.empty();
        for (size_t t = 0; t < tc; ++t) {
            u32 gMat = occ.materialId;
            if (hasTriMats && m.triMaterialIds[t] > 0 && static_cast<size_t>(m.triMaterialIds[t] - 1) < m.materialPalette.size()) {
                gMat = m.materialPalette[m.triMaterialIds[t] - 1];
            }
            if (gMat != lastMat && gMat < scene.materials().size()) {
                obj << "usemtl " << matNames[gMat] << "\n";
                lastMat = gMat;
            }
            const u32 c0 = m.indices[t * 3 + 0];
            const u32 c1 = m.indices[t * 3 + (flipWinding ? 2 : 1)];
            const u32 c2 = m.indices[t * 3 + (flipWinding ? 1 : 2)];
            obj << "f";
            const u32 cs[3] = {c0, c1, c2};
            for (u32 c : cs) {
                obj << " " << (vOffset + c);
                if (hasUv && hasN)      obj << "/" << (vtOffset + c) << "/" << (vnOffset + c);
                else if (hasUv)         obj << "/" << (vtOffset + c);
                else if (hasN)          obj << "//" << (vnOffset + c);
            }
            obj << "\n";
            ++exportedTris;
        }

        vOffset += vc;
        if (hasUv) vtOffset += vc;
        if (hasN)  vnOffset += vc;
    }

    if (exportedTris == 0) return false;
    outObjText = obj.str();
    return true;
}

bool saveObjFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 f64 sceneToMmScale,
                 std::string* outError) {
    std::string objText;
    std::string mtlText;
    const std::filesystem::path mtlPath = path.parent_path() / pathFromUtf8(pathToUtf8(path.stem()) + ".mtl");
    const bool hasMats = !scene.materials().empty();
    if (!exportSceneToObjText(scene, meshes, objText, hasMats ? &mtlText : nullptr,
                              hasMats ? pathToUtf8(mtlPath.filename()) : "", sceneToMmScale)) {
        if (outError) *outError = "No visible geometry to export as OBJ";
        return false;
    }
    if (hasMats && !mtlText.empty()) {
        writeFileAllBytes(mtlPath, {reinterpret_cast<const u8*>(mtlText.data()), mtlText.size()}, nullptr);
    }
    return writeFileAllBytes(path, {reinterpret_cast<const u8*>(objText.data()), objText.size()}, outError);
}

} // namespace frame::io

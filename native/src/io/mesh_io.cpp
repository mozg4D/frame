#include "io/mesh_io.hpp"
#include "io/field_reader.hpp"
#include "geometry/position_index.hpp"
#include "io/polygon_import.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifndef __EMSCRIPTEN__
#include "io/file_bytes.hpp"
#endif
#include <iomanip>
#include <limits>
#include <new>
#include <stdexcept>
#include <sstream>
#include <unordered_map>

namespace frame::io {

namespace { thread_local ScopedImportIdentity* activeImportIdentity = nullptr; }

ScopedImportIdentity::ScopedImportIdentity(u32 format, std::span<const u8> source)
    : previous_(activeImportIdentity), hashA_(14695981039346656037ull ^ format),
      hashB_(0x9e3779b97f4a7c15ull ^ static_cast<u64>(source.size())) {
    for (u8 byte : source) {
        hashA_ = (hashA_ ^ byte) * 1099511628211ull;
        hashB_ = (hashB_ ^ (static_cast<u64>(byte) + 1u)) * 0x100000001b3ull;
        hashB_ = (hashB_ << 7) | (hashB_ >> 57);
    }
    hashB_ ^= static_cast<u64>(format) << 32;
    activeImportIdentity = this;
}
ScopedImportIdentity::~ScopedImportIdentity() { activeImportIdentity = previous_; }
Guid128 nextImportGuid() {
    auto* scope = activeImportIdentity;
    if (!scope) return {};
    // fromSeed's first lane is a bijection of its input: each ordinal has a
    // unique ID within the document, even when object names/geometry repeat.
    return {Guid128::fromSeed(scope->hashA_ + ++scope->ordinal_).lo, scope->hashB_ | 1ull};
}

bool finiteImportMeshMetrics(const CanonicalMesh& mesh) {
    auto finite3 = [](Vec3f value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    for (Vec3f normal : mesh.normals) if (!finite3(normal)) return false;
    if (mesh.positions.empty()) return true;
    const auto& bounds = mesh.bounds;
    const auto& sphere = mesh.sphere;
    return finite3(bounds.min) && finite3(bounds.max) &&
           bounds.min.x <= bounds.max.x && bounds.min.y <= bounds.max.y && bounds.min.z <= bounds.max.z &&
           std::isfinite(sphere.x) && std::isfinite(sphere.y) && std::isfinite(sphere.z) &&
           std::isfinite(sphere.r) && sphere.r >= 0.0f;
}

namespace {

template<class F> bool checkedImport(F&& f, std::string* error) {
#if defined(__cpp_exceptions)
    try {
#endif
        return f();
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        if (error) *error = "Import allocation failed";
    } catch (const std::length_error&) {
        if (error) *error = "Import size exceeds addressable storage";
    }
    return false;
#endif
}

bool scaledPosition(f64 x, f64 y, f64 z, f64 scale, Vec3f& out) {
    const f64 sx = x * scale, sy = y * scale, sz = z * scale;
    const f64 max = std::numeric_limits<f32>::max();
    if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) ||
        std::abs(sx) > max || std::abs(sy) > max || std::abs(sz) > max) return false;
    out = {static_cast<f32>(sx), static_cast<f32>(sy), static_cast<f32>(sz)};
    return true;
}

// Keep companion names relative, deterministic and separate from user paths.
std::string objTextureName(const TextureAssetRecord& asset, size_t index, std::string_view mtlName) {
    std::string ext = pathToUtf8(pathFromUtf8(asset.path).extension());
    const auto& b = asset.encodedBytes;
    if (b.size() >= 8 && b[0] == 137 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') ext = ".png";
    else if (b.size() >= 3 && b[0] == 255 && b[1] == 216 && b[2] == 255) ext = ".jpg";
    else if (b.size() >= 12 && std::memcmp(b.data(), "RIFF", 4) == 0 && std::memcmp(b.data()+8, "WEBP", 4) == 0) ext = ".webp";
    else if (b.size() >= 2 && b[0] == 'B' && b[1] == 'M') ext = ".bmp";
    if (ext.empty() || ext.find_first_not_of(".abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos) ext = ".bin";
    return pathToUtf8(pathFromUtf8(std::string(mtlName)).stem()) + "_texture_" + std::to_string(index) + ext;
}

constexpr const char* objMapKeys[kMapSlotCount] = {"map_Kd", "map_d", "map_Ke", "map_ORM", "map_Pr", "map_Pm", "norm", "map_AO"};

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

#ifndef __EMSCRIPTEN__
void readMtlFile(const ImportFiles& files, std::string_view library, SceneStore& scene,
                 ObjMaterials& catalog, std::vector<u32>& materialIds) {
    std::filesystem::path mtlPath;
    std::string text;
    if (!resolveSafeRelativePath(files.directory, library, mtlPath) ||
        !readFileBytes(mtlPath, text, nullptr, &files)) return;
    const size_t first = catalog.size();
    catalog.read(text, library);
    for (size_t i = first; i < catalog.size(); ++i) {
        const auto& pm = catalog[i];
        MaterialRecord curMat{};
        curMat.name = pm.name;
        curMat.uid = nextImportGuid();
        curMat.h = pm.h;
        curMat.s = pm.s;
        curMat.l = pm.l;
        curMat.rough = pm.rough;
        curMat.metal = pm.metal;
        curMat.emm = pm.emm;
        curMat.opac = pm.opac;
        curMat.ior = pm.ior;
        curMat.alphaMode = pm.alphaMode;
        for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
            const std::string& rel = pm.mapPaths[slot];
            if (rel.empty()) continue;
            TextureAssetRecord asset{};
            asset.uid = nextImportGuid();
            std::filesystem::path safeMapPath;
            if (resolveSafeRelativePath(files.directory, rel, safeMapPath)) {
                std::error_code ec;
                const auto relative = std::filesystem::relative(safeMapPath, files.directory, ec);
                if (!ec) asset.path = pathToUtf8(relative);
                readFileBytes(safeMapPath, asset.encodedBytes, nullptr, &files);
            }
            const u32 ai = scene.addTextureAsset(std::move(asset));
            curMat.mapAssets[slot] = ai;
            curMat.mapGuids[slot] = scene.textureAssets()[ai].uid;
        }
        materialIds.push_back(scene.addMaterial(curMat));
    }
}
#endif

} // namespace

void ObjMaterials::read(std::string_view text, std::string_view library) {
    const size_t first = records.size();
    auto clamp01 = [](f64 v) -> f64 {
        return std::isfinite(v) ? std::clamp(v, 0.0, 1.0) : 0.0;
    };
    struct Draft {
        std::string name;
        f64 kd[3] = {0.5, 0.5, 0.5};
        f64 rough = 0.5, metal = 0.0, emm = 0.0, opac = 0.0, ior = 1.5;
        std::array<std::string, kMapSlotCount> mapPaths{};
        bool active = false;
    } cur;

    auto flush = [&]() {
        if (!cur.active || cur.name.empty()) return;
        const auto index = static_cast<u32>(records.size());
        auto& m = records.emplace_back();
        m.name = std::move(cur.name);
        // Later definitions override names in their own file. Earlier
        // libraries win when two different files define the same name.
        auto [it, inserted] = named.try_emplace(m.name, index);
        if (!inserted && it->second >= first) it->second = index;
        rgbToFrameHsl(static_cast<f32>(clamp01(cur.kd[0])),
                      static_cast<f32>(clamp01(cur.kd[1])),
                      static_cast<f32>(clamp01(cur.kd[2])),
                      m.h, m.s, m.l);
        m.rough = cur.rough * 100.0;
        m.metal = cur.metal * 100.0;
        m.emm   = cur.emm * 100.0;
        m.opac  = cur.opac * 100.0;
        m.ior   = cur.ior;
        m.alphaMode = (cur.opac > 0.0) ? 3u : 1u;
        m.mapPaths = std::move(cur.mapPaths);
    };

    WavefrontReader reader(text);
    while (reader.next()) {
        const auto kind = reader.key;
        const auto rest = reader.value;
        if (kind == "newmtl") {
            flush();
            cur = Draft{};
            if (!rest.empty()) {
                cur.name = std::string(rest);
                cur.active = true;
            }
            continue;
        }
        if (!cur.active) continue;

        auto readNums = [](std::string_view s, f64* dst, int maxCount) -> int {
            int n = 0;
            while (n < maxCount && parseFieldDecimal(nextField(s), dst[n])) ++n;
            return n;
        };
        f64 vals[3] = {0.0, 0.0, 0.0};
        if (kind == "Kd") {
            if (readNums(rest, vals, 3) >= 3) {
                cur.kd[0] = vals[0]; cur.kd[1] = vals[1]; cur.kd[2] = vals[2];
            }
        } else if (kind == "Ke") {
            if (readNums(rest, vals, 3) >= 3) {
                const f64 mx = std::max({0.0, std::isfinite(vals[0]) ? vals[0] : 0.0,
                                              std::isfinite(vals[1]) ? vals[1] : 0.0,
                                              std::isfinite(vals[2]) ? vals[2] : 0.0});
                cur.emm = clamp01(mx);
            }
        } else if (kind == "d") {
            if (readNums(rest, vals, 1) >= 1) cur.opac = clamp01(1.0 - vals[0]);
        } else if (kind == "Tr") {
            if (readNums(rest, vals, 1) >= 1) cur.opac = clamp01(vals[0]);
        } else if (kind == "Pr") {
            if (readNums(rest, vals, 1) >= 1) cur.rough = clamp01(vals[0]);
        } else if (kind == "Pm") {
            if (readNums(rest, vals, 1) >= 1) cur.metal = clamp01(vals[0]);
        } else if (kind == "Ns") {
            if (readNums(rest, vals, 1) >= 1) {
                const f64 ns = std::max(0.0, std::isfinite(vals[0]) ? vals[0] : 0.0);
                cur.rough = clamp01(std::sqrt(2.0 / (ns + 2.0)));
            }
        } else if (kind == "Ni") {
            if (readNums(rest, vals, 1) >= 1 && std::isfinite(vals[0])) {
                cur.ior = std::clamp(vals[0], 1.0, 4.0);
            }
        } else {
            for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                if (kind != objMapKeys[slot] && !(slot == kMapNormal && (kind == "map_Bump" || kind == "bump"))) continue;
                cur.mapPaths[slot] = wavefrontAssetPath(reader.mapPath(), library);
                break;
            }
        }
    }
    flush();
}

ObjAppearance ObjMaterials::bind(const PolygonInput& input, size_t& cursor, size_t first, size_t past) const {
    ObjAppearance plan;
    if (named.empty()) return plan;
    std::unordered_map<u32, u32> slots;
    size_t covered = 0;
    for (; cursor < input.ranges.size(); ++cursor) {
        const auto& span = input.ranges[cursor];
        if (span.start >= past) break;
        const size_t end = size_t(span.start) + span.count;
        const auto def = named.find(input.text(span.material));
        if (def != named.end() && end > first) {
            auto [it, inserted] = slots.try_emplace(def->second, static_cast<u32>(plan.used.size()));
            if (inserted) plan.used.push_back(def->second);
            const size_t start = std::max(first, size_t(span.start)), count = std::min(end, past) - start;
            plan.ranges.push_back({static_cast<u32>(start - first), static_cast<u32>(count), it->second});
            covered += count;
        }
        if (end > past) break;
    }
    if (plan.used.size() == 1 && covered == past - first) {
        plan.base = 0;
        plan.ranges.clear();
    }
    return plan;
}

// =============================================================================
// STL Import / Export
// =============================================================================

bool decodeStlGeometry(std::span<const u8> bytes, f64 mmToSceneScale,
                       std::vector<Vec3f>& positions, std::vector<u32>& indices, std::string* outError) {
    positions.clear();
    indices.clear();
    auto fail = [&](const char* message) {
        if (outError) *outError = message;
        return false;
    };
    if (!std::isfinite(mmToSceneScale)) return fail("Non-finite STL scale");
    if (bytes.size() < 15) return fail("STL file is too short.");

    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    const auto skipName = [](std::string_view& s) {
        const auto end = s.find_first_of("\r\n\0", 0, 3);
        if (end != s.npos && s[end] == '\0') return false;
        s.remove_prefix(end == s.npos ? s.size() : end);
        return true;
    };
    const auto asciiHeader = [&]() {
        auto src = text;
        if (!equalsIgnoreCase(nextField(src), "solid") || !skipName(src)) return false;
        const auto first = nextField(src);
        return equalsIgnoreCase(first, "facet") || equalsIgnoreCase(first, "endsolid");
    };

    // Size distinguishes binary exports even when their header begins with
    // "solid". Prefer an exact record count in either byte order, then
    // accept trailing padding on little-endian records.
    u32 records = 0;
    bool little = true;
    if (bytes.size() >= 84) {
        const auto size = bytes.size() - 84;
        records = loadField<u32>(bytes.data() + 80);
        if (u64{records} * 50 != size) {
            if (u64{std::byteswap(records)} * 50 == size) {
                records = std::byteswap(records);
                little = false;
            } else if (records > size / 50 || asciiHeader()) records = 0;
        } else if (!records) return fail("STL contains no triangles.");
    }

    geometry::PositionIndex weld(records);
    const auto vertex = [&](f32 x, f32 y, f32 z) {
        Vec3f p{x, z, -y}; // Z-up STL to Y-up Frame, preserving winding.
        if (mmToSceneScale != 1.0 && !scaledPosition(x, z, -y, mmToSceneScale, p)) return kInvalidU32;
        return weld.insert(p, positions, true);
    };
    f32 points[9];
    const auto facet = [&]() {
        for (f32 value : points) {
            if (!std::isfinite(value)) return fail("STL contains a NaN or infinite coordinate.");
        }
        const u32 a = vertex(points[0], points[1], points[2]);
        const u32 b = vertex(points[3], points[4], points[5]);
        const u32 c = vertex(points[6], points[7], points[8]);
        if (a == kInvalidU32 || b == kInvalidU32 || c == kInvalidU32)
            return fail("STL coordinate or index exceeds storage range");
        if (a != b && b != c && a != c) {
            if (indices.size() > indices.max_size() - 3) return fail("STL index storage overflow");
            indices.push_back(a);
            indices.push_back(b);
            indices.push_back(c);
        }
        return true;
    };
    if (records) {
        if (records > positions.max_size() || records > indices.max_size() / 3u)
            return fail("STL exceeds addressable storage");
        positions.reserve(records);
        indices.reserve(static_cast<size_t>(records) * 3u);
        const u8* record = bytes.data() + 84;
        for (u32 i = 0; i < records; ++i, record += 50) {
            // Skip the stored normal. The mesh computes normals from geometry.
            if (little == (std::endian::native == std::endian::little))
                std::memcpy(points, record + 12, sizeof(points));
            else
                for (size_t c = 0; c < 9; ++c) points[c] = loadField<f32>(record + 12 + 4 * c, little);
            if (!facet()) return false;
        }
    } else {
        const auto token = [&](std::string_view expected) {
            return equalsIgnoreCase(nextField(text), expected);
        };
        const auto malformed = [&] { return fail("Malformed or truncated ASCII STL"); };
        while (true) {
            const auto start = nextField(text);
            if (start.empty()) break;
            if (!equalsIgnoreCase(start, "solid") || !skipName(text)) return malformed();
            while (true) {
                const auto keyword = nextField(text);
                if (equalsIgnoreCase(keyword, "endsolid")) {
                    if (!skipName(text)) return malformed();
                    break;
                }
                if (!equalsIgnoreCase(keyword, "facet") || !token("normal")) return malformed();
                f64 value;
                for (size_t i = 0; i < 3; ++i)
                    if (!parseFieldDecimal(nextField(text), value)) return malformed();
                if (!token("outer") || !token("loop")) return malformed();
                for (size_t c = 0; c < 9; ++c) {
                    if ((c % 3 == 0 && !token("vertex")) || !parseFieldDecimal(nextField(text), value) ||
                        std::abs(value) > std::numeric_limits<f32>::max()) return malformed();
                    points[c] = static_cast<f32>(value);
                }
                if (!token("endloop") || !token("endfacet")) return malformed();
                if (!facet()) return false;
            }
        }
    }
    if (indices.empty()) return fail("STL contains no valid triangles.");
    return true;
}

bool importStlBytes(std::span<const u8> bytes,
                    const std::string& meshName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    f64 mmToSceneScale,
                    std::string* outError) {
    return checkedImport([&]() -> bool {
    outResult = MeshImportResult{};
    CanonicalMesh cm{};
    cm.name = meshName.empty() ? "STL_Mesh" : meshName;
    if (!decodeStlGeometry(bytes, mmToSceneScale, cm.positions, cm.indices, outError)) return false;

    cm.creaseAngleDeg = 44.0f;
    cm.computeCreaseNormals();
    cm.recomputeBounds();
    if (!finiteImportMeshMetrics(cm)) {
        if (outError) *outError = "STL normals or bounds exceed finite geometry range";
        return false;
    }

    if (!merge) {
        scene.clear();
        meshes.clear();
    }

    const u32 meshIdx = static_cast<u32>(meshes.size());
    const BoundingSphere4f sph = cm.sphere;
    const Aabb3f box = cm.bounds;
    meshes.push_back(std::move(cm));

    EntityCreateDesc desc{};
    desc.guid        = nextImportGuid();
    desc.name        = meshes[meshIdx].name;
    desc.kind        = EntityKind::Mesh;
    desc.meshIndex   = meshIdx;
    desc.localSphere = sph;
    const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import STL") : scene.createEntity(desc);
    scene.evaluateHierarchy(jobs);

    outResult.importedEntities = 1;
    outResult.importedMeshes   = 1;
    outResult.rootEntities.push_back(eid);
    outResult.worldBounds = box;
    return true;
    }, outError);
}

bool writeStlTriangles(std::span<const Vec3f> positions, std::span<const u32> indices,
                       const Mat4d& world, f64 sceneToMmScale, std::span<u8> records) {
    const size_t triangles = records.size() / 50;
    if (records.size() % 50 || (indices.empty() ? positions.size() : indices.size()) != triangles * 3) return false;
    const bool flip = world.determinant3x3() < 0;
    constexpr f64 limit = std::numeric_limits<f32>::max();
    for (size_t t = 0; t < triangles; ++t) {
        Vec3d p[3];
        for (size_t k = 0; k < 3; ++k) {
            const size_t j = 3*t + k, index = indices.empty() ? j : indices[j];
            if (index >= positions.size()) return false;
            const auto v = positions[index];
            const auto w = world.transformPoint({v.x, v.y, v.z}) * sceneToMmScale;
            if (!(std::abs(w.x) <= limit && std::abs(w.y) <= limit && std::abs(w.z) <= limit)) return false;
            p[flip && k ? 3-k : k] = {w.x, -w.z, w.y};
        }
        // Match the editor before rounding positions for the Z-up Float32 file.
        const Vec3d n = cross(p[1]-p[0], p[2]-p[0]);
        const auto normal = n * (1.0 / std::max(1e-30, length(n)));
        const Vec3f row[]{normal.toFloat(), p[0].toFloat(), p[1].toFloat(), p[2].toFloat()};
        static_assert(sizeof(row) == 48);
        u8* dst = records.data() + 50*t;
        std::memcpy(dst, row, sizeof(row));
        dst[48] = dst[49] = 0;
    }
    return true;
}

bool exportSceneToStlBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes,
                           f64 sceneToMmScale) {
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;

    u64 totalTris = 0;
    for (const auto& occ : occs) {
        if (occ.meshIndex < meshes.size()) totalTris += meshes[occ.meshIndex].indices.size() / 3;
    }
    if (!totalTris || totalTris > std::numeric_limits<u32>::max() ||
        totalTris > (outBytes.max_size() - 84) / 50) return false;

    outBytes.assign(84u + static_cast<size_t>(totalTris) * 50u, 0u);
    const char hdr[] = "Frame Native Binary STL Export (mm, Z-up)";
    std::memcpy(outBytes.data(), hdr, sizeof(hdr) - 1);
    const u32 triCountU32 = static_cast<u32>(totalTris);
    std::memcpy(outBytes.data() + 80, &triCountU32, 4);

    size_t offset = 84;
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[occ.meshIndex];
        if (m.indices.empty()) continue;
        const size_t bytes = m.indices.size() / 3 * 50;
        if (!writeStlTriangles(m.positions, m.indices, occ.world, sceneToMmScale,
                               {outBytes.data() + offset, bytes})) {
            outBytes.clear();
            return false;
        }
        offset += bytes;
    }
    return true;
}

bool saveStlFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 f64 sceneToMmScale,
                 std::string* outError) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)sceneToMmScale;
    if (outError) *outError = "Filesystem STL I/O unavailable in WASM";
    return false;
#else
    std::vector<u8> bytes;
    if (!exportSceneToStlBytes(scene, meshes, bytes, sceneToMmScale)) {
        if (outError) *outError = "No visible geometry to export as STL";
        return false;
    }
    return writeFileBytes(path, bytes, outError);
#endif
}

// =============================================================================
// Wavefront OBJ (+ optional .mtl) Import / Export
// =============================================================================

static bool importObjBytesImpl(std::span<const u8> bytes,
                    const std::string& baseName,
                    const ImportFiles* files,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    f64 mmToSceneScale,
                    std::string* outError,
                    size_t meshBase) {
    outResult = MeshImportResult{};
    if (bytes.empty()) {
        if (outError) *outError = "OBJ buffer is empty";
        return false;
    }

    PolygonInput input;
    if (!parseObj(bytes, mmToSceneScale, input, outError)) return false;
    auto malformed = [&](const char* reason) { if (outError) *outError = reason; return false; };
    ObjMaterials catalog;
    std::vector<u32> materialIds;
    // Parsing/validation above never mutates the loaded document.
    if (!merge) { scene.clear(); meshes.clear(); }
    const size_t texBefore  = merge ? scene.textureAssets().size() : 0u;
    const size_t matsBefore = merge ? scene.materials().size() : 0u;
#ifndef __EMSCRIPTEN__
    if (files) for (const auto ref : input.libraries)
        readMtlFile(*files, input.text(ref), scene, catalog, materialIds);
#else
    (void)files;
#endif

    HistoryEntry mergeHist{};
    mergeHist.label = "Import OBJ";
    if (merge) {
        if (scene.textureAssets().size() > texBefore) {
            std::vector<TextureAssetRecord> addedTexRecords;
            std::vector<Guid128> addedTexUids;
            u64 approx = 128u;
            for (size_t ti = texBefore; ti < scene.textureAssets().size(); ++ti) {
                addedTexRecords.push_back(scene.textureAssets()[ti]);
                addedTexUids.push_back(scene.textureAssets()[ti].uid);
                approx += sizeof(TextureAssetRecord) + scene.textureAssets()[ti].path.size() +
                          scene.textureAssets()[ti].encodedBytes.size();
            }
            HistoryCustomOp texOp{};
            texOp.approxBytes = approx;
            texOp.sceneUndoFn = [addedTexUids = std::move(addedTexUids)](SceneStore& self) {
                for (auto it = addedTexUids.rbegin(); it != addedTexUids.rend(); ++it) {
                    self.removeTextureAssetByGuid(*it);
                }
            };
            texOp.sceneRedoFn = [addedTexRecords = std::move(addedTexRecords)](SceneStore& self) {
                for (const auto& rec : addedTexRecords) {
                    if (self.findTextureAssetByGuid(rec.uid) == kInvalidU32) {
                        self.addTextureAsset(rec);
                    }
                }
            };
            mergeHist.ops.push_back(std::move(texOp));
        }
        for (size_t mi = matsBefore; mi < scene.materials().size(); ++mi) {
            mergeHist.ops.push_back(HistoryMaterialOp{static_cast<u32>(mi), true, MaterialRecord{}, scene.materials()[mi]});
        }
    }

    size_t rangeCursor = 0;
    for (size_t g = 0; g < input.groups.size(); ++g) {
        const auto& part = input.groups[g];
        const size_t end = g + 1 < input.groups.size() ? input.groups[g + 1].first : input.indices.size();
        if (part.first == end) continue;
        const size_t triCount = (end - part.first) / 3u;
        CanonicalMesh cm;
        cm.name = part.name.empty() ? (baseName.empty() ? "OBJ_Mesh" : baseName) : part.name;
        if (input.groups.size() == 1) {
            cm.positions = std::move(input.positions);
            cm.indices = std::move(input.indices);
        } else {
            std::unordered_map<u32, u32> local;
            cm.indices.reserve(end - part.first);
            for (size_t c = part.first; c < end; ++c) {
                const u32 global = input.indices[c];
                auto [it, inserted] = local.emplace(global, static_cast<u32>(cm.positions.size()));
                if (inserted) cm.positions.push_back(input.positions[global]);
                cm.indices.push_back(it->second);
            }
        }

        const auto appearance = catalog.bind(input, rangeCursor, part.first / 3u, end / 3u);
        const auto baseMatId = appearance.base == kInvalidU32 ? kInvalidU32 : materialIds[appearance.used[appearance.base]];
        if (!appearance.ranges.empty()) {
            MaterialSlotMap slots;
            cm.triMaterialIds.resize(triCount);
            for (const auto& range : appearance.ranges) {
                const auto slot = cm.materialSlot(materialIds[appearance.used[range.material]], slots);
                if (!slot) return malformed("Invalid OBJ material");
                cm.triMaterialIds.fill(range.start, range.count, slot);
            }
        }
        const auto uvs = part.hasUv ? std::span<const Vec2f>(input.uv).subspan(part.first, end - part.first)
                                    : std::span<const Vec2f>{};
        cm.creaseAngleDeg = 44.0f;
        cm.computeCreaseNormals(uvs);
        cm.recomputeBounds();
        if (!finiteImportMeshMetrics(cm)) return malformed("OBJ normals or bounds exceed finite geometry range");

        if (meshes.size() >= kInvalidU32 - meshBase) return malformed("Too many imported OBJ meshes");
        const u32 meshIdx = static_cast<u32>(meshBase + meshes.size());
        const BoundingSphere4f sph = cm.sphere;
        outResult.worldBounds.expand(cm.bounds.min);
        outResult.worldBounds.expand(cm.bounds.max);
        meshes.push_back(std::move(cm));

        EntityCreateDesc desc{};
        desc.guid        = nextImportGuid();
        desc.name        = meshes.back().name;
        desc.kind        = EntityKind::Mesh;
        desc.meshIndex   = meshIdx;
        desc.materialId  = baseMatId;
        desc.localSphere = sph;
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
    outResult.importedMaterials = static_cast<u32>(materialIds.size());
    return true;
}

bool importObjBytes(std::span<const u8> bytes,
                    const std::string& baseName,
                    const ImportFiles* files,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    f64 mmToSceneScale,
                    std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
    return checkedImport([&]() -> bool {
        // Stage authoring and new geometry; existing polygon buffers are never
        // copied or changed before every imported part has passed validation.
        SceneStore staged = scene;
        staged.setCanonicalMeshesRef(nullptr);
        staged.setSurfaceClonerMeshes({});
        std::vector<CanonicalMesh> importedMeshes;
        MeshImportResult importedResult{};
        const size_t meshBase = merge ? meshes.size() : 0;
        if (meshBase >= kInvalidU32) {
            if (outError) *outError = "Too many OBJ destination meshes";
            return false;
        }
        if (!importObjBytesImpl(bytes, baseName, files, staged, importedMeshes, jobs,
                                importedResult, merge, mmToSceneScale, outError, meshBase)) return false;
        if (merge) {
            if (importedMeshes.size() > meshes.max_size() - meshes.size()) {
                if (outError) *outError = "OBJ mesh array exceeds addressable storage";
                return false;
            }
            meshes.reserve(meshes.size() + importedMeshes.size());
            for (auto& mesh : importedMeshes) meshes.push_back(std::move(mesh));
        } else meshes = std::move(importedMeshes);
        scene = std::move(staged);
        scene.setCanonicalMeshesRef(&meshes);
        scene.setSurfaceClonerMeshes(meshes);
        outResult = std::move(importedResult);
        return true;
    }, outError);
}

bool exportSceneToObjText(const SceneStore& scene,
                          std::span<const CanonicalMesh> meshes,
                          std::string& outObjText,
                          std::string* outMtlText,
                          const std::string& mtlFileName,
                          f64 sceneToMmScale) {
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
    if (occs.empty()) return false;

    auto sanitizeObjIdent = [](std::string_view raw, const std::string& fallback) {
        // Preserve UTF-8 names, including spaces. Neither comment delimiters
        // nor line continuation characters can be emitted in an identifier.
        const size_t first = raw.find_first_not_of(" \t");
        if (first == raw.npos) return fallback;
        std::string out(raw.substr(first, raw.find_last_not_of(" \t") - first + 1u));
        for (char& c : out) {
            const auto byte = static_cast<unsigned char>(c);
            if (byte < 0x20u || byte == 0x7fu || c == '#' || c == '\\') c = '_';
        }
        return out;
    };

    std::vector<std::string> matNames(scene.materials().size());
    std::unordered_map<std::string, u32> matNameCounts;
    for (size_t i = 0; i < scene.materials().size(); ++i) {
        std::string base = sanitizeObjIdent(scene.materials()[i].name, "mat_" + std::to_string(i));
        auto [it, inserted] = matNameCounts.try_emplace(base, 1u);
        if (inserted) matNames[i] = std::move(base);
        else {
            auto& suffix = it->second;
            do matNames[i] = base + "_" + std::to_string(suffix++);
            while (!matNameCounts.try_emplace(matNames[i], 1u).second);
        }
    }

    auto wavefrontPathToken = [](std::string_view raw) {
        std::string out;
        out.reserve(raw.size());
        for (const unsigned char c : raw) {
            if (c == '#') out += "%23";
            else if (c == '%') out += "%25";
            else if (c == '-' && out.empty()) out += "%2D";
            else if (c == ' ' && out.empty()) out += "%20";
            else out.push_back((c < 0x20u || c == 0x7fu) ? '_' : static_cast<char>(c));
        }
        return out;
    };

    std::ostringstream obj;
    obj << std::setprecision(std::numeric_limits<f64>::max_digits10);
    obj << "# Frame Native OBJ Export (mm)\n";
    if (!mtlFileName.empty()) obj << "mtllib " << wavefrontPathToken(mtlFileName) << "\n";

    if (outMtlText) {
        std::ostringstream mtl;
        mtl << std::setprecision(std::numeric_limits<f64>::max_digits10);
        mtl << "# Frame Native MTL Export\n";
        for (size_t i = 0; i < scene.materials().size(); ++i) {
            const auto& m = scene.materials()[i];
            const Vec3f rgb = MaterialRecord::hslToSrgb(m.h, m.s, m.l);
            mtl << "newmtl " << matNames[i] << "\n";
            mtl << "Kd " << rgb.x << " " << rgb.y << " " << rgb.z << "\n";
            mtl << "d " << (1.0 - std::clamp(m.opac * 0.01, 0.0, 1.0)) << "\n";
            mtl << "Pr " << (m.rough * 0.01) << "\n";
            mtl << "Pm " << (m.metal * 0.01) << "\n";
            mtl << "Ni " << m.ior << "\n";
            for (u32 slot = 0; slot < kMapSlotCount; ++slot) {
                const u32 assetId = m.mapAssets[slot];
                if (assetId < scene.textureAssets().size()) {
                    const auto& asset = scene.textureAssets()[assetId];
                    const std::string path = asset.encodedBytes.empty() || mtlFileName.empty()
                        ? asset.path : objTextureName(asset, assetId, mtlFileName);
                    if (!path.empty()) mtl << objMapKeys[slot] << ' ' << wavefrontPathToken(path) << "\n";
                }
            }
            mtl << "\n";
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
            if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z) ||
                !std::isfinite(static_cast<f32>(wp.x)) || !std::isfinite(static_cast<f32>(wp.y)) ||
                !std::isfinite(static_cast<f32>(wp.z))) {
                outObjText.clear();
                return false;
            }
            obj << "v " << wp.x << " " << wp.y << " " << wp.z << "\n";
        }
        if (hasUv) {
            for (size_t v = 0; v < vc; ++v) {
                if (!std::isfinite(m.uvs[v].x) || !std::isfinite(m.uvs[v].y)) {
                    outObjText.clear();
                    return false;
                }
                obj << "vt " << m.uvs[v].x << " " << (1.0f - m.uvs[v].y) << "\n";
            }
        }
        if (hasN) {
            const Mat4d invT = Mat4d::inverseAffine(occ.world);
            for (size_t v = 0; v < vc; ++v) {
                const Vec3f& ln = m.normals[v];
                if (!std::isfinite(ln.x) || !std::isfinite(ln.y) || !std::isfinite(ln.z)) {
                    outObjText.clear();
                    return false;
                }
                // Inverse transpose row transform
                Vec3d wn{
                    invT.m[0] * ln.x + invT.m[1] * ln.y + invT.m[2]  * ln.z,
                    invT.m[4] * ln.x + invT.m[5] * ln.y + invT.m[6]  * ln.z,
                    invT.m[8] * ln.x + invT.m[9] * ln.y + invT.m[10] * ln.z
                };
                if (flipWinding) wn = -wn;
                wn = normalize(wn);
                if (!std::isfinite(wn.x) || !std::isfinite(wn.y) || !std::isfinite(wn.z)) {
                    outObjText.clear();
                    return false;
                }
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
            if (c0 >= vc || c1 >= vc || c2 >= vc) {
                outObjText.clear();
                return false;
            }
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
#ifdef __EMSCRIPTEN__
    (void)path; (void)scene; (void)meshes; (void)sceneToMmScale;
    if (outError) *outError = "Filesystem OBJ I/O unavailable in WASM";
    return false;
#else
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
        std::vector<bool> written(scene.textureAssets().size(), false);
        for (const auto& mat : scene.materials()) for (u32 ai : mat.mapAssets) {
            if (ai >= scene.textureAssets().size() || written[ai]) continue;
            const auto& asset = scene.textureAssets()[ai];
            written[ai] = true;
            // OBJ/MTL permits unresolved external maps. Only embedded images
            // need generated companions; path-only maps remain external URIs.
            if (asset.encodedBytes.empty()) continue;
            if (!writeFileBytes(path.parent_path() / pathFromUtf8(objTextureName(asset, ai, pathToUtf8(mtlPath.filename()))), asset.encodedBytes, outError)) return false;
        }
        if (!writeFileBytes(mtlPath, {reinterpret_cast<const u8*>(mtlText.data()), mtlText.size()}, outError)) return false;
    }
    return writeFileBytes(path, {reinterpret_cast<const u8*>(objText.data()), objText.size()}, outError);
#endif
}

} // namespace frame::io

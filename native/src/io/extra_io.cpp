#include "io/extra_io.hpp"

#include "geometry/spline_edit.hpp"
#include "io/gltf_io.hpp"
#include "io/gzip_codec.hpp"
#include "io/step_io.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace frame::io {

namespace {

bool readFileBytes(const std::filesystem::path& path, std::vector<u8>& out, std::string* outError) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot open file: " + path.string();
        return false;
    }
    const auto sz = f.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
    return true;
}

bool writeFileBytes(const std::filesystem::path& path, std::span<const u8> data, std::string* outError) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        if (outError) *outError = "Cannot write file: " + path.string();
        return false;
    }
    if (!data.empty()) f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return f.good();
}

u16 readU16LE(const u8* p) { u16 v; std::memcpy(&v, p, 2); return v; }
u32 readU32LE(const u8* p) { u32 v; std::memcpy(&v, p, 4); return v; }
void appendU16LE(std::vector<u8>& out, u16 v) { out.push_back(static_cast<u8>(v & 0xFFu)); out.push_back(static_cast<u8>((v >> 8) & 0xFFu)); }
void appendU32LE(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v & 0xFFu));
    out.push_back(static_cast<u8>((v >> 8) & 0xFFu));
    out.push_back(static_cast<u8>((v >> 16) & 0xFFu));
    out.push_back(static_cast<u8>((v >> 24) & 0xFFu));
}

void finalizeImportedMesh(CanonicalMesh&& cm,
                          const std::string& entityName,
                          SceneStore& scene,
                          std::vector<CanonicalMesh>& meshes,
                          JobSystem& jobs,
                          MeshImportResult& outResult,
                          bool merge) {
    if (!merge) {
        scene.clear();
        meshes.clear();
    }
    cm.name = entityName;
    cm.computeCreaseNormals();
    cm.recomputeBounds();
    const u32 meshIdx = static_cast<u32>(meshes.size());
    const BoundingSphere4f sp = cm.sphere;
    const Aabb3f box = cm.bounds;
    meshes.push_back(std::move(cm));

    EntityCreateDesc desc{};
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

void collectExportableGeometry(const SceneStore& scene,
                               std::span<const CanonicalMesh> meshes,
                               f64 sceneToMmScale,
                               std::vector<Vec3f>& outPos,
                               std::vector<u32>& outIdx) {
    outPos.clear();
    outIdx.clear();
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        const u32 base = static_cast<u32>(outPos.size());
        const bool flip = (occ.world.determinant3x3() < 0.0);
        for (const Vec3f& p : cm.positions) {
            const Vec3d wp = occ.world.transformPoint({p.x, p.y, p.z}) * sceneToMmScale;
            outPos.push_back({static_cast<f32>(wp.x), static_cast<f32>(wp.y), static_cast<f32>(wp.z)});
        }
        for (size_t t = 0; t + 2 < cm.indices.size(); t += 3) {
            outIdx.push_back(base + cm.indices[t + 0]);
            outIdx.push_back(base + cm.indices[t + (flip ? 2 : 1)]);
            outIdx.push_back(base + cm.indices[t + (flip ? 1 : 2)]);
        }
    }
}

// =============================================================================
// Base64 Decoder (for glTF data-URI .bin buffers!)
// =============================================================================

bool decodeBase64(std::string_view b64, std::vector<u8>& out) {
    static constexpr i8 kDec[128] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1
    };
    out.clear();
    out.reserve((b64.size() * 3) / 4);
    u32 val = 0;
    int valb = -8;
    for (char c : b64) {
        if (c == '=') break;
        if (static_cast<unsigned char>(c) >= 128) continue;
        const i8 d = kDec[static_cast<unsigned char>(c)];
        if (d < 0) continue;
        val = (val << 6) | static_cast<u32>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<u8>((val >> valb) & 0xFFu));
            valb -= 8;
        }
    }
    return true;
}

// =============================================================================
// Minimal XML Attribute Extractor (for 3MF & SVG, zero external deps!)
// =============================================================================

bool extractXmlAttr(std::string_view tag, std::string_view attrName, std::string& outVal) {
    size_t pos = 0;
    while (pos < tag.size()) {
        size_t found = tag.find(attrName, pos);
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

f64 extractXmlDouble(std::string_view tag, std::string_view attrName, f64 def = 0.0) {
    std::string s;
    if (!extractXmlAttr(tag, attrName, s)) return def;
    char* end = nullptr;
    const f64 v = std::strtod(s.c_str(), &end);
    return (end != s.c_str() && std::isfinite(v)) ? v : def;
}

} // namespace

// =============================================================================
// 1. PLY (ASCII & Binary Little-Endian Import + Export)
// =============================================================================

bool importPlyBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (sv.size() < 16 || sv.substr(0, 3) != "ply") {
        if (outError) *outError = "Not a PLY file";
        return false;
    }

    const size_t endHdrPos = sv.find("end_header");
    if (endHdrPos == std::string_view::npos) {
        if (outError) *outError = "Missing PLY end_header";
        return false;
    }
    size_t bodyStart = sv.find('\n', endHdrPos);
    if (bodyStart == std::string_view::npos) return false;
    ++bodyStart;

    bool isBinaryLE = false;
    u32 vertCount = 0, faceCount = 0;
    struct Prop { std::string type; std::string name; bool isList = false; std::string countType; std::string itemType; };
    std::vector<Prop> vertProps, faceProps;
    int curElem = -1; // 0=vertex, 1=face

    std::istringstream hdr(std::string(sv.substr(0, endHdrPos)));
    std::string line;
    while (std::getline(hdr, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string tok;
        ls >> tok;
        if (tok == "format") {
            std::string fmt; ls >> fmt;
            if (fmt == "binary_little_endian") isBinaryLE = true;
            else if (fmt != "ascii") {
                if (outError) *outError = "Unsupported PLY format: " + fmt;
                return false;
            }
        } else if (tok == "element") {
            std::string ename; u32 cnt = 0;
            ls >> ename >> cnt;
            if (ename == "vertex") { curElem = 0; vertCount = cnt; }
            else if (ename == "face") { curElem = 1; faceCount = cnt; }
            else curElem = -1;
        } else if (tok == "property" && curElem >= 0) {
            Prop p{};
            ls >> p.type;
            if (p.type == "list") {
                p.isList = true;
                ls >> p.countType >> p.itemType >> p.name;
            } else {
                ls >> p.name;
            }
            if (curElem == 0) vertProps.push_back(std::move(p));
            else if (curElem == 1) faceProps.push_back(std::move(p));
        }
    }

    if (vertCount == 0) {
        if (outError) *outError = "PLY has zero vertices";
        return false;
    }

    auto typeBytes = [](std::string_view t) -> size_t {
        if (t == "char" || t == "uchar" || t == "int8" || t == "uint8") return 1;
        if (t == "short" || t == "ushort" || t == "int16" || t == "uint16") return 2;
        if (t == "int" || t == "uint" || t == "int32" || t == "uint32" || t == "float" || t == "float32") return 4;
        if (t == "double" || t == "float64") return 8;
        return 4;
    };

    CanonicalMesh cm{};
    cm.positions.resize(vertCount);

    if (!isBinaryLE) {
        std::istringstream body(std::string(sv.substr(bodyStart)));
        for (u32 v = 0; v < vertCount; ++v) {
            f64 x = 0, y = 0, z = 0;
            for (const auto& p : vertProps) {
                f64 val = 0.0;
                body >> val;
                if (p.name == "x") x = val;
                else if (p.name == "y") y = val;
                else if (p.name == "z") z = val;
            }
            cm.positions[v] = {static_cast<f32>(x * mmToSceneScale), static_cast<f32>(y * mmToSceneScale), static_cast<f32>(z * mmToSceneScale)};
        }
        for (u32 f = 0; f < faceCount; ++f) {
            u32 n = 0;
            if (!(body >> n)) break;
            std::vector<u32> poly(n);
            for (u32 k = 0; k < n; ++k) body >> poly[k];
            for (u32 k = 1; k + 1 < n; ++k) {
                if (poly[0] < vertCount && poly[k] < vertCount && poly[k + 1] < vertCount) {
                    cm.indices.push_back(poly[0]);
                    cm.indices.push_back(poly[k]);
                    cm.indices.push_back(poly[k + 1]);
                }
            }
        }
    } else {
        size_t at = bodyStart;
        auto readScalarAsF64 = [&](std::string_view t, f64& outV) -> bool {
            const size_t sz = typeBytes(t);
            if (at + sz > bytes.size()) return false;
            const u8* p = bytes.data() + at;
            at += sz;
            if (t == "float" || t == "float32") { f32 v; std::memcpy(&v, p, 4); outV = v; }
            else if (t == "double" || t == "float64") { f64 v; std::memcpy(&v, p, 8); outV = v; }
            else if (t == "uchar" || t == "uint8") outV = *p;
            else if (t == "char" || t == "int8") outV = static_cast<i8>(*p);
            else if (t == "ushort" || t == "uint16") outV = readU16LE(p);
            else if (t == "short" || t == "int16") { i16 v; std::memcpy(&v, p, 2); outV = v; }
            else if (t == "uint" || t == "uint32") outV = readU32LE(p);
            else { i32 v; std::memcpy(&v, p, 4); outV = v; }
            return true;
        };
        for (u32 v = 0; v < vertCount; ++v) {
            f64 x = 0, y = 0, z = 0;
            for (const auto& p : vertProps) {
                f64 val = 0;
                if (!readScalarAsF64(p.type, val)) return false;
                if (p.name == "x") x = val;
                else if (p.name == "y") y = val;
                else if (p.name == "z") z = val;
            }
            cm.positions[v] = {static_cast<f32>(x * mmToSceneScale), static_cast<f32>(y * mmToSceneScale), static_cast<f32>(z * mmToSceneScale)};
        }
        for (u32 f = 0; f < faceCount; ++f) {
            for (const auto& p : faceProps) {
                if (p.isList) {
                    f64 cntD = 0;
                    if (!readScalarAsF64(p.countType, cntD)) break;
                    const u32 n = static_cast<u32>(std::clamp(std::lround(cntD), 0l, 256l));
                    std::vector<u32> poly(n);
                    for (u32 k = 0; k < n; ++k) {
                        f64 vi = 0;
                        if (!readScalarAsF64(p.itemType, vi)) break;
                        poly[k] = static_cast<u32>(std::max<i64>(0, std::llround(vi)));
                    }
                    if (p.name == "vertex_indices" || p.name == "vertex_index" || faceProps.size() == 1) {
                        for (u32 k = 1; k + 1 < n; ++k) {
                            if (poly[0] < vertCount && poly[k] < vertCount && poly[k + 1] < vertCount) {
                                cm.indices.push_back(poly[0]);
                                cm.indices.push_back(poly[k]);
                                cm.indices.push_back(poly[k + 1]);
                            }
                        }
                    }
                } else {
                    f64 dummy = 0;
                    readScalarAsF64(p.type, dummy);
                }
            }
        }
    }

    if (cm.indices.size() < 3) {
        if (outError) *outError = "PLY produced zero triangles";
        return false;
    }
    finalizeImportedMesh(std::move(cm), name.empty() ? "PLY_Mesh" : name, scene, meshes, jobs, outResult, merge);
    return true;
}

bool exportSceneToPlyBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, bool binary, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<Vec3f> pos;
    std::vector<u32> idx;
    collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx);
    if (pos.empty() || idx.size() < 3) return false;
    const size_t tc = idx.size() / 3;

    std::ostringstream hdr;
    hdr << "ply\n"
        << (binary ? "format binary_little_endian 1.0\n" : "format ascii 1.0\n")
        << "comment Exported by Frame Native\n"
        << "element vertex " << pos.size() << "\n"
        << "property float x\nproperty float y\nproperty float z\n"
        << "element face " << tc << "\n"
        << "property list uchar int vertex_indices\n"
        << "end_header\n";
    const std::string hs = hdr.str();
    outBytes.insert(outBytes.end(), hs.begin(), hs.end());

    if (binary) {
        const size_t vBytes = pos.size() * 12;
        const size_t vOff = outBytes.size();
        outBytes.resize(vOff + vBytes);
        std::memcpy(outBytes.data() + vOff, pos.data(), vBytes);
        for (size_t t = 0; t < tc; ++t) {
            outBytes.push_back(3u);
            appendU32LE(outBytes, idx[t * 3 + 0]);
            appendU32LE(outBytes, idx[t * 3 + 1]);
            appendU32LE(outBytes, idx[t * 3 + 2]);
        }
    } else {
        std::ostringstream body;
        for (const auto& p : pos) body << p.x << ' ' << p.y << ' ' << p.z << '\n';
        for (size_t t = 0; t < tc; ++t) body << "3 " << idx[t * 3 + 0] << ' ' << idx[t * 3 + 1] << ' ' << idx[t * 3 + 2] << '\n';
        const std::string bs = body.str();
        outBytes.insert(outBytes.end(), bs.begin(), bs.end());
    }
    return true;
}

// =============================================================================
// 2. VTK (Legacy ASCII POLYDATA Import)
// =============================================================================

bool importVtkBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::istringstream ss(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    CanonicalMesh cm{};
    std::string tok;
    while (ss >> tok) {
        if (tok == "POINTS") {
            u32 n = 0; std::string dtype;
            ss >> n >> dtype;
            cm.positions.resize(n);
            for (u32 i = 0; i < n; ++i) {
                f64 x = 0, y = 0, z = 0;
                ss >> x >> y >> z;
                cm.positions[i] = {static_cast<f32>(x * mmToSceneScale), static_cast<f32>(y * mmToSceneScale), static_cast<f32>(z * mmToSceneScale)};
            }
        } else if (tok == "POLYGONS" || tok == "TRIANGLE_STRIPS") {
            const bool isStrip = (tok == "TRIANGLE_STRIPS");
            u32 count = 0, totalInts = 0;
            ss >> count >> totalInts;
            const u32 vc = static_cast<u32>(cm.positions.size());
            for (u32 p = 0; p < count; ++p) {
                u32 k = 0;
                if (!(ss >> k)) break;
                std::vector<u32> ids(k);
                for (u32 j = 0; j < k; ++j) ss >> ids[j];
                if (!isStrip) {
                    for (u32 j = 1; j + 1 < k; ++j) {
                        if (ids[0] < vc && ids[j] < vc && ids[j + 1] < vc) {
                            cm.indices.push_back(ids[0]); cm.indices.push_back(ids[j]); cm.indices.push_back(ids[j + 1]);
                        }
                    }
                } else {
                    for (u32 j = 0; j + 2 < k; ++j) {
                        const u32 a = ids[j], b = ids[(j & 1) ? j + 2 : j + 1], c = ids[(j & 1) ? j + 1 : j + 2];
                        if (a < vc && b < vc && c < vc) {
                            cm.indices.push_back(a); cm.indices.push_back(b); cm.indices.push_back(c);
                        }
                    }
                }
            }
        }
    }
    if (cm.positions.empty() || cm.indices.size() < 3) {
        if (outError) *outError = "VTK contains no valid POLYDATA geometry";
        return false;
    }
    finalizeImportedMesh(std::move(cm), name.empty() ? "VTK_Mesh" : name, scene, meshes, jobs, outResult, merge);
    return true;
}

// =============================================================================
// 3. 3MF (Native ZIP + XML 3D/3dmodel.model Import & Export)
// =============================================================================

bool import3mfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    // Locate 3D/3dmodel.model (or any .model entry) inside ZIP local headers (0x04034B50)
    std::string modelXml;
    size_t at = 0;
    while (at + 30 <= bytes.size()) {
        if (readU32LE(bytes.data() + at) != 0x04034B50u) { ++at; continue; }
        const u16 method  = readU16LE(bytes.data() + at + 8);
        const u32 compSz  = readU32LE(bytes.data() + at + 18);
        const u16 nameLen = readU16LE(bytes.data() + at + 26);
        const u16 extLen  = readU16LE(bytes.data() + at + 28);
        const size_t nameStart = at + 30;
        const size_t dataStart = nameStart + nameLen + extLen;
        if (dataStart > bytes.size()) break;
        std::string entryName(reinterpret_cast<const char*>(bytes.data() + nameStart), nameLen);
        for (char& c : entryName) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

        const size_t avail = std::min<size_t>(compSz, bytes.size() - dataStart);
        if (entryName.ends_with(".model")) {
            if (method == 0u) {
                modelXml.assign(reinterpret_cast<const char*>(bytes.data() + dataStart), avail);
                break;
            } else if (method == 8u) {
                std::vector<u8> dec;
                if (rawDeflateDecompress(bytes.subspan(dataStart, avail), dec)) {
                    modelXml.assign(reinterpret_cast<const char*>(dec.data()), dec.size());
                    break;
                }
            }
        }
        at = dataStart + (compSz > 0 ? avail : 1);
    }

    if (modelXml.empty()) {
        if (outError) *outError = "3MF archive missing valid 3D model XML";
        return false;
    }

    // Determine physical unit multiplier -> mm -> scene units (3MF uses Z-up; map Z-up -> Y-up!)
    f64 unitToMm = 1.0;
    if (size_t mp = modelXml.find("<model"); mp != std::string::npos) {
        size_t me = modelXml.find('>', mp);
        std::string uStr;
        if (me != std::string::npos && extractXmlAttr(std::string_view(modelXml).substr(mp, me - mp), "unit", uStr)) {
            if (uStr == "meter") unitToMm = 1000.0;
            else if (uStr == "centimeter") unitToMm = 10.0;
            else if (uStr == "inch") unitToMm = 25.4;
            else if (uStr == "micron") unitToMm = 0.001;
        }
    }
    const f64 sc = unitToMm * mmToSceneScale;

    CanonicalMesh cm{};
    size_t pos = 0;
    u32 vertBase = 0;
    while (pos < modelXml.size()) {
        size_t lt = modelXml.find('<', pos);
        if (lt == std::string::npos) break;
        size_t gt = modelXml.find('>', lt);
        if (gt == std::string::npos) break;
        std::string_view tag(modelXml.data() + lt + 1, gt - lt - 1);
        pos = gt + 1;

        if (tag.starts_with("mesh")) {
            vertBase = static_cast<u32>(cm.positions.size());
        } else if (tag.starts_with("vertex ")) {
            const f64 x = extractXmlDouble(tag, "x") * sc;
            const f64 y = extractXmlDouble(tag, "y") * sc;
            const f64 z = extractXmlDouble(tag, "z") * sc;
            // 3MF Z-up -> Frame Y-up: (x, z, -y)
            cm.positions.push_back({static_cast<f32>(x), static_cast<f32>(z), static_cast<f32>(-y)});
        } else if (tag.starts_with("triangle ")) {
            const u32 v1 = vertBase + static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v1"))));
            const u32 v2 = vertBase + static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v2"))));
            const u32 v3 = vertBase + static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v3"))));
            if (v1 < cm.positions.size() && v2 < cm.positions.size() && v3 < cm.positions.size()) {
                cm.indices.push_back(v1); cm.indices.push_back(v2); cm.indices.push_back(v3);
            }
        }
    }

    if (cm.positions.empty() || cm.indices.size() < 3) {
        if (outError) *outError = "3MF model contained zero triangles";
        return false;
    }
    finalizeImportedMesh(std::move(cm), name.empty() ? "3MF_Model" : name, scene, meshes, jobs, outResult, merge);
    return true;
}

bool exportSceneTo3mfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<Vec3f> pos;
    std::vector<u32> idx;
    collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx);
    if (pos.empty() || idx.size() < 3) return false;

    std::ostringstream xml;
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<model unit=\"millimeter\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">\n"
        << " <resources><object id=\"1\" type=\"model\"><mesh><vertices>\n";
    for (const Vec3f& p : pos) {
        // Frame Y-up -> 3MF Z-up: (x, -z, y)
        xml << "  <vertex x=\"" << p.x << "\" y=\"" << (-p.z) << "\" z=\"" << p.y << "\"/>\n";
    }
    xml << " </vertices><triangles>\n";
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        xml << "  <triangle v1=\"" << idx[t] << "\" v2=\"" << idx[t + 1] << "\" v3=\"" << idx[t + 2] << "\"/>\n";
    }
    xml << " </triangles></mesh></object></resources>\n"
        << " <build><item objectid=\"1\"/></build>\n</model>\n";

    const std::string contentTypes =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>"
        "</Types>";
    const std::string rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>"
        "</Relationships>";

    struct ZipEntry { std::string name; std::vector<u8> raw; std::vector<u8> comp; u32 crc = 0; u32 lfhOff = 0; u16 method = 8; };
    std::vector<ZipEntry> entries;
    auto addEntry = [&](std::string nm, const std::string& body) {
        ZipEntry e{};
        e.name = std::move(nm);
        e.raw.assign(body.begin(), body.end());
        e.crc = crc32(e.raw);
        if (rawDeflateCompress(e.raw, e.comp) && e.comp.size() < e.raw.size()) {
            e.method = 8u;
        } else {
            e.method = 0u;
            e.comp = e.raw;
        }
        entries.push_back(std::move(e));
    };
    addEntry("[Content_Types].xml", contentTypes);
    addEntry("_rels/.rels", rels);
    addEntry("3D/3dmodel.model", xml.str());

    for (auto& e : entries) {
        e.lfhOff = static_cast<u32>(outBytes.size());
        appendU32LE(outBytes, 0x04034B50u);
        appendU16LE(outBytes, 20u);
        appendU16LE(outBytes, 0u);
        appendU16LE(outBytes, e.method);
        appendU16LE(outBytes, 0u); appendU16LE(outBytes, 0u);
        appendU32LE(outBytes, e.crc);
        appendU32LE(outBytes, static_cast<u32>(e.comp.size()));
        appendU32LE(outBytes, static_cast<u32>(e.raw.size()));
        appendU16LE(outBytes, static_cast<u16>(e.name.size()));
        appendU16LE(outBytes, 0u);
        outBytes.insert(outBytes.end(), e.name.begin(), e.name.end());
        outBytes.insert(outBytes.end(), e.comp.begin(), e.comp.end());
    }
    const u32 cdOff = static_cast<u32>(outBytes.size());
    for (const auto& e : entries) {
        appendU32LE(outBytes, 0x02014B50u);
        appendU16LE(outBytes, 20u); appendU16LE(outBytes, 20u);
        appendU16LE(outBytes, 0u);
        appendU16LE(outBytes, e.method);
        appendU16LE(outBytes, 0u); appendU16LE(outBytes, 0u);
        appendU32LE(outBytes, e.crc);
        appendU32LE(outBytes, static_cast<u32>(e.comp.size()));
        appendU32LE(outBytes, static_cast<u32>(e.raw.size()));
        appendU16LE(outBytes, static_cast<u16>(e.name.size()));
        appendU16LE(outBytes, 0u); appendU16LE(outBytes, 0u);
        appendU16LE(outBytes, 0u); appendU16LE(outBytes, 0u);
        appendU32LE(outBytes, 0u);
        appendU32LE(outBytes, e.lfhOff);
        outBytes.insert(outBytes.end(), e.name.begin(), e.name.end());
    }
    const u32 cdSize = static_cast<u32>(outBytes.size()) - cdOff;
    appendU32LE(outBytes, 0x06054B50u);
    appendU16LE(outBytes, 0u); appendU16LE(outBytes, 0u);
    appendU16LE(outBytes, static_cast<u16>(entries.size()));
    appendU16LE(outBytes, static_cast<u16>(entries.size()));
    appendU32LE(outBytes, cdSize);
    appendU32LE(outBytes, cdOff);
    appendU16LE(outBytes, 0u);
    return true;
}

// =============================================================================
// 4. SVG (Outlined Cubic Bezier Contours -> Editable EntityKind::Spline!)
// =============================================================================

bool importSvgBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::string_view xml(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    SplineCageData cage{};
    cage.version = 4;

    auto addSeg = [&](u32 va, u32 vb, Vec3d ha, Vec3d hb, SplineSequence& seq) {
        SplineSegment s{};
        s.id = "e" + std::to_string(cage.nextId++);
        s.a = va; s.b = vb; s.ha = ha; s.hb = hb; s.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(s));
    };

    auto parsePathD = [&](std::string_view d) {
        size_t i = 0;
        auto skipSep = [&]() {
            while (i < d.size() && (std::isspace(static_cast<unsigned char>(d[i])) || d[i] == ',')) ++i;
        };
        auto readNum = [&](f64& out) -> bool {
            skipSep();
            if (i >= d.size()) return false;
            const char* start = d.data() + i;
            char* end = nullptr;
            out = std::strtod(start, &end);
            if (end == start || !std::isfinite(out)) return false;
            i = static_cast<size_t>(end - d.data());
            return true;
        };

        char cmd = 0;
        Vec2d cur{0, 0}, startPt{0, 0}, lastCtrl{0, 0};
        u32 curVert = kInvalidU32, startVert = kInvalidU32;
        SplineSequence seq{};
        auto finishSeq = [&](bool closed) {
            if (!seq.segments.empty()) {
                seq.closed = closed;
                cage.sequences.push_back(std::move(seq));
                seq = SplineSequence{};
            }
        };

        while (i < d.size()) {
            skipSep();
            if (i >= d.size()) break;
            if (std::isalpha(static_cast<unsigned char>(d[i]))) {
                cmd = d[i++];
            }
            const bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
            const char ucmd = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));

            if (ucmd == 'M') {
                f64 x = 0, y = 0;
                if (!readNum(x) || !readNum(y)) break;
                finishSeq(false);
                if (rel) { x += cur.x; y += cur.y; }
                cur = startPt = lastCtrl = {x, y};
                startVert = curVert = static_cast<u32>(cage.vertices.size());
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), {cur.x * mmToSceneScale, -cur.y * mmToSceneScale, 0.0}});
                seq.id = "q" + std::to_string(cage.sequences.size());
                seq.first = startVert;
                cmd = rel ? 'l' : 'L'; // Subsequent coords are implicit lineto
            } else if (ucmd == 'L' || ucmd == 'H' || ucmd == 'V') {
                f64 x = cur.x, y = cur.y;
                if (ucmd == 'L') { if (!readNum(x) || !readNum(y)) break; if (rel) { x += cur.x; y += cur.y; } }
                else if (ucmd == 'H') { if (!readNum(x)) break; if (rel) x += cur.x; }
                else { if (!readNum(y)) break; if (rel) y += cur.y; }
                const u32 nv = static_cast<u32>(cage.vertices.size());
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), {x * mmToSceneScale, -y * mmToSceneScale, 0.0}});
                if (curVert != kInvalidU32) addSeg(curVert, nv, {}, {}, seq);
                cur = lastCtrl = {x, y};
                curVert = nv;
            } else if (ucmd == 'C' || ucmd == 'Q') {
                f64 x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
                if (ucmd == 'C') {
                    if (!readNum(x1) || !readNum(y1) || !readNum(x2) || !readNum(y2) || !readNum(x) || !readNum(y)) break;
                    if (rel) { x1 += cur.x; y1 += cur.y; x2 += cur.x; y2 += cur.y; x += cur.x; y += cur.y; }
                } else {
                    f64 qx = 0, qy = 0;
                    if (!readNum(qx) || !readNum(qy) || !readNum(x) || !readNum(y)) break;
                    if (rel) { qx += cur.x; qy += cur.y; x += cur.x; y += cur.y; }
                    // Exact quadratic -> cubic degree elevation
                    x1 = cur.x + (2.0 / 3.0) * (qx - cur.x); y1 = cur.y + (2.0 / 3.0) * (qy - cur.y);
                    x2 = x + (2.0 / 3.0) * (qx - x);         y2 = y + (2.0 / 3.0) * (qy - y);
                }
                const u32 nv = static_cast<u32>(cage.vertices.size());
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), {x * mmToSceneScale, -y * mmToSceneScale, 0.0}});
                if (curVert != kInvalidU32) {
                    const Vec3d ha{(x1 - cur.x) * mmToSceneScale, -(y1 - cur.y) * mmToSceneScale, 0.0};
                    const Vec3d hb{(x2 - x) * mmToSceneScale, -(y2 - y) * mmToSceneScale, 0.0};
                    addSeg(curVert, nv, ha, hb, seq);
                }
                lastCtrl = {x2, y2};
                cur = {x, y};
                curVert = nv;
            } else if (ucmd == 'Z') {
                if (curVert != kInvalidU32 && startVert != kInvalidU32 && curVert != startVert) {
                    addSeg(curVert, startVert, {}, {}, seq);
                }
                finishSeq(true);
                cur = startPt;
                curVert = startVert;
                cmd = 0;
            } else {
                ++i;
            }
        }
        finishSeq(false);
    };

    size_t pos = 0;
    while (pos < xml.size()) {
        size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) break;
        size_t gt = xml.find('>', lt);
        if (gt == std::string_view::npos) break;
        std::string_view tag = xml.substr(lt + 1, gt - lt - 1);
        pos = gt + 1;

        if (tag.starts_with("path")) {
            std::string d;
            if (extractXmlAttr(tag, "d", d)) parsePathD(d);
        } else if (tag.starts_with("rect")) {
            const f64 x = extractXmlDouble(tag, "x"), y = extractXmlDouble(tag, "y");
            const f64 w = extractXmlDouble(tag, "width"), h = extractXmlDouble(tag, "height");
            if (w > 0 && h > 0) {
                std::ostringstream ds;
                ds << "M" << x << "," << y << " L" << (x + w) << "," << y << " L" << (x + w) << "," << (y + h) << " L" << x << "," << (y + h) << " Z";
                parsePathD(ds.str());
            }
        } else if (tag.starts_with("circle")) {
            const f64 cx = extractXmlDouble(tag, "cx"), cy = extractXmlDouble(tag, "cy"), r = extractXmlDouble(tag, "r");
            if (r > 0) {
                const f64 k = r * 0.55228475;
                std::ostringstream ds;
                ds << "M" << (cx + r) << "," << cy
                   << " C" << (cx + r) << "," << (cy + k) << " " << (cx + k) << "," << (cy + r) << " " << cx << "," << (cy + r)
                   << " C" << (cx - k) << "," << (cy + r) << " " << (cx - r) << "," << (cy + k) << " " << (cx - r) << "," << cy
                   << " C" << (cx - r) << "," << (cy - k) << " " << (cx - k) << "," << (cy - r) << " " << cx << "," << (cy - r)
                   << " C" << (cx + k) << "," << (cy - r) << " " << (cx + r) << "," << (cy - k) << " " << (cx + r) << "," << cy << " Z";
                parsePathD(ds.str());
            }
        }
    }

    if (cage.vertices.empty()) {
        if (outError) *outError = "SVG contained no supported contours";
        return false;
    }

    if (!merge) scene.clear();
    EntityCreateDesc desc{};
    desc.name            = name.empty() ? "SVG_Spline" : name;
    desc.kind            = EntityKind::Spline;
    desc.splineData.cage = std::move(cage);
    desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
    const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import SVG") : scene.createEntity(desc);
    scene.evaluateHierarchy(jobs);

    outResult.importedEntities = 1;
    outResult.rootEntities     = {eid};
    outResult.worldBounds      = spline_edit::computeCageAabb(scene.splineData(eid)->cage);
    return true;
}

// =============================================================================
// 5. DXF (ASCII LINE, LWPOLYLINE, CIRCLE, ARC, 3DFACE -> Editable Spline & Mesh!)
// =============================================================================

bool importDxfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::istringstream ss(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    std::string codeLine, valLine;
    SplineCageData cage{};
    cage.version = 4;
    CanonicalMesh faceMesh{};

    auto addLineSeg = [&](Vec3d a, Vec3d b) {
        const u32 va = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({"v" + std::to_string(cage.nextId++), a * mmToSceneScale});
        const u32 vb = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({"v" + std::to_string(cage.nextId++), b * mmToSceneScale});
        SplineSegment s{};
        s.id = "e" + std::to_string(cage.nextId++);
        s.a = va; s.b = vb;
        cage.segments.push_back(std::move(s));
    };

    std::string curEnt;
    bool inEntities = false;
    Vec3d p0{}, p1{}, p2{}, p3{};
    f64 radius = 0, aStart = 0, aEnd = 360;
    std::vector<Vec2d> lwPts;
    bool lwClosed = false;
    bool haveX = false;
    f64 curX = 0;

    auto flushEntity = [&]() {
        if (curEnt == "LINE") {
            addLineSeg(p0, p1);
        } else if (curEnt == "LWPOLYLINE" && lwPts.size() >= 2) {
            const u32 base = static_cast<u32>(cage.vertices.size());
            SplineSequence seq{};
            seq.id = "q" + std::to_string(cage.sequences.size());
            seq.first = base;
            seq.closed = lwClosed;
            for (const auto& pt : lwPts) {
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), {pt.x * mmToSceneScale, pt.y * mmToSceneScale, 0.0}});
            }
            const size_t n = lwPts.size();
            const size_t segN = lwClosed ? n : (n - 1);
            for (size_t i = 0; i < segN; ++i) {
                SplineSegment s{};
                s.id = "e" + std::to_string(cage.nextId++);
                s.a = base + static_cast<u32>(i);
                s.b = base + static_cast<u32>((i + 1) % n);
                s.sequence = seq.id;
                seq.segments.push_back(static_cast<u32>(cage.segments.size()));
                cage.segments.push_back(std::move(s));
            }
            cage.sequences.push_back(std::move(seq));
        } else if ((curEnt == "CIRCLE" || curEnt == "ARC") && radius > 1e-6) {
            const bool full = (curEnt == "CIRCLE");
            const f64 deg0 = full ? 0.0 : aStart;
            f64 deg1 = full ? 360.0 : aEnd;
            if (!full && deg1 <= deg0) deg1 += 360.0;
            const u32 segs = full ? 16u : 12u;
            const u32 base = static_cast<u32>(cage.vertices.size());
            for (u32 i = 0; i <= (full ? segs - 1 : segs); ++i) {
                const f64 ang = (deg0 + (deg1 - deg0) * static_cast<f64>(i) / static_cast<f64>(segs)) * (kPiD / 180.0);
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++),
                    {(p0.x + radius * std::cos(ang)) * mmToSceneScale, (p0.y + radius * std::sin(ang)) * mmToSceneScale, p0.z * mmToSceneScale}});
            }
            for (u32 i = 0; i < segs; ++i) {
                SplineSegment s{};
                s.id = "e" + std::to_string(cage.nextId++);
                s.a = base + i;
                s.b = base + (full ? ((i + 1) % segs) : (i + 1));
                cage.segments.push_back(std::move(s));
            }
        } else if (curEnt == "3DFACE") {
            const u32 b = static_cast<u32>(faceMesh.positions.size());
            auto pushP = [&](Vec3d v) { faceMesh.positions.push_back({static_cast<f32>(v.x * mmToSceneScale), static_cast<f32>(v.y * mmToSceneScale), static_cast<f32>(v.z * mmToSceneScale)}); };
            pushP(p0); pushP(p1); pushP(p2);
            faceMesh.indices.push_back(b); faceMesh.indices.push_back(b + 1); faceMesh.indices.push_back(b + 2);
            if (length(p3 - p2) > 1e-6) {
                pushP(p3);
                faceMesh.indices.push_back(b); faceMesh.indices.push_back(b + 2); faceMesh.indices.push_back(b + 3);
            }
        }
        curEnt.clear();
        p0 = p1 = p2 = p3 = {};
        radius = 0; aStart = 0; aEnd = 360;
        lwPts.clear(); lwClosed = false; haveX = false;
    };

    while (std::getline(ss, codeLine) && std::getline(ss, valLine)) {
        if (!valLine.empty() && valLine.back() == '\r') valLine.pop_back();
        const int code = std::atoi(codeLine.c_str());
        if (code == 2 && valLine == "ENTITIES") { inEntities = true; continue; }
        if (code == 0 && valLine == "ENDSEC") { flushEntity(); inEntities = false; continue; }
        if (!inEntities) continue;
        if (code == 0) {
            flushEntity();
            curEnt = valLine;
        } else if (!curEnt.empty()) {
            const f64 v = std::atof(valLine.c_str());
            if (curEnt == "LWPOLYLINE") {
                if (code == 70) lwClosed = (static_cast<int>(v) & 1) != 0;
                else if (code == 10) { curX = v; haveX = true; }
                else if (code == 20 && haveX) { lwPts.push_back({curX, v}); haveX = false; }
            } else {
                if (code == 10) p0.x = v; else if (code == 20) p0.y = v; else if (code == 30) p0.z = v;
                else if (code == 11) p1.x = v; else if (code == 21) p1.y = v; else if (code == 31) p1.z = v;
                else if (code == 12) p2.x = v; else if (code == 22) p2.y = v; else if (code == 32) p2.z = v;
                else if (code == 13) p3.x = v; else if (code == 23) p3.y = v; else if (code == 33) p3.z = v;
                else if (code == 40) radius = v;
                else if (code == 50) aStart = v;
                else if (code == 51) aEnd = v;
            }
        }
    }
    flushEntity();

    if (cage.vertices.empty() && faceMesh.indices.empty()) {
        if (outError) *outError = "DXF contained no supported geometry";
        return false;
    }

    if (!merge) { scene.clear(); meshes.clear(); }
    if (!cage.vertices.empty()) {
        EntityCreateDesc desc{};
        desc.name            = name.empty() ? "DXF_Spline" : name;
        desc.kind            = EntityKind::Spline;
        desc.splineData.cage = std::move(cage);
        desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
        const EntityId eid = merge ? scene.createEntityWithUndo(desc, "Import DXF") : scene.createEntity(desc);
        outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
    }
    if (faceMesh.indices.size() >= 3) {
        MeshImportResult mr{};
        finalizeImportedMesh(std::move(faceMesh), (name.empty() ? "DXF" : name) + "_Faces", scene, meshes, jobs, mr, true);
        outResult.importedEntities += mr.importedEntities;
        outResult.importedMeshes   += mr.importedMeshes;
        for (EntityId id : mr.rootEntities) outResult.rootEntities.push_back(id);
    }
    scene.evaluateHierarchy(jobs);
    return true;
}

// =============================================================================
// 6. glTF 2.0 (.gltf JSON + External or Base64 Data-URI .bin -> GLB bridge!)
// =============================================================================

bool importGltfJsonFile(const std::filesystem::path& path, SceneStore& scene,
                        std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                        bool merge, std::string* outError) {
    std::vector<u8> jsonBytes;
    if (!readFileBytes(path, jsonBytes, outError)) return false;
    std::string jsonStr(reinterpret_cast<const char*>(jsonBytes.data()), jsonBytes.size());

    // Resolve first buffer URI (data:application/octet-stream;base64,... OR relative external .bin)
    std::vector<u8> binData;
    const size_t bufsPos = jsonStr.find("\"buffers\"");
    if (bufsPos != std::string::npos) {
        const size_t uriPos = jsonStr.find("\"uri\"", bufsPos);
        if (uriPos != std::string::npos) {
            const size_t q0 = jsonStr.find('"', uriPos + 5);
            const size_t q1 = (q0 != std::string::npos) ? jsonStr.find('"', q0 + 1) : std::string::npos;
            if (q0 != std::string::npos && q1 != std::string::npos) {
                const std::string uri = jsonStr.substr(q0 + 1, q1 - q0 - 1);
                const size_t comma = uri.find("base64,");
                if (comma != std::string::npos) {
                    decodeBase64(std::string_view(uri).substr(comma + 7), binData);
                } else {
                    readFileBytes(path.parent_path() / uri, binData, nullptr);
                }
            }
        }
    }

    // Wrap JSON + BIN into a canonical in-memory GLB 2.0 stream and reuse our full glTF 2.0 loader!
    while (jsonStr.size() % 4 != 0) jsonStr.push_back(' ');
    while (binData.size() % 4 != 0) binData.push_back(0u);
    const u32 totalLen = static_cast<u32>(12 + 8 + jsonStr.size() + (binData.empty() ? 0 : 8 + binData.size()));
    std::vector<u8> glb;
    glb.reserve(totalLen);
    appendU32LE(glb, 0x46546C67u); // "glTF"
    appendU32LE(glb, 2u);
    appendU32LE(glb, totalLen);
    appendU32LE(glb, static_cast<u32>(jsonStr.size()));
    appendU32LE(glb, 0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), jsonStr.begin(), jsonStr.end());
    if (!binData.empty()) {
        appendU32LE(glb, static_cast<u32>(binData.size()));
        appendU32LE(glb, 0x004E4942u); // "BIN\0"
        glb.insert(glb.end(), binData.begin(), binData.end());
    }
    return importGlbBytes(glb, path.stem().string(), scene, meshes, jobs, outResult, merge, outError);
}

// =============================================================================
// Unified File Dispatch Wrappers
// =============================================================================

bool loadExtraFormatFile(const std::filesystem::path& path, SceneStore& scene,
                         std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                         bool merge, f64 mmToSceneScale, std::string* outError) {
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (ext == ".gltf") {
        return importGltfJsonFile(path, scene, meshes, jobs, outResult, merge, outError);
    }
    if (ext == ".step" || ext == ".stp") {
        return importStepFile(path, scene, meshes, jobs, outResult, merge, outError);
    }
    std::vector<u8> bytes;
    if (!readFileBytes(path, bytes, outError)) return false;
    const std::string stem = path.stem().string();
    if (ext == ".ply") return importPlyBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
    if (ext == ".vtk") return importVtkBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
    if (ext == ".3mf") return import3mfBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
    if (ext == ".svg") return importSvgBytes(bytes, stem, scene, jobs, outResult, merge, mmToSceneScale, outError);
    if (ext == ".dxf") return importDxfBytes(bytes, stem, scene, meshes, jobs, outResult, merge, mmToSceneScale, outError);
    if (outError) *outError = "Unsupported file format: " + ext;
    return false;
}

bool exportSceneToVtkBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<Vec3f> pos;
    std::vector<u32> idx;
    collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx);
    if (pos.empty() || idx.size() < 3) return false;
    const size_t tc = idx.size() / 3;

    std::ostringstream ss;
    ss << "# vtk DataFile Version 3.0\n"
       << "Exported by Frame Native\n"
       << "ASCII\n"
       << "DATASET POLYDATA\n"
       << "POINTS " << pos.size() << " float\n";
    for (const auto& p : pos) ss << p.x << ' ' << p.y << ' ' << p.z << '\n';
    ss << "POLYGONS " << tc << ' ' << (tc * 4) << '\n';
    for (size_t t = 0; t < tc; ++t) {
        ss << "3 " << idx[t * 3 + 0] << ' ' << idx[t * 3 + 1] << ' ' << idx[t * 3 + 2] << '\n';
    }
    const std::string s = ss.str();
    outBytes.assign(s.begin(), s.end());
    return true;
}

bool saveExtraFormatFile(const std::filesystem::path& path, const SceneStore& scene,
                         std::span<const CanonicalMesh> meshes, f64 sceneToMmScale,
                         std::string* outError) {
    std::string ext = path.extension().string();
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
    if (outError) *outError = "Unsupported export format: " + ext;
    return false;
}

} // namespace frame::io

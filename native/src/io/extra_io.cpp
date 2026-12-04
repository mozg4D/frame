#include "io/extra_io.hpp"

#include "geometry/spline_edit.hpp"
#include "io/gltf_io.hpp"
#include "io/gzip_codec.hpp"
#include "io/hash_codec.hpp"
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

std::string encodeBase64(std::span<const u8> data) {
    static constexpr char kEnc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < data.size()) {
        const u32 n = (static_cast<u32>(data[i]) << 16) | (static_cast<u32>(data[i + 1]) << 8) | data[i + 2];
        out.push_back(kEnc[(n >> 18) & 63u]);
        out.push_back(kEnc[(n >> 12) & 63u]);
        out.push_back(kEnc[(n >> 6)  & 63u]);
        out.push_back(kEnc[n & 63u]);
        i += 3;
    }
    if (i < data.size()) {
        const u32 a = data[i];
        const u32 b = (i + 1 < data.size()) ? data[i + 1] : 0u;
        const u32 n = (a << 16) | (b << 8);
        out.push_back(kEnc[(n >> 18) & 63u]);
        out.push_back(kEnc[(n >> 12) & 63u]);
        out.push_back((i + 1 < data.size()) ? kEnc[(n >> 6) & 63u] : '=');
        out.push_back('=');
    }
    return out;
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

    // Parse <basematerials> colors & multi-part <object> assemblies!
    struct ThreeMfPart {
        std::string   name;
        i32           matIdx = -1;
        CanonicalMesh mesh;
    };
    std::vector<u32> baseColors;
    std::vector<std::string> baseNames;
    std::vector<ThreeMfPart> parts;
    ThreeMfPart* curPart = nullptr;

    auto parseHexColor = [](const std::string& hex) -> u32 {
        if (hex.size() < 7 || hex[0] != '#') return packRgba8(180, 180, 180, 255);
        auto hv = [](char c) -> u32 {
            if (c >= '0' && c <= '9') return static_cast<u32>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<u32>(10 + c - 'a');
            if (c >= 'A' && c <= 'F') return static_cast<u32>(10 + c - 'A');
            return 0u;
        };
        const u32 r = (hv(hex[1]) << 4) | hv(hex[2]);
        const u32 g = (hv(hex[3]) << 4) | hv(hex[4]);
        const u32 b = (hv(hex[5]) << 4) | hv(hex[6]);
        return packRgba8(static_cast<u8>(r), static_cast<u8>(g), static_cast<u8>(b), 255u);
    };

    size_t pos = 0;
    while (pos < modelXml.size()) {
        size_t lt = modelXml.find('<', pos);
        if (lt == std::string::npos) break;
        size_t gt = modelXml.find('>', lt);
        if (gt == std::string::npos) break;
        std::string_view tag(modelXml.data() + lt + 1, gt - lt - 1);
        pos = gt + 1;

        if (tag.starts_with("base ")) {
            std::string col, bn;
            extractXmlAttr(tag, "displaycolor", col);
            extractXmlAttr(tag, "name", bn);
            baseColors.push_back(parseHexColor(col));
            baseNames.push_back(bn.empty() ? ("3MF_Mat_" + std::to_string(baseColors.size())) : bn);
        } else if (tag.starts_with("object ")) {
            ThreeMfPart pt{};
            std::string oname;
            extractXmlAttr(tag, "name", oname);
            pt.name = oname.empty() ? ("Part_" + std::to_string(parts.size() + 1)) : oname;
            std::string pidx;
            if (extractXmlAttr(tag, "pindex", pidx)) pt.matIdx = std::atoi(pidx.c_str());
            parts.push_back(std::move(pt));
            curPart = &parts.back();
        } else if (tag.starts_with("/object")) {
            curPart = nullptr;
        } else if (tag.starts_with("vertex ")) {
            if (!curPart) {
                parts.push_back({name.empty() ? "3MF_Model" : name, -1, {}});
                curPart = &parts.back();
            }
            const f64 x = extractXmlDouble(tag, "x") * sc;
            const f64 y = extractXmlDouble(tag, "y") * sc;
            const f64 z = extractXmlDouble(tag, "z") * sc;
            // 3MF Z-up -> Frame Y-up: (x, z, -y)
            curPart->mesh.positions.push_back({static_cast<f32>(x), static_cast<f32>(z), static_cast<f32>(-y)});
        } else if (tag.starts_with("triangle ") && curPart) {
            const u32 v1 = static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v1"))));
            const u32 v2 = static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v2"))));
            const u32 v3 = static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v3"))));
            if (v1 < curPart->mesh.positions.size() && v2 < curPart->mesh.positions.size() && v3 < curPart->mesh.positions.size()) {
                curPart->mesh.indices.push_back(v1); curPart->mesh.indices.push_back(v2); curPart->mesh.indices.push_back(v3);
            }
        }
    }

    // Keep only non-empty parts
    std::vector<ThreeMfPart> validParts;
    for (auto& pt : parts) {
        if (!pt.mesh.positions.empty() && pt.mesh.indices.size() >= 3) validParts.push_back(std::move(pt));
    }
    if (validParts.empty()) {
        if (outError) *outError = "3MF model contained zero triangles";
        return false;
    }

    if (!merge) { scene.clear(); meshes.clear(); }

    // Create materials for <basematerials>
    std::vector<u32> createdMats;
    for (size_t i = 0; i < baseColors.size(); ++i) {
        const u32 c = baseColors[i];
        const f64 r = (c & 0xFFu) / 255.0, g = ((c >> 8) & 0xFFu) / 255.0, b = ((c >> 16) & 0xFFu) / 255.0;
        const f64 mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
        f64 l = (mx + mn) * 0.5, s = 0.0, h = 0.0;
        if (d > 1e-6) {
            s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
            if (mx == r) h = (g - b) / d + (g < b ? 6.0 : 0.0);
            else if (mx == g) h = (b - r) / d + 2.0;
            else h = (r - g) / d + 4.0;
            h *= 60.0;
        }
        MaterialRecord mr{};
        mr.name = baseNames[i];
        mr.h = h; mr.s = s * 100.0; mr.l = l * 100.0;
        createdMats.push_back(scene.addMaterial(std::move(mr)));
    }

    EntityId parentGroup = EntityId::invalid();
    if (validParts.size() > 1) {
        EntityCreateDesc gd{};
        gd.name = name.empty() ? "3MF_Assembly" : name;
        gd.kind = EntityKind::Group;
        parentGroup = merge ? scene.createEntityWithUndo(gd, "Import 3MF") : scene.createEntity(gd);
        outResult.rootEntities.push_back(parentGroup);
        ++outResult.importedEntities;
    }

    Aabb3f totalBounds{};
    for (auto& pt : validParts) {
        pt.mesh.name = (validParts.size() == 1 && !name.empty()) ? name : pt.name;
        pt.mesh.computeCreaseNormals();
        pt.mesh.recomputeBounds();
        const u32 meshIdx = static_cast<u32>(meshes.size());
        const BoundingSphere4f sp = pt.mesh.sphere;
        totalBounds.expand(pt.mesh.bounds.min);
        totalBounds.expand(pt.mesh.bounds.max);
        meshes.push_back(std::move(pt.mesh));

        EntityCreateDesc desc{};
        desc.name        = (validParts.size() == 1 && !name.empty()) ? name : pt.name;
        desc.kind        = EntityKind::Mesh;
        desc.parent      = parentGroup;
        desc.meshIndex   = meshIdx;
        desc.localSphere = sp;
        if (pt.matIdx >= 0 && static_cast<size_t>(pt.matIdx) < createdMats.size()) {
            desc.materialId = createdMats[static_cast<size_t>(pt.matIdx)];
            desc.colorRgba8 = baseColors[static_cast<size_t>(pt.matIdx)];
        }
        const EntityId eid = (merge && !parentGroup.isValid()) ? scene.createEntityWithUndo(desc, "Import 3MF") : scene.createEntity(desc);
        if (!parentGroup.isValid()) outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
        ++outResult.importedMeshes;
    }
    scene.evaluateHierarchy(jobs);
    outResult.worldBounds = totalBounds;
    return true;
}

bool exportSceneTo3mfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);

    // Collect distinct parts & material colors for multi-part + multi-material 3MF!
    struct PartOut {
        u32                objId = 2;
        std::string        name;
        u32                pindex = 0;
        std::vector<Vec3f> pos;
        std::vector<u32>   idx;
    };
    std::vector<u32> matColors;
    std::vector<std::string> matNames;
    auto findOrAddMat = [&](u32 rgba, const std::string& mname) -> u32 {
        for (size_t i = 0; i < matColors.size(); ++i) {
            if (matColors[i] == rgba) return static_cast<u32>(i);
        }
        matColors.push_back(rgba);
        matNames.push_back(mname.empty() ? ("Mat_" + std::to_string(matColors.size())) : mname);
        return static_cast<u32>(matColors.size() - 1u);
    };

    std::vector<PartOut> parts;
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        PartOut po{};
        po.objId = static_cast<u32>(parts.size() + 2u);
        po.name  = cm.name.empty() ? ("Part_" + std::to_string(parts.size() + 1u)) : cm.name;
        for (char& c : po.name) if (c == '"' || c == '<' || c == '>' || c == '&') c = '_';
        u32 col = occ.colorRgba8;
        std::string mname;
        if (occ.ownerId.isValid() && scene.isAlive(occ.ownerId)) {
            const u32 mid = scene.effectiveMaterialId(occ.ownerId);
            if (mid < scene.materials().size()) {
                col   = scene.materials()[mid].previewRgba8();
                mname = scene.materials()[mid].name;
            }
        }
        po.pindex = findOrAddMat(col, mname);
        const bool flip = (occ.world.determinant3x3() < 0.0);
        po.pos.reserve(cm.positions.size());
        for (const Vec3f& p : cm.positions) {
            const Vec3d wp = occ.world.transformPoint({p.x, p.y, p.z}) * sceneToMmScale;
            po.pos.push_back({static_cast<f32>(wp.x), static_cast<f32>(wp.y), static_cast<f32>(wp.z)});
        }
        po.idx.reserve(cm.indices.size());
        for (size_t t = 0; t + 2 < cm.indices.size(); t += 3) {
            po.idx.push_back(cm.indices[t + 0]);
            po.idx.push_back(cm.indices[t + (flip ? 2 : 1)]);
            po.idx.push_back(cm.indices[t + (flip ? 1 : 2)]);
        }
        parts.push_back(std::move(po));
    }
    if (parts.empty()) return false;

    std::ostringstream xml;
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<model unit=\"millimeter\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">\n"
        << " <resources>\n"
        << "  <basematerials id=\"1\">\n";
    for (size_t i = 0; i < matColors.size(); ++i) {
        char hex[16];
        std::snprintf(hex, sizeof(hex), "#%02X%02X%02X",
                      matColors[i] & 0xFFu, (matColors[i] >> 8) & 0xFFu, (matColors[i] >> 16) & 0xFFu);
        std::string mn = matNames[i];
        for (char& c : mn) if (c == '"' || c == '<' || c == '>' || c == '&') c = '_';
        xml << "   <base name=\"" << mn << "\" displaycolor=\"" << hex << "\"/>\n";
    }
    xml << "  </basematerials>\n";
    for (const auto& po : parts) {
        xml << "  <object id=\"" << po.objId << "\" name=\"" << po.name << "\" type=\"model\" pid=\"1\" pindex=\"" << po.pindex << "\"><mesh><vertices>\n";
        for (const Vec3f& p : po.pos) {
            // Frame Y-up -> 3MF Z-up: (x, -z, y)
            xml << "   <vertex x=\"" << p.x << "\" y=\"" << (-p.z) << "\" z=\"" << p.y << "\"/>\n";
        }
        xml << "  </vertices><triangles>\n";
        for (size_t t = 0; t + 2 < po.idx.size(); t += 3) {
            xml << "   <triangle v1=\"" << po.idx[t] << "\" v2=\"" << po.idx[t + 1] << "\" v3=\"" << po.idx[t + 2] << "\"/>\n";
        }
        xml << "  </triangles></mesh></object>\n";
    }
    xml << " </resources>\n <build>\n";
    for (const auto& po : parts) {
        xml << "  <item objectid=\"" << po.objId << "\"/>\n";
    }
    xml << " </build>\n</model>\n";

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
// 4. SVG (Full Path M/L/H/V/C/S/Q/T/A/Z, Shapes & <g transform> + SVG Export!)
// =============================================================================

namespace {

struct SvgMat2D {
    f64 a = 1, b = 0, c = 0, d = 1, e = 0, f = 0; // [a c e; b d f; 0 0 1]
    Vec2d apply(Vec2d p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    static SvgMat2D mul(const SvgMat2D& m1, const SvgMat2D& m2) {
        return {
            m1.a * m2.a + m1.c * m2.b,
            m1.b * m2.a + m1.d * m2.b,
            m1.a * m2.c + m1.c * m2.d,
            m1.b * m2.c + m1.d * m2.d,
            m1.a * m2.e + m1.c * m2.f + m1.e,
            m1.b * m2.e + m1.d * m2.f + m1.f,
        };
    }
};

SvgMat2D parseSvgTransform(std::string_view s) {
    SvgMat2D res{};
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (std::isspace(static_cast<unsigned char>(s[i])) || s[i] == ',')) ++i;
        size_t fnStart = i;
        while (i < s.size() && std::isalpha(static_cast<unsigned char>(s[i]))) ++i;
        std::string_view fn = s.substr(fnStart, i - fnStart);
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size() || s[i] != '(') { ++i; continue; }
        ++i;
        size_t close = s.find(')', i);
        if (close == std::string_view::npos) break;
        std::string_view args = s.substr(i, close - i);
        i = close + 1;
        std::vector<f64> nums;
        size_t p = 0;
        while (p < args.size()) {
            while (p < args.size() && (std::isspace(static_cast<unsigned char>(args[p])) || args[p] == ',')) ++p;
            if (p >= args.size()) break;
            char* end = nullptr;
            const f64 v = std::strtod(args.data() + p, &end);
            if (end == args.data() + p) { ++p; continue; }
            nums.push_back(v);
            p = static_cast<size_t>(end - args.data());
        }
        SvgMat2D t{};
        if (fn == "translate" && !nums.empty()) {
            t.e = nums[0]; t.f = (nums.size() >= 2) ? nums[1] : 0.0;
        } else if (fn == "scale" && !nums.empty()) {
            t.a = nums[0]; t.d = (nums.size() >= 2) ? nums[1] : nums[0];
        } else if (fn == "rotate" && !nums.empty()) {
            const f64 r = nums[0] * (kPiD / 180.0);
            const f64 co = std::cos(r), si = std::sin(r);
            t.a = co; t.b = si; t.c = -si; t.d = co;
            if (nums.size() >= 3) {
                const f64 cx = nums[1], cy = nums[2];
                t = SvgMat2D::mul({1, 0, 0, 1, cx, cy}, SvgMat2D::mul(t, {1, 0, 0, 1, -cx, -cy}));
            }
        } else if (fn == "matrix" && nums.size() >= 6) {
            t = {nums[0], nums[1], nums[2], nums[3], nums[4], nums[5]};
        }
        res = SvgMat2D::mul(res, t);
    }
    return res;
}

} // namespace

bool importSvgBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::string_view xml(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    SplineCageData cage{};
    cage.version = 4;

    std::vector<SvgMat2D> xformStack(1, SvgMat2D{});
    auto toWorld = [&](Vec2d p, const SvgMat2D& m) -> Vec3d {
        const Vec2d q = m.apply(p);
        return {q.x * mmToSceneScale, -q.y * mmToSceneScale, 0.0};
    };

    auto addSeg = [&](u32 va, u32 vb, Vec3d ha, Vec3d hb, SplineSequence& seq) {
        SplineSegment s{};
        s.id = "e" + std::to_string(cage.nextId++);
        s.a = va; s.b = vb; s.ha = ha; s.hb = hb; s.sequence = seq.id;
        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
        cage.segments.push_back(std::move(s));
    };

    auto parsePathD = [&](std::string_view d, const SvgMat2D& xf) {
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
        auto readFlag = [&](int& out) -> bool {
            skipSep();
            if (i >= d.size() || (d[i] != '0' && d[i] != '1')) return false;
            out = (d[i++] == '1') ? 1 : 0;
            return true;
        };

        char cmd = 0, prevUcmd = 0;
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
        auto emitCubic = [&](Vec2d p1, Vec2d p2, Vec2d pEnd) {
            const Vec3d w0 = toWorld(cur, xf);
            const Vec3d w1 = toWorld(p1, xf);
            const Vec3d w2 = toWorld(p2, xf);
            const Vec3d w3 = toWorld(pEnd, xf);
            const u32 nv = static_cast<u32>(cage.vertices.size());
            cage.vertices.push_back({"v" + std::to_string(cage.nextId++), w3});
            if (curVert != kInvalidU32) addSeg(curVert, nv, w1 - w0, w2 - w3, seq);
            lastCtrl = p2;
            cur = pEnd;
            curVert = nv;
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
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), toWorld(cur, xf)});
                seq.id = "q" + std::to_string(cage.sequences.size());
                seq.first = startVert;
                cmd = rel ? 'l' : 'L';
            } else if (ucmd == 'L' || ucmd == 'H' || ucmd == 'V') {
                f64 x = cur.x, y = cur.y;
                if (ucmd == 'L') { if (!readNum(x) || !readNum(y)) break; if (rel) { x += cur.x; y += cur.y; } }
                else if (ucmd == 'H') { if (!readNum(x)) break; if (rel) x += cur.x; }
                else { if (!readNum(y)) break; if (rel) y += cur.y; }
                const u32 nv = static_cast<u32>(cage.vertices.size());
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), toWorld({x, y}, xf)});
                if (curVert != kInvalidU32) addSeg(curVert, nv, {}, {}, seq);
                cur = lastCtrl = {x, y};
                curVert = nv;
            } else if (ucmd == 'C' || ucmd == 'S') {
                f64 x1 = cur.x, y1 = cur.y, x2 = 0, y2 = 0, x = 0, y = 0;
                if (ucmd == 'C') {
                    if (!readNum(x1) || !readNum(y1) || !readNum(x2) || !readNum(y2) || !readNum(x) || !readNum(y)) break;
                    if (rel) { x1 += cur.x; y1 += cur.y; x2 += cur.x; y2 += cur.y; x += cur.x; y += cur.y; }
                } else {
                    if (prevUcmd == 'C' || prevUcmd == 'S') { x1 = 2.0 * cur.x - lastCtrl.x; y1 = 2.0 * cur.y - lastCtrl.y; }
                    if (!readNum(x2) || !readNum(y2) || !readNum(x) || !readNum(y)) break;
                    if (rel) { x2 += cur.x; y2 += cur.y; x += cur.x; y += cur.y; }
                }
                emitCubic({x1, y1}, {x2, y2}, {x, y});
            } else if (ucmd == 'Q' || ucmd == 'T') {
                f64 qx = cur.x, qy = cur.y, x = 0, y = 0;
                if (ucmd == 'Q') {
                    if (!readNum(qx) || !readNum(qy) || !readNum(x) || !readNum(y)) break;
                    if (rel) { qx += cur.x; qy += cur.y; x += cur.x; y += cur.y; }
                } else {
                    if (prevUcmd == 'Q' || prevUcmd == 'T') { qx = 2.0 * cur.x - lastCtrl.x; qy = 2.0 * cur.y - lastCtrl.y; }
                    if (!readNum(x) || !readNum(y)) break;
                    if (rel) { x += cur.x; y += cur.y; }
                }
                const Vec2d p1{cur.x + (2.0 / 3.0) * (qx - cur.x), cur.y + (2.0 / 3.0) * (qy - cur.y)};
                const Vec2d p2{x + (2.0 / 3.0) * (qx - x),         y + (2.0 / 3.0) * (qy - y)};
                emitCubic(p1, p2, {x, y});
                lastCtrl = {qx, qy}; // Keep quadratic control for subsequent T!
            } else if (ucmd == 'A') {
                // Exact W3C SVG elliptical arc -> cubic Bezier segments!
                f64 rx = 0, ry = 0, rotDeg = 0, ex = 0, ey = 0;
                int largeArc = 0, sweep = 0;
                if (!readNum(rx) || !readNum(ry) || !readNum(rotDeg) || !readFlag(largeArc) || !readFlag(sweep) || !readNum(ex) || !readNum(ey)) break;
                if (rel) { ex += cur.x; ey += cur.y; }
                rx = std::abs(rx); ry = std::abs(ry);
                if (rx < 1e-6 || ry < 1e-6 || std::hypot(ex - cur.x, ey - cur.y) < 1e-6) {
                    const u32 nv = static_cast<u32>(cage.vertices.size());
                    cage.vertices.push_back({"v" + std::to_string(cage.nextId++), toWorld({ex, ey}, xf)});
                    if (curVert != kInvalidU32) addSeg(curVert, nv, {}, {}, seq);
                    cur = lastCtrl = {ex, ey}; curVert = nv;
                } else {
                    const f64 phi = rotDeg * (kPiD / 180.0);
                    const f64 cp = std::cos(phi), sp = std::sin(phi);
                    const f64 dx2 = 0.5 * (cur.x - ex), dy2 = 0.5 * (cur.y - ey);
                    const f64 x1p = cp * dx2 + sp * dy2;
                    const f64 y1p = -sp * dx2 + cp * dy2;
                    f64 lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
                    if (lam > 1.0) { const f64 s = std::sqrt(lam); rx *= s; ry *= s; }
                    const f64 rx2 = rx * rx, ry2 = ry * ry, x1p2 = x1p * x1p, y1p2 = y1p * y1p;
                    const f64 num = std::max(0.0, rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2);
                    const f64 den = std::max(1e-12, rx2 * y1p2 + ry2 * x1p2);
                    const f64 sgn = (largeArc == sweep) ? -1.0 : 1.0;
                    const f64 fac = sgn * std::sqrt(num / den);
                    const f64 cxp = fac * (rx * y1p / ry);
                    const f64 cyp = fac * (-ry * x1p / rx);
                    const f64 cx = cp * cxp - sp * cyp + 0.5 * (cur.x + ex);
                    const f64 cy = sp * cxp + cp * cyp + 0.5 * (cur.y + ey);
                    auto vecAng = [](f64 ux, f64 uy, f64 vx, f64 vy) -> f64 {
                        const f64 n = std::hypot(ux, uy) * std::hypot(vx, vy);
                        const f64 c = std::clamp((ux * vx + uy * vy) / std::max(n, 1e-12), -1.0, 1.0);
                        return ((ux * vy - uy * vx) < 0.0 ? -1.0 : 1.0) * std::acos(c);
                    };
                    const f64 t1 = vecAng(1.0, 0.0, (x1p - cxp) / rx, (y1p - cyp) / ry);
                    f64 dt = vecAng((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
                    if (!sweep && dt > 0.0) dt -= 2.0 * kPiD;
                    if (sweep  && dt < 0.0) dt += 2.0 * kPiD;
                    const int segs = std::max(1, static_cast<int>(std::ceil(std::abs(dt) / (kPiD * 0.5))));
                    const f64 step = dt / static_cast<f64>(segs);
                    const f64 alpha = (4.0 / 3.0) * std::tan(step * 0.25);
                    auto evalPt = [&](f64 a) -> Vec2d {
                        const f64 ca = std::cos(a), sa = std::sin(a);
                        return {cx + cp * rx * ca - sp * ry * sa, cy + sp * rx * ca + cp * ry * sa};
                    };
                    auto evalTan = [&](f64 a) -> Vec2d {
                        const f64 ca = std::cos(a), sa = std::sin(a);
                        return {-cp * rx * sa - sp * ry * ca, -sp * rx * sa + cp * ry * ca};
                    };
                    for (int k = 0; k < segs; ++k) {
                        const f64 a0 = t1 + step * k;
                        const f64 a1 = t1 + step * (k + 1);
                        const Vec2d q0 = (k == 0) ? cur : evalPt(a0);
                        const Vec2d q3 = (k + 1 == segs) ? Vec2d{ex, ey} : evalPt(a1);
                        const Vec2d d0 = evalTan(a0), d1 = evalTan(a1);
                        emitCubic({q0.x + alpha * d0.x, q0.y + alpha * d0.y},
                                  {q3.x - alpha * d1.x, q3.y - alpha * d1.y}, q3);
                    }
                }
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
            prevUcmd = ucmd;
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
        const bool selfClose = !tag.empty() && tag.back() == '/';

        if (tag.starts_with("/g")) {
            if (xformStack.size() > 1) xformStack.pop_back();
            continue;
        }
        if (tag.starts_with("g") && (tag.size() == 1 || std::isspace(static_cast<unsigned char>(tag[1])))) {
            SvgMat2D m = xformStack.back();
            std::string tf;
            if (extractXmlAttr(tag, "transform", tf)) m = SvgMat2D::mul(m, parseSvgTransform(tf));
            if (!selfClose) xformStack.push_back(m);
            continue;
        }

        SvgMat2D localXf = xformStack.back();
        std::string ownTf;
        if (extractXmlAttr(tag, "transform", ownTf)) localXf = SvgMat2D::mul(localXf, parseSvgTransform(ownTf));

        if (tag.starts_with("path")) {
            std::string d;
            if (extractXmlAttr(tag, "d", d)) parsePathD(d, localXf);
        } else if (tag.starts_with("rect")) {
            const f64 x = extractXmlDouble(tag, "x"), y = extractXmlDouble(tag, "y");
            const f64 w = extractXmlDouble(tag, "width"), h = extractXmlDouble(tag, "height");
            if (w > 0 && h > 0) {
                std::ostringstream ds;
                ds << "M" << x << "," << y << " L" << (x + w) << "," << y << " L" << (x + w) << "," << (y + h) << " L" << x << "," << (y + h) << " Z";
                parsePathD(ds.str(), localXf);
            }
        } else if (tag.starts_with("circle") || tag.starts_with("ellipse")) {
            const f64 cx = extractXmlDouble(tag, "cx"), cy = extractXmlDouble(tag, "cy");
            const f64 rx = tag.starts_with("circle") ? extractXmlDouble(tag, "r") : extractXmlDouble(tag, "rx");
            const f64 ry = tag.starts_with("circle") ? rx : extractXmlDouble(tag, "ry");
            if (rx > 0 && ry > 0) {
                const f64 kx = rx * 0.55228475, ky = ry * 0.55228475;
                std::ostringstream ds;
                ds << "M" << (cx + rx) << "," << cy
                   << " C" << (cx + rx) << "," << (cy + ky) << " " << (cx + kx) << "," << (cy + ry) << " " << cx << "," << (cy + ry)
                   << " C" << (cx - kx) << "," << (cy + ry) << " " << (cx - rx) << "," << (cy + ky) << " " << (cx - rx) << "," << cy
                   << " C" << (cx - rx) << "," << (cy - ky) << " " << (cx - kx) << "," << (cy - ry) << " " << cx << "," << (cy - ry)
                   << " C" << (cx + kx) << "," << (cy - ry) << " " << (cx + rx) << "," << (cy - ky) << " " << (cx + rx) << "," << cy << " Z";
                parsePathD(ds.str(), localXf);
            }
        } else if (tag.starts_with("line")) {
            const f64 x1 = extractXmlDouble(tag, "x1"), y1 = extractXmlDouble(tag, "y1");
            const f64 x2 = extractXmlDouble(tag, "x2"), y2 = extractXmlDouble(tag, "y2");
            std::ostringstream ds;
            ds << "M" << x1 << "," << y1 << " L" << x2 << "," << y2;
            parsePathD(ds.str(), localXf);
        } else if (tag.starts_with("polygon") || tag.starts_with("polyline")) {
            std::string pts;
            if (extractXmlAttr(tag, "points", pts)) {
                std::vector<f64> nums;
                size_t p = 0;
                while (p < pts.size()) {
                    while (p < pts.size() && (std::isspace(static_cast<unsigned char>(pts[p])) || pts[p] == ',')) ++p;
                    if (p >= pts.size()) break;
                    char* end = nullptr;
                    const f64 v = std::strtod(pts.data() + p, &end);
                    if (end == pts.data() + p) { ++p; continue; }
                    nums.push_back(v);
                    p = static_cast<size_t>(end - pts.data());
                }
                if (nums.size() >= 4) {
                    std::ostringstream ds;
                    ds << "M" << nums[0] << "," << nums[1];
                    for (size_t k = 2; k + 1 < nums.size(); k += 2) ds << " L" << nums[k] << "," << nums[k + 1];
                    if (tag.starts_with("polygon")) ds << " Z";
                    parsePathD(ds.str(), localXf);
                }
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

bool exportSceneToSvgBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::ostringstream paths;
    f64 minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
    auto expand2 = [&](f64 x, f64 y) {
        minX = std::min(minX, x); maxX = std::max(maxX, x);
        minY = std::min(minY, y); maxY = std::max(maxY, y);
    };
    u32 exportedCount = 0;

    // 1. Export all visible editable Splines & ParamSplines as exact cubic Bezier paths (XY plane, SVG Y-down)!
    for (u32 i = 0; i < scene.count(); ++i) {
        if ((scene.flags()[i] & kEntityVisible) == 0) continue;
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
            expand2(pa.x, -pa.y); expand2(pb.x, -pb.y);
            expand2(c1.x, -c1.y); expand2(c2.x, -c2.y);
            paths << "M" << pa.x << "," << (-pa.y) << " C" << c1.x << "," << (-c1.y) << " "
                  << c2.x << "," << (-c2.y) << " " << pb.x << "," << (-pb.y) << " ";
            ++exportedCount;
        }
        paths << "\"/>\n";
    }

    // 2. Also project triangle mesh wireframe outlines (XY projection) when meshes are present!
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        const size_t tc = cm.indices.size() / 3;
        const size_t stride = std::max<size_t>(1, tc / 4000u);
        paths << " <path fill=\"none\" stroke=\"#444\" stroke-width=\"0.35\" d=\"";
        for (size_t t = 0; t < tc; t += stride) {
            const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
            const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
            const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
            const Vec3d wa = occ.world.transformPoint({a.x, a.y, a.z}) * sceneToMmScale;
            const Vec3d wb = occ.world.transformPoint({b.x, b.y, b.z}) * sceneToMmScale;
            const Vec3d wc = occ.world.transformPoint({c.x, c.y, c.z}) * sceneToMmScale;
            expand2(wa.x, -wa.y); expand2(wb.x, -wb.y); expand2(wc.x, -wc.y);
            paths << "M" << wa.x << "," << (-wa.y) << " L" << wb.x << "," << (-wb.y)
                  << " L" << wc.x << "," << (-wc.y) << " Z ";
            ++exportedCount;
        }
        paths << "\"/>\n";
    }

    if (exportedCount == 0) return false;
    const f64 pad = std::max(5.0, std::max(maxX - minX, maxY - minY) * 0.05);
    const f64 vx = minX - pad, vy = minY - pad;
    const f64 vw = std::max(1.0, (maxX - minX) + pad * 2.0);
    const f64 vh = std::max(1.0, (maxY - minY) + pad * 2.0);
    std::ostringstream svg;
    svg << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << vw << "mm\" height=\"" << vh
        << "mm\" viewBox=\"" << vx << " " << vy << " " << vw << " " << vh << "\">\n"
        << paths.str()
        << "</svg>\n";
    const std::string s = svg.str();
    outBytes.assign(s.begin(), s.end());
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
    f64 ellipseRatio = 1.0, ellipseP0 = 0.0, ellipseP1 = 2.0 * kPiD;
    std::vector<Vec2d> lwPts;
    std::vector<f64>   lwBulges;
    std::vector<Vec3d> splCtrl;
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
                const size_t ni = (i + 1) % n;
                SplineSegment s{};
                s.id = "e" + std::to_string(cage.nextId++);
                s.a = base + static_cast<u32>(i);
                s.b = base + static_cast<u32>(ni);
                const f64 bulge = (i < lwBulges.size()) ? lwBulges[i] : 0.0;
                if (std::abs(bulge) > 1e-6) {
                    // Exact DXF LWPOLYLINE bulge = tan(includedAngle / 4) -> cubic Bezier circular arc handles!
                    const Vec2d pa = lwPts[i], pb = lwPts[ni];
                    const Vec2d chord{pb.x - pa.x, pb.y - pa.y};
                    const f64 cLen = std::hypot(chord.x, chord.y);
                    if (cLen > 1e-6) {
                        const f64 theta = 4.0 * std::atan(bulge);
                        const f64 halfT = theta * 0.5;
                        const f64 sinH  = std::sin(halfT);
                        if (std::abs(sinH) > 1e-6) {
                            const f64 R = (cLen * 0.5) / std::abs(sinH);
                            const f64 hLen = (4.0 / 3.0) * R * std::tan(std::abs(theta) * 0.25);
                            const f64 chAng = std::atan2(chord.y, chord.x);
                            const f64 tAngA = chAng - halfT;
                            const f64 tAngB = chAng + halfT;
                            s.ha = {std::cos(tAngA) * hLen * mmToSceneScale, std::sin(tAngA) * hLen * mmToSceneScale, 0.0};
                            s.hb = {-std::cos(tAngB) * hLen * mmToSceneScale, -std::sin(tAngB) * hLen * mmToSceneScale, 0.0};
                        }
                    }
                }
                s.sequence = seq.id;
                seq.segments.push_back(static_cast<u32>(cage.segments.size()));
                cage.segments.push_back(std::move(s));
            }
            cage.sequences.push_back(std::move(seq));
        } else if (curEnt == "ELLIPSE" && length(p1) > 1e-6) {
            const Vec3d maj = p1;
            const Vec3d min{-maj.y * ellipseRatio, maj.x * ellipseRatio, 0.0};
            f64 t0 = ellipseP0, t1 = ellipseP1;
            if (t1 <= t0 + 1e-6) t1 += 2.0 * kPiD;
            const bool full = std::abs((t1 - t0) - 2.0 * kPiD) < 1e-3;
            const u32 segs = std::max(4u, static_cast<u32>(std::ceil((t1 - t0) / (kPiD * 0.5))));
            const f64 dt = (t1 - t0) / static_cast<f64>(segs);
            const f64 alpha = (4.0 / 3.0) * std::tan(dt * 0.25);
            const u32 base = static_cast<u32>(cage.vertices.size());
            const u32 vc = full ? segs : (segs + 1u);
            for (u32 i = 0; i < vc; ++i) {
                const f64 a = t0 + dt * i;
                const Vec3d pt = p0 + maj * std::cos(a) + min * std::sin(a);
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), pt * mmToSceneScale});
            }
            for (u32 i = 0; i < segs; ++i) {
                const f64 a0 = t0 + dt * i, a1 = t0 + dt * (i + 1u);
                const Vec3d d0 = maj * (-std::sin(a0)) + min * std::cos(a0);
                const Vec3d d1 = maj * (-std::sin(a1)) + min * std::cos(a1);
                SplineSegment s{};
                s.id = "e" + std::to_string(cage.nextId++);
                s.a  = base + i;
                s.b  = base + (full ? ((i + 1u) % segs) : (i + 1u));
                s.ha = d0 * (alpha * mmToSceneScale);
                s.hb = d1 * (-alpha * mmToSceneScale);
                cage.segments.push_back(std::move(s));
            }
        } else if (curEnt == "SPLINE" && splCtrl.size() >= 2) {
            // Convert DXF SPLINE control polygon into smooth Catmull-Rom / cubic Bezier segments
            const u32 base = static_cast<u32>(cage.vertices.size());
            SplineSequence seq{};
            seq.id = "q" + std::to_string(cage.sequences.size());
            seq.first = base;
            seq.closed = false;
            for (const Vec3d& cp : splCtrl) {
                cage.vertices.push_back({"v" + std::to_string(cage.nextId++), cp * mmToSceneScale});
            }
            const size_t n = splCtrl.size();
            for (size_t i = 0; i + 1 < n; ++i) {
                const Vec3d pm = (i > 0) ? splCtrl[i - 1] : splCtrl[i];
                const Vec3d pA = splCtrl[i];
                const Vec3d pB = splCtrl[i + 1];
                const Vec3d pn = (i + 2 < n) ? splCtrl[i + 2] : splCtrl[i + 1];
                SplineSegment s{};
                s.id = "e" + std::to_string(cage.nextId++);
                s.a  = base + static_cast<u32>(i);
                s.b  = base + static_cast<u32>(i + 1);
                s.ha = (pB - pm) * (mmToSceneScale / 6.0);
                s.hb = (pA - pn) * (mmToSceneScale / 6.0);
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
        ellipseRatio = 1.0; ellipseP0 = 0.0; ellipseP1 = 2.0 * kPiD;
        lwPts.clear(); lwBulges.clear(); splCtrl.clear(); lwClosed = false; haveX = false;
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
                else if (code == 20 && haveX) { lwPts.push_back({curX, v}); lwBulges.push_back(0.0); haveX = false; }
                else if (code == 42 && !lwBulges.empty()) { lwBulges.back() = v; }
            } else if (curEnt == "SPLINE") {
                if (code == 10) { splCtrl.push_back({v, 0.0, 0.0}); }
                else if (code == 20 && !splCtrl.empty()) { splCtrl.back().y = v; }
                else if (code == 30 && !splCtrl.empty()) { splCtrl.back().z = v; }
            } else if (curEnt == "ELLIPSE") {
                if (code == 10) p0.x = v; else if (code == 20) p0.y = v; else if (code == 30) p0.z = v;
                else if (code == 11) p1.x = v; else if (code == 21) p1.y = v; else if (code == 31) p1.z = v;
                else if (code == 40) ellipseRatio = std::clamp(v, 1e-4, 1e4);
                else if (code == 41) ellipseP0 = v;
                else if (code == 42) ellipseP1 = v;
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

bool exportSceneToDxfBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes, f64 sceneToMmScale) {
    outBytes.clear();
    std::ostringstream ss;
    ss << "0\nSECTION\n2\nHEADER\n9\n$INSUNITS\n70\n4\n0\nENDSEC\n"
       << "0\nSECTION\n2\nENTITIES\n";
    u32 emitted = 0;

    // 1. Export splines as cubic SPLINE or LINE entities in physical mm
    for (u32 i = 0; i < scene.count(); ++i) {
        if ((scene.flags()[i] & kEntityVisible) == 0) continue;
        const EntityId eid = scene.entityIds()[i];
        const auto* sd = scene.splineData(eid);
        if (!sd || sd->cage.segments.empty()) continue;
        const Mat4d& w = scene.worldTransforms()[i];
        for (const auto& seg : sd->cage.segments) {
            if (seg.a >= sd->cage.vertices.size() || seg.b >= sd->cage.vertices.size()) continue;
            const Vec3d pa = w.transformPoint(sd->cage.vertices[seg.a].pos) * sceneToMmScale;
            const Vec3d pb = w.transformPoint(sd->cage.vertices[seg.b].pos) * sceneToMmScale;
            const bool curved = (length(seg.ha) > 1e-6 || length(seg.hb) > 1e-6);
            if (!curved) {
                ss << "0\nLINE\n8\n0\n"
                   << "10\n" << pa.x << "\n20\n" << pa.y << "\n30\n" << pa.z << "\n"
                   << "11\n" << pb.x << "\n21\n" << pb.y << "\n31\n" << pb.z << "\n";
            } else {
                const Vec3d c1 = w.transformPoint(sd->cage.vertices[seg.a].pos + seg.ha) * sceneToMmScale;
                const Vec3d c2 = w.transformPoint(sd->cage.vertices[seg.b].pos + seg.hb) * sceneToMmScale;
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
    std::vector<Vec3f> pos;
    std::vector<u32> idx;
    collectExportableGeometry(scene, meshes, sceneToMmScale, pos, idx);
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const Vec3f& a = pos[idx[t + 0]];
        const Vec3f& b = pos[idx[t + 1]];
        const Vec3f& c = pos[idx[t + 2]];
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
                                std::vector<u8>& outBytes) {
    outBytes.clear();
    std::vector<u8> glb;
    if (!exportSceneToGlbBytes(scene, meshes, glb) || glb.size() < 20) return false;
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
            const std::string b64 = encodeBase64(std::span<const u8>(glb.data() + binHdr + 8, binLen));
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
    outBytes.clear();

    // 1. Primary path: Authentic standalone Frame WebGPU HTML Player (exact index.html:16362-16374 contract!)
    //    Embeds the actual index.html shell + chunked 192 KiB base64 binary HASH scene + referenced stock assets.
    std::vector<u8> hashBytes;
    if (hash::exportSceneToHash(scene, meshes, hashBytes, 1000.0, true, nullptr) && !hashBytes.empty()) {
        const std::filesystem::path tplCandidates[] = {
            std::filesystem::path("index.html"),
            std::filesystem::path("..") / "index.html",
            std::filesystem::path("..") / ".." / "index.html",
            std::filesystem::path("c:/Framge_gimini/index.html")
        };
        std::filesystem::path foundTpl;
        std::vector<u8> tplBytes;
        for (const auto& cand : tplCandidates) {
            if (std::filesystem::exists(cand) && readFileBytes(cand, tplBytes, nullptr) && tplBytes.size() > 65536) {
                foundTpl = cand;
                break;
            }
        }
        if (!foundTpl.empty()) {
            std::string source(reinterpret_cast<const char*>(tplBytes.data()), tplBytes.size());
            const size_t headOpen = source.find("<head");
            const size_t headGt   = (headOpen != std::string::npos) ? source.find('>', headOpen) : std::string::npos;
            const size_t headEnd  = (headGt != std::string::npos) ? source.find("</head>", headGt + 1) : std::string::npos;
            if (headGt != std::string::npos && headEnd != std::string::npos) {
                const size_t startAt = headGt + 1;
                const std::filesystem::path rootDir = foundTpl.parent_path();

                struct EmbeddedBlob {
                    std::string     path; // empty = null (primary HASH scene)
                    std::string     mime;
                    std::vector<u8> data;
                };
                std::vector<EmbeddedBlob> blobs;
                blobs.push_back({"", "application/x-frame-hash", std::move(hashBytes)});

                // Embed referenced stock assets (models/car.hash / models/human-*.hash) if used by scene
                bool needCar = false, needHuman = false;
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.kinds()[i] == EntityKind::StockAsset) {
                        if (const auto* sap = scene.stockAssetParams(scene.entityIds()[i])) {
                            if (sap->kind == "car") needCar = true;
                            else if (sap->kind == "human") needHuman = true;
                        }
                    }
                }
                auto tryEmbedAsset = [&](const std::string& relPath, const char* mimeType) {
                    std::vector<u8> ab;
                    if (readFileBytes(rootDir / relPath, ab, nullptr) && !ab.empty()) {
                        blobs.push_back({relPath, mimeType, std::move(ab)});
                    }
                };
                if (needCar) tryEmbedAsset("models/car.hash", "application/x-frame-hash");
                if (needHuman) {
                    for (const char* sex : {"male", "female"}) {
                        for (const char* pose : {"standing", "sitting", "walking"}) {
                            tryEmbedAsset(std::string("models/human-") + sex + "-1-" + pose + ".hash", "application/x-frame-hash");
                        }
                    }
                }

                // Escape scene name for JSON metadata
                auto escapeJsonStr = [](const std::string& s) {
                    std::string o;
                    o.reserve(s.size() + 8);
                    for (char c : s) {
                        if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back(c); }
                        else if (c == '<') o += "\\u003c";
                        else if (static_cast<u8>(c) >= 32u) o.push_back(c);
                    }
                    return o;
                };
                std::string sceneName = title.empty() ? "scene.hash" : (title + ".hash");
                std::ostringstream meta;
                meta << "{\"name\":\"" << escapeJsonStr(sceneName)
                     << "\",\"sourceURL\":\"https://frame.local/index.html\",\"links\":null,\"files\":[";
                for (size_t i = 0; i < blobs.size(); ++i) {
                    if (i > 0) meta << ",";
                    meta << "{\"path\":";
                    if (blobs[i].path.empty()) meta << "null";
                    else meta << "\"" << escapeJsonStr(blobs[i].path) << "\"";
                    meta << ",\"type\":\"" << blobs[i].mime << "\",\"size\":" << blobs[i].data.size() << "}";
                }
                meta << "]}";

                // Exact CSP + start() boot contract from index.html:16310-16374!
                static constexpr const char* kPolicy =
                    "default-src 'none'; script-src 'unsafe-inline' 'unsafe-eval' blob: data:; "
                    "style-src 'unsafe-inline' blob: data:; img-src blob: data:; font-src blob: data:; "
                    "media-src blob: data:; connect-src blob: data:; worker-src blob: data:; "
                    "frame-src blob: data:; base-uri 'none'; object-src 'none'; form-action 'none'";
                static constexpr const char* kBootJs =
                    "(function(){"
                    "const manifest=document.getElementById('frame-player-manifest'),info=JSON.parse(manifest.textContent),"
                    "parts=info.files.map(()=>[]),urls=new Map(),files=new Map(),base=new URL('.',location.href),original=new URL('.',info.sourceURL);"
                    "function key(value){const raw=String(value),url=new URL(raw,base);"
                    "for(const root of [base,original])if(url.origin===root.origin&&url.pathname.startsWith(root.pathname))return url.pathname.slice(root.pathname.length)+url.search;"
                    "throw Error('Resource is not embedded in this player: '+raw);}"
                    "for(const block of document.querySelectorAll('script[data-frame-player-bytes]')){"
                    "const index=Number(block.dataset.framePlayerBytes);"
                    "if(!Number.isInteger(index)||!parts[index])throw Error('Invalid embedded player resource');"
                    "const bytes=atob(block.textContent.trim()),part=new Uint8Array(bytes.length);"
                    "for(let i=0;i<bytes.length;i++)part[i]=bytes.charCodeAt(i);parts[index].push(part);block.remove();}"
                    "const blobs=info.files.map((row,i)=>{const blob=new Blob(parts[i],{type:row.type});parts[i]=null;"
                    "if(blob.size!==row.size)throw Error('Incomplete embedded player resource: '+(row.path||info.name));"
                    "if(row.path!==null)files.set(row.path,blob);return blob;});"
                    "const blob=value=>{const path=key(value),file=files.get(path);if(!file)throw Error('Resource is not embedded in this player: '+String(value));return file;};"
                    "const resource=value=>{const raw=String(value);if(/^(data:|blob:)/i.test(raw))return raw;"
                    "const path=key(raw);if(!urls.has(path))urls.set(path,URL.createObjectURL(blob(raw)));return urls.get(path);};"
                    "document.documentElement.setAttribute('data-frame-player','');"
                    "window.frameHTMLPlayer={scene:blobs[0],name:info.name,links:info.links,blob,resource};"
                    "manifest.remove();})();";

                std::ostringstream out;
                out << source.substr(0, startAt)
                    << "\n<meta charset=\"utf-8\">\n"
                    << "<meta name=\"frame-player\" content=\"1\">\n"
                    << "<meta http-equiv=\"Content-Security-Policy\" content=\"" << kPolicy << "\">\n"
                    << "<link rel=\"icon\" href=\"data:,\">\n"
                    << "\n<script id=\"frame-player-manifest\" type=\"application/json\">"
                    << meta.str() << "</script>\n";
                constexpr size_t kBlockBytes = 192u * 1024u;
                for (size_t bi = 0; bi < blobs.size(); ++bi) {
                    const auto& d = blobs[bi].data;
                    for (size_t off = 0; off < d.size(); off += kBlockBytes) {
                        const size_t len = std::min(kBlockBytes, d.size() - off);
                        out << "<script type=\"application/octet-stream\" data-frame-player-bytes=\"" << bi << "\">"
                            << encodeBase64(std::span<const u8>(d.data() + off, len))
                            << "</script>\n";
                    }
                }
                out << "<script>" << kBootJs << "</script>\n"
                    << source.substr(startAt);
                const std::string s = out.str();
                outBytes.assign(s.begin(), s.end());
                return !outBytes.empty();
            }
        }
    }

    // 2. Lightweight fallback (only if index.html template is unavailable)
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);
    std::vector<Vec3f> allV;
    std::vector<u32>   allI;
    std::vector<u32>   triCols;
    Vec3f mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
    for (const auto& occ : occs) {
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& cm = meshes[occ.meshIndex];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        const u32 base = static_cast<u32>(allV.size());
        const bool flip = (occ.world.determinant3x3() < 0.0);
        for (const Vec3f& p : cm.positions) {
            const Vec3d wp = occ.world.transformPoint({p.x, p.y, p.z});
            const Vec3f wf{static_cast<f32>(wp.x), static_cast<f32>(wp.y), static_cast<f32>(wp.z)};
            mn = {std::min(mn.x, wf.x), std::min(mn.y, wf.y), std::min(mn.z, wf.z)};
            mx = {std::max(mx.x, wf.x), std::max(mx.y, wf.y), std::max(mx.z, wf.z)};
            allV.push_back(wf);
        }
        const size_t tc = cm.indices.size() / 3;
        const size_t stride = std::max<size_t>(1, tc / 8000u);
        for (size_t t = 0; t < tc; t += stride) {
            allI.push_back(base + cm.indices[t * 3 + 0]);
            allI.push_back(base + cm.indices[t * 3 + (flip ? 2 : 1)]);
            allI.push_back(base + cm.indices[t * 3 + (flip ? 1 : 2)]);
            triCols.push_back(occ.colorRgba8);
        }
    }
    if (allV.empty() || allI.size() < 3) return false;

    const Vec3f ctr{(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f};
    const f32 rad = std::max(0.1f, std::hypot(mx.x - mn.x, std::hypot(mx.y - mn.y, mx.z - mn.z)) * 0.5f);
    std::ostringstream html;
    html << "<!doctype html><html><head><meta charset=\"utf-8\"><title>" << title << "</title>"
         << "<style>html,body,canvas{margin:0;width:100%;height:100%;overflow:hidden;background:#101216;display:block}</style>"
         << "</head><body><canvas id=\"c\"></canvas><script>\n"
         << "const V=[";
    for (size_t i = 0; i < allV.size(); ++i) {
        if (i > 0) html << ",";
        html << (allV[i].x - ctr.x) << "," << (allV[i].y - ctr.y) << "," << (allV[i].z - ctr.z);
    }
    html << "];\nconst I=[";
    for (size_t i = 0; i < allI.size(); ++i) {
        if (i > 0) html << ",";
        html << allI[i];
    }
    html << "];\nconst C=[";
    for (size_t i = 0; i < triCols.size(); ++i) {
        if (i > 0) html << ",";
        html << (triCols[i] & 0xFFFFFFu);
    }
    html << "];\nconst R=" << rad << ";\n"
         << "const cv=document.getElementById('c'),g=cv.getContext('2d');let yaw=0.6,pit=0.4,dist=R*2.8,drag=0,lx=0,ly=0;\n"
         << "cv.onpointerdown=e=>{drag=1;lx=e.clientX;ly=e.clientY};window.onpointerup=()=>drag=0;\n"
         << "window.onpointermove=e=>{if(!drag)return;yaw-=(e.clientX-lx)*0.008;pit=Math.max(-1.5,Math.min(1.5,pit+(e.clientY-ly)*0.008));lx=e.clientX;ly=e.clientY;draw()};\n"
         << "cv.onwheel=e=>{dist=Math.max(R*0.4,dist*(e.deltaY>0?1.12:0.89));draw()};\n"
         << "function draw(){const w=cv.width=innerWidth,h=cv.height=innerHeight;g.fillStyle='#101216';g.fillRect(0,0,w,h);\n"
         << "const cy=Math.cos(yaw),sy=Math.sin(yaw),cp=Math.cos(pit),sp=Math.sin(pit),f=Math.min(w,h)*0.95;\n"
         << "const P=new Float32Array(V.length);for(let i=0;i<V.length;i+=3){const x=V[i],y=V[i+1],z=V[i+2];\n"
         << "const x1=x*cy-z*sy,z1=x*sy+z*cy,y2=y*cp-z1*sp,z2=y*sp+z1*cp+dist;P[i]=w*0.5+x1*f/Math.max(0.05,z2);P[i+1]=h*0.5-y2*f/Math.max(0.05,z2);P[i+2]=z2;}\n"
         << "const ord=[];for(let t=0;t<I.length;t+=3){const a=I[t]*3,b=I[t+1]*3,c=I[t+2]*3;if(P[a+2]>0.05&&P[b+2]>0.05&&P[c+2]>0.05)ord.push([t,(P[a+2]+P[b+2]+P[c+2])/3]);}\n"
         << "ord.sort((a,b)=>b[1]-a[1]);for(const o of ord){const t=o[0],a=I[t]*3,b=I[t+1]*3,c=I[t+2]*3;\n"
         << "const ux=V[b]-V[a],uy=V[b+1]-V[a+1],uz=V[b+2]-V[a+2],vx=V[c]-V[a],vy=V[c+1]-V[a+1],vz=V[c+2]-V[a+2];\n"
         << "let nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx;const nl=Math.hypot(nx,ny,nz)||1;nx/=nl;ny/=nl;nz/=nl;\n"
         << "const l=0.32+0.68*Math.max(0,nx*0.4+ny*0.8+nz*0.44);const col=C[t/3]|0;\n"
         << "const r=Math.min(255,((col&255)*l)|0),gr=Math.min(255,(((col>>8)&255)*l)|0),bl=Math.min(255,(((col>>16)&255)*l)|0);\n"
         << "g.fillStyle='rgb('+r+','+gr+','+bl+')';g.beginPath();g.moveTo(P[a],P[a+1]);g.lineTo(P[b],P[b+1]);g.lineTo(P[c],P[c+1]);g.closePath();g.fill();}}\n"
         << "window.onresize=draw;draw();</script></body></html>\n";
    const std::string s = html.str();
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
        if (!exportSceneToGltfJsonBytes(scene, meshes, out)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".html" || ext == ".htm") {
        if (!exportSceneToHtmlPlayerBytes(scene, meshes, out, path.stem().string())) return false;
        return writeFileBytes(path, out, outError);
    }
    if (outError) *outError = "Unsupported export format: " + ext;
    return false;
}

} // namespace frame::io

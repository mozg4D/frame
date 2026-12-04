#include "io/extra_io.hpp"

#include "core/utf8_path.hpp"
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
        if (outError) *outError = "Cannot open file: " + pathToUtf8(path);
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
        if (outError) *outError = "Cannot write file: " + pathToUtf8(path);
        return false;
    }
    if (!data.empty()) f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return f.good();
}

u16 readU16LE(const u8* p) { u16 v; std::memcpy(&v, p, 2); return v; }
u32 readU32LE(const u8* p) { u32 v; std::memcpy(&v, p, 4); return v; }
u16 readU16BE(const u8* p) { return static_cast<u16>((static_cast<u16>(p[0]) << 8) | static_cast<u16>(p[1])); }
u32 readU32BE(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8)  |  static_cast<u32>(p[3]);
}
u64 readU64BE(const u8* p) {
    return (static_cast<u64>(readU32BE(p)) << 32) | static_cast<u64>(readU32BE(p + 4));
}
f32 readF32BE(const u8* p) { const u32 u = readU32BE(p); f32 f = 0.0f; std::memcpy(&f, &u, 4); return f; }
f64 readF64BE(const u8* p) { const u64 u = readU64BE(p); f64 d = 0.0;  std::memcpy(&d, &u, 8); return d; }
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

    bool isBinary = false;
    bool isBigEndian = false;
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
            if (fmt == "binary_little_endian") { isBinary = true; isBigEndian = false; }
            else if (fmt == "binary_big_endian") { isBinary = true; isBigEndian = true; }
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

    if (!isBinary) {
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
            if (t == "float" || t == "float32") {
                if (isBigEndian) outV = readF32BE(p);
                else { f32 v; std::memcpy(&v, p, 4); outV = v; }
            } else if (t == "double" || t == "float64") {
                if (isBigEndian) outV = readF64BE(p);
                else { f64 v; std::memcpy(&v, p, 8); outV = v; }
            } else if (t == "uchar" || t == "uint8") {
                outV = *p;
            } else if (t == "char" || t == "int8") {
                outV = static_cast<i8>(*p);
            } else if (t == "ushort" || t == "uint16") {
                outV = isBigEndian ? readU16BE(p) : readU16LE(p);
            } else if (t == "short" || t == "int16") {
                const u16 u = isBigEndian ? readU16BE(p) : readU16LE(p);
                outV = static_cast<i16>(u);
            } else if (t == "uint" || t == "uint32") {
                outV = isBigEndian ? readU32BE(p) : readU32LE(p);
            } else {
                const u32 u = isBigEndian ? readU32BE(p) : readU32LE(p);
                outV = static_cast<i32>(u);
            }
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
// 2. VTK (Legacy ASCII & BINARY POLYDATA Import, VTK 3.0..5.1 OFFSETS/CONNECTIVITY!)
// =============================================================================

bool importVtkBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    CanonicalMesh cm{};

    auto readLineAt = [&](size_t& off, std::string& outLine) -> bool {
        if (off >= bytes.size()) return false;
        size_t nl = off;
        while (nl < bytes.size() && bytes[nl] != '\n') ++nl;
        outLine.assign(reinterpret_cast<const char*>(bytes.data() + off), nl - off);
        if (!outLine.empty() && outLine.back() == '\r') outLine.pop_back();
        off = (nl < bytes.size()) ? (nl + 1) : bytes.size();
        return true;
    };
    auto trimCopy = [](std::string s) {
        size_t a = 0; while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
        size_t b = s.size(); while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
        return s.substr(a, b - a);
    };
    auto emitPoly = [&](const std::vector<u32>& ids, bool isStrip) {
        const u32 vc = static_cast<u32>(cm.positions.size());
        const size_t k = ids.size();
        if (!isStrip) {
            for (size_t j = 1; j + 1 < k; ++j) {
                if (ids[0] < vc && ids[j] < vc && ids[j + 1] < vc) {
                    cm.indices.push_back(ids[0]); cm.indices.push_back(ids[j]); cm.indices.push_back(ids[j + 1]);
                }
            }
        } else {
            for (size_t j = 0; j + 2 < k; ++j) {
                const u32 a = ids[j], b = ids[(j & 1) ? j + 2 : j + 1], c = ids[(j & 1) ? j + 1 : j + 2];
                if (a < vc && b < vc && c < vc) {
                    cm.indices.push_back(a); cm.indices.push_back(b); cm.indices.push_back(c);
                }
            }
        }
    };

    // Inspect legacy VTK 4-line header to detect ASCII vs BINARY
    size_t hdrOff = 0;
    std::string l0, l1, l2;
    bool isBinary = false;
    if (readLineAt(hdrOff, l0) && readLineAt(hdrOff, l1) && readLineAt(hdrOff, l2)) {
        const std::string fmt = trimCopy(l2);
        if (fmt == "BINARY") isBinary = true;
    }

    if (isBinary) {
        size_t off = hdrOff;
        auto readBeInt = [&](std::string_view dt, size_t& p, u64& outV) -> bool {
            std::string lt(dt);
            for (char& c : lt) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (lt == "vtktypeint64" || lt == "long" || lt == "unsigned_long" || lt == "int64" || lt == "uint64") {
                if (p + 8 > bytes.size()) return false;
                outV = readU64BE(bytes.data() + p); p += 8; return true;
            }
            if (lt == "short" || lt == "unsigned_short" || lt == "int16" || lt == "uint16") {
                if (p + 2 > bytes.size()) return false;
                outV = readU16BE(bytes.data() + p); p += 2; return true;
            }
            if (lt == "char" || lt == "unsigned_char" || lt == "int8" || lt == "uint8") {
                if (p + 1 > bytes.size()) return false;
                outV = bytes[p++]; return true;
            }
            if (p + 4 > bytes.size()) return false;
            outV = readU32BE(bytes.data() + p); p += 4; return true;
        };
        auto skipLeadingNewlines = [&](size_t& p) {
            while (p < bytes.size() && (bytes[p] == '\n' || bytes[p] == '\r')) ++p;
        };

        std::string line;
        while (off < bytes.size()) {
            skipLeadingNewlines(off);
            if (!readLineAt(off, line)) break;
            std::istringstream ls(line);
            std::string kw;
            if (!(ls >> kw)) continue;
            if (kw == "POINTS") {
                u32 n = 0; std::string dtype;
                if (!(ls >> n >> dtype)) break;
                for (char& c : dtype) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                const bool isDouble = (dtype == "double" || dtype == "float64");
                const size_t stride = isDouble ? 8u : 4u;
                if (off + static_cast<size_t>(n) * 3u * stride > bytes.size()) break;
                cm.positions.resize(n);
                for (u32 i = 0; i < n; ++i) {
                    const f64 x = isDouble ? readF64BE(bytes.data() + off)              : static_cast<f64>(readF32BE(bytes.data() + off));
                    const f64 y = isDouble ? readF64BE(bytes.data() + off + stride)     : static_cast<f64>(readF32BE(bytes.data() + off + stride));
                    const f64 z = isDouble ? readF64BE(bytes.data() + off + stride * 2) : static_cast<f64>(readF32BE(bytes.data() + off + stride * 2));
                    off += stride * 3u;
                    cm.positions[i] = {static_cast<f32>(x * mmToSceneScale), static_cast<f32>(y * mmToSceneScale), static_cast<f32>(z * mmToSceneScale)};
                }
            } else if (kw == "POLYGONS" || kw == "TRIANGLE_STRIPS") {
                const bool isStrip = (kw == "TRIANGLE_STRIPS");
                u32 count = 0, totalInts = 0;
                if (!(ls >> count >> totalInts)) break;
                // Check for VTK 5.1 OFFSETS / CONNECTIVITY encoding vs VTK <= 4.2 flat big-endian int32 stream
                const size_t savedOff = off;
                std::string peekLine;
                if (readLineAt(off, peekLine)) {
                    std::istringstream ps(peekLine);
                    std::string subKw, offType;
                    if ((ps >> subKw >> offType) && subKw == "OFFSETS") {
                        // VTK 5.1: count is number of offset entries (numCells + 1), totalInts is connectivity count
                        std::vector<u64> offsets(count);
                        bool ok = true;
                        for (u32 i = 0; i < count; ++i) {
                            if (!readBeInt(offType, off, offsets[i])) { ok = false; break; }
                        }
                        skipLeadingNewlines(off);
                        std::string connLine;
                        std::string connKw, connType;
                        if (ok && readLineAt(off, connLine)) {
                            std::istringstream cs(connLine);
                            if ((cs >> connKw >> connType) && connKw == "CONNECTIVITY") {
                                std::vector<u32> conn(totalInts);
                                for (u32 i = 0; i < totalInts; ++i) {
                                    u64 v = 0;
                                    if (!readBeInt(connType, off, v)) { ok = false; break; }
                                    conn[i] = static_cast<u32>(v);
                                }
                                if (ok && offsets.size() >= 2) {
                                    for (size_t c = 0; c + 1 < offsets.size(); ++c) {
                                        const u64 a = offsets[c], b = offsets[c + 1];
                                        if (b > a && b <= conn.size()) {
                                            std::vector<u32> ids(conn.begin() + static_cast<ptrdiff_t>(a),
                                                                 conn.begin() + static_cast<ptrdiff_t>(b));
                                            emitPoly(ids, isStrip);
                                        }
                                    }
                                }
                            }
                        }
                        continue;
                    }
                }
                // VTK <= 4.2 binary POLYGONS: `totalInts` big-endian int32s
                off = savedOff;
                if (off + static_cast<size_t>(totalInts) * 4u > bytes.size()) break;
                size_t endOff = off + static_cast<size_t>(totalInts) * 4u;
                for (u32 p = 0; p < count && off + 4 <= endOff; ++p) {
                    const u32 k = readU32BE(bytes.data() + off); off += 4;
                    if (off + static_cast<size_t>(k) * 4u > endOff) break;
                    std::vector<u32> ids(k);
                    for (u32 j = 0; j < k; ++j) { ids[j] = readU32BE(bytes.data() + off); off += 4; }
                    emitPoly(ids, isStrip);
                }
                off = endOff;
            }
        }
    } else {
        std::istringstream ss(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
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
                const auto posAfter = ss.tellg();
                std::string peekTok;
                if ((ss >> peekTok) && peekTok == "OFFSETS") {
                    std::string offType; ss >> offType;
                    std::vector<u64> offsets(count);
                    for (u32 i = 0; i < count; ++i) ss >> offsets[i];
                    std::string connKw, connType;
                    if ((ss >> connKw >> connType) && connKw == "CONNECTIVITY") {
                        std::vector<u32> conn(totalInts);
                        for (u32 i = 0; i < totalInts; ++i) ss >> conn[i];
                        for (size_t c = 0; c + 1 < offsets.size(); ++c) {
                            const u64 a = offsets[c], b = offsets[c + 1];
                            if (b > a && b <= conn.size()) {
                                std::vector<u32> ids(conn.begin() + static_cast<ptrdiff_t>(a),
                                                     conn.begin() + static_cast<ptrdiff_t>(b));
                                emitPoly(ids, isStrip);
                            }
                        }
                    }
                } else {
                    ss.clear();
                    ss.seekg(posAfter);
                    for (u32 p = 0; p < count; ++p) {
                        u32 k = 0;
                        if (!(ss >> k)) break;
                        std::vector<u32> ids(k);
                        for (u32 j = 0; j < k; ++j) ss >> ids[j];
                        emitPoly(ids, isStrip);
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
// 3. 3MF (ZIP Central Directory + Streamed Data Descriptors + <build>/<components> + Production Ext!)
// =============================================================================

namespace {

struct ThreeMfAffine {
    // 3MF row-major 3x4 affine: [x' y' z'] = [x y z 1] * M
    f64 m[12] = {1,0,0, 0,1,0, 0,0,1, 0,0,0};
    Vec3d transformPoint(Vec3d p) const {
        return {
            p.x * m[0] + p.y * m[3] + p.z * m[6] + m[9],
            p.x * m[1] + p.y * m[4] + p.z * m[7] + m[10],
            p.x * m[2] + p.y * m[5] + p.z * m[8] + m[11]
        };
    }
    f64 det3x3() const {
        return m[0] * (m[4] * m[8] - m[5] * m[7])
             - m[1] * (m[3] * m[8] - m[5] * m[6])
             + m[2] * (m[3] * m[7] - m[4] * m[6]);
    }
    // Row-vector composition: (p * A) * B
    static ThreeMfAffine mul(const ThreeMfAffine& a, const ThreeMfAffine& b) {
        ThreeMfAffine r{};
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                r.m[row * 3 + col] = a.m[row * 3 + 0] * b.m[0 * 3 + col]
                                   + a.m[row * 3 + 1] * b.m[1 * 3 + col]
                                   + a.m[row * 3 + 2] * b.m[2 * 3 + col];
            }
        }
        r.m[9]  = a.m[9] * b.m[0] + a.m[10] * b.m[3] + a.m[11] * b.m[6] + b.m[9];
        r.m[10] = a.m[9] * b.m[1] + a.m[10] * b.m[4] + a.m[11] * b.m[7] + b.m[10];
        r.m[11] = a.m[9] * b.m[2] + a.m[10] * b.m[5] + a.m[11] * b.m[8] + b.m[11];
        return r;
    }
};

ThreeMfAffine parse3mfTransform(const std::string& s) {
    ThreeMfAffine t{};
    if (s.empty()) return t;
    f64 vals[12]{};
    int n = 0;
    const char* p = s.c_str();
    while (*p && n < 12) {
        while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
        if (!*p) break;
        char* end = nullptr;
        const f64 v = std::strtod(p, &end);
        if (end == p || !std::isfinite(v)) break;
        vals[n++] = v;
        p = end;
    }
    if (n == 12) {
        for (int i = 0; i < 12; ++i) t.m[i] = vals[i];
    }
    return t;
}

std::string normalizeZipPath(std::string p) {
    for (char& c : p) {
        if (c == '\\') c = '/';
        else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    return p;
}

} // namespace

bool import3mfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};

    // Extract ZIP entries using the authoritative Central Directory (supports streamed Data Descriptors where local compSz == 0!)
    std::unordered_map<std::string, std::string> zipTextFiles;
    auto extractEntry = [&](const std::string& rawName, u16 method, u32 compSz, size_t localOff) {
        if (localOff + 30 > bytes.size() || readU32LE(bytes.data() + localOff) != 0x04034B50u) return;
        const u16 lNameLen = readU16LE(bytes.data() + localOff + 26);
        const u16 lExtLen  = readU16LE(bytes.data() + localOff + 28);
        const size_t dataStart = localOff + 30 + lNameLen + lExtLen;
        if (dataStart > bytes.size()) return;
        const std::string norm = normalizeZipPath(rawName);
        if (!norm.ends_with(".model") && !norm.ends_with(".rels")) return;
        const size_t avail = std::min<size_t>(compSz, bytes.size() - dataStart);
        if (method == 0u) {
            zipTextFiles[norm] = std::string(reinterpret_cast<const char*>(bytes.data() + dataStart), avail);
        } else if (method == 8u) {
            std::vector<u8> dec;
            if (rawDeflateDecompress(bytes.subspan(dataStart, avail), dec)) {
                zipTextFiles[norm] = std::string(reinterpret_cast<const char*>(dec.data()), dec.size());
            }
        }
    };

    bool usedCentralDir = false;
    if (bytes.size() >= 22) {
        const size_t minSearch = (bytes.size() > 65558) ? (bytes.size() - 65558) : 0;
        for (size_t i = bytes.size() - 22; ; --i) {
            if (readU32LE(bytes.data() + i) == 0x06054B50u) {
                const u16 cdEntries = readU16LE(bytes.data() + i + 10);
                const u32 cdSize    = readU32LE(bytes.data() + i + 12);
                const u32 cdOffset  = readU32LE(bytes.data() + i + 16);
                if (cdOffset <= bytes.size() && static_cast<size_t>(cdOffset) + cdSize <= bytes.size()) {
                    size_t at = cdOffset;
                    for (u32 e = 0; e < cdEntries && at + 46 <= bytes.size(); ++e) {
                        if (readU32LE(bytes.data() + at) != 0x02014B50u) break;
                        const u16 method  = readU16LE(bytes.data() + at + 10);
                        const u32 compSz  = readU32LE(bytes.data() + at + 20);
                        const u16 nameLen = readU16LE(bytes.data() + at + 28);
                        const u16 extLen  = readU16LE(bytes.data() + at + 30);
                        const u16 cmtLen  = readU16LE(bytes.data() + at + 32);
                        const u32 locOff  = readU32LE(bytes.data() + at + 42);
                        if (at + 46 + nameLen > bytes.size()) break;
                        std::string ename(reinterpret_cast<const char*>(bytes.data() + at + 46), nameLen);
                        extractEntry(ename, method, compSz, locOff);
                        at += 46 + nameLen + extLen + cmtLen;
                    }
                    usedCentralDir = true;
                    break;
                }
            }
            if (i == minSearch) break;
        }
    }
    if (!usedCentralDir) {
        // Fallback local header scan if EOCD missing
        size_t at = 0;
        while (at + 30 <= bytes.size()) {
            if (readU32LE(bytes.data() + at) != 0x04034B50u) { ++at; continue; }
            const u16 method  = readU16LE(bytes.data() + at + 8);
            const u32 compSz  = readU32LE(bytes.data() + at + 18);
            const u16 nameLen = readU16LE(bytes.data() + at + 26);
            const u16 extLen  = readU16LE(bytes.data() + at + 28);
            const size_t dataStart = at + 30 + nameLen + extLen;
            if (dataStart > bytes.size()) break;
            std::string ename(reinterpret_cast<const char*>(bytes.data() + at + 30), nameLen);
            extractEntry(ename, method, compSz, at);
            at = dataStart + (compSz > 0 ? std::min<size_t>(compSz, bytes.size() - dataStart) : 1);
        }
    }

    // Resolve root .model path from _rels/.rels (3MF Core Specification), fallback to 3d/3dmodel.model or first .model
    std::string rootModelPath;
    if (auto it = zipTextFiles.find("_rels/.rels"); it != zipTextFiles.end()) {
        const std::string& rels = it->second;
        size_t rp = 0;
        while (rp < rels.size()) {
            size_t lt = rels.find('<', rp); if (lt == std::string::npos) break;
            size_t gt = rels.find('>', lt); if (gt == std::string::npos) break;
            std::string_view tag(rels.data() + lt + 1, gt - lt - 1);
            rp = gt + 1;
            if (tag.starts_with("Relationship") || tag.starts_with("relationship")) {
                std::string type, target;
                extractXmlAttr(tag, "Type", type);
                extractXmlAttr(tag, "Target", target);
                if (target.empty()) extractXmlAttr(tag, "target", target);
                std::string normT = normalizeZipPath(target);
                if (normT.ends_with(".model") && zipTextFiles.contains(normT)) {
                    rootModelPath = normT;
                    if (type.find("3dmodel") != std::string::npos) break;
                }
            }
        }
    }
    if (rootModelPath.empty()) {
        if (zipTextFiles.contains("3d/3dmodel.model")) rootModelPath = "3d/3dmodel.model";
        else {
            for (const auto& [k, v] : zipTextFiles) {
                if (k.ends_with(".model")) { rootModelPath = k; break; }
            }
        }
    }
    if (rootModelPath.empty() || !zipTextFiles.contains(rootModelPath)) {
        if (outError) *outError = "3MF archive missing valid 3D model XML";
        return false;
    }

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

    struct ThreeMfCompRef {
        std::string   objectId;
        std::string   partPath; // Optional Production Extension p:path
        ThreeMfAffine transform{};
    };
    struct ThreeMfObjDef {
        std::string                 id;
        std::string                 name;
        i32                         matIdx = -1;
        std::vector<Vec3d>          rawVertsZUp;
        std::vector<u32>            indices;
        std::vector<ThreeMfCompRef> components;
    };
    struct ThreeMfDoc {
        f64                                          unitToMm = 1.0;
        std::vector<std::string>                     objOrder;
        std::unordered_map<std::string, ThreeMfObjDef> objects;
        std::vector<ThreeMfCompRef>                  buildItems;
    };

    std::vector<u32> baseColors;
    std::vector<std::string> baseNames;
    std::unordered_map<std::string, ThreeMfDoc> docs;

    auto parseModelDoc = [&](const std::string& pathKey, const std::string& xml) -> ThreeMfDoc {
        ThreeMfDoc doc{};
        if (size_t mp = xml.find("<model"); mp != std::string::npos) {
            size_t me = xml.find('>', mp);
            std::string uStr;
            if (me != std::string::npos && extractXmlAttr(std::string_view(xml).substr(mp, me - mp), "unit", uStr)) {
                if (uStr == "meter") doc.unitToMm = 1000.0;
                else if (uStr == "centimeter") doc.unitToMm = 10.0;
                else if (uStr == "inch") doc.unitToMm = 25.4;
                else if (uStr == "foot") doc.unitToMm = 304.8;
                else if (uStr == "micron") doc.unitToMm = 0.001;
            }
        }
        ThreeMfObjDef* curObj = nullptr;
        bool inBuild = false;
        size_t pos = 0;
        while (pos < xml.size()) {
            size_t lt = xml.find('<', pos); if (lt == std::string::npos) break;
            size_t gt = xml.find('>', lt); if (gt == std::string::npos) break;
            std::string_view tag(xml.data() + lt + 1, gt - lt - 1);
            pos = gt + 1;
            // Strip optional namespace prefix on element name (e.g. m:object)
            std::string_view elName = tag;
            size_t sp = 0;
            while (sp < elName.size() && !std::isspace(static_cast<unsigned char>(elName[sp])) && elName[sp] != '/') ++sp;
            elName = elName.substr(0, sp);
            if (size_t col = elName.find(':'); col != std::string_view::npos && !elName.starts_with("/")) {
                elName = elName.substr(col + 1);
            }

            if (elName == "base") {
                std::string col, bn;
                extractXmlAttr(tag, "displaycolor", col);
                extractXmlAttr(tag, "name", bn);
                baseColors.push_back(parseHexColor(col));
                baseNames.push_back(bn.empty() ? ("3MF_Mat_" + std::to_string(baseColors.size())) : bn);
            } else if (elName == "object") {
                ThreeMfObjDef obj{};
                extractXmlAttr(tag, "id", obj.id);
                if (obj.id.empty()) obj.id = std::to_string(doc.objOrder.size() + 1);
                extractXmlAttr(tag, "name", obj.name);
                std::string pidx;
                if (extractXmlAttr(tag, "pindex", pidx)) obj.matIdx = std::atoi(pidx.c_str());
                doc.objOrder.push_back(obj.id);
                doc.objects[obj.id] = std::move(obj);
                curObj = &doc.objects[doc.objOrder.back()];
            } else if (elName == "/object") {
                curObj = nullptr;
            } else if (elName == "vertex") {
                if (!curObj) {
                    const std::string fid = "auto_0";
                    doc.objOrder.push_back(fid);
                    doc.objects[fid] = ThreeMfObjDef{fid, name.empty() ? "3MF_Model" : name, -1, {}, {}, {}};
                    curObj = &doc.objects[fid];
                }
                curObj->rawVertsZUp.push_back({
                    extractXmlDouble(tag, "x"),
                    extractXmlDouble(tag, "y"),
                    extractXmlDouble(tag, "z")
                });
            } else if (elName == "triangle" && curObj) {
                const u32 v1 = static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v1"))));
                const u32 v2 = static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v2"))));
                const u32 v3 = static_cast<u32>(std::max<i64>(0, std::llround(extractXmlDouble(tag, "v3"))));
                if (v1 < curObj->rawVertsZUp.size() && v2 < curObj->rawVertsZUp.size() && v3 < curObj->rawVertsZUp.size()) {
                    curObj->indices.push_back(v1); curObj->indices.push_back(v2); curObj->indices.push_back(v3);
                }
            } else if (elName == "component" && curObj) {
                ThreeMfCompRef cr{};
                extractXmlAttr(tag, "objectid", cr.objectId);
                std::string pth, tf;
                if (!extractXmlAttr(tag, "p:path", pth)) extractXmlAttr(tag, "path", pth);
                if (!pth.empty()) cr.partPath = normalizeZipPath(pth);
                if (extractXmlAttr(tag, "transform", tf)) cr.transform = parse3mfTransform(tf);
                if (!cr.objectId.empty()) curObj->components.push_back(std::move(cr));
            } else if (elName == "build") {
                inBuild = true;
            } else if (elName == "/build") {
                inBuild = false;
            } else if (elName == "item" && inBuild) {
                ThreeMfCompRef itm{};
                extractXmlAttr(tag, "objectid", itm.objectId);
                std::string pth, tf;
                if (!extractXmlAttr(tag, "p:path", pth)) extractXmlAttr(tag, "path", pth);
                if (!pth.empty()) itm.partPath = normalizeZipPath(pth);
                if (extractXmlAttr(tag, "transform", tf)) itm.transform = parse3mfTransform(tf);
                if (!itm.objectId.empty()) doc.buildItems.push_back(std::move(itm));
            }
        }
        (void)pathKey;
        return doc;
    };

    for (const auto& [pathKey, xmlStr] : zipTextFiles) {
        if (pathKey.ends_with(".model")) {
            docs[pathKey] = parseModelDoc(pathKey, xmlStr);
        }
    }

    struct ThreeMfPart {
        std::string   name;
        i32           matIdx = -1;
        CanonicalMesh mesh;
    };
    std::vector<ThreeMfPart> validParts;
    const f64 rootSc = docs[rootModelPath].unitToMm * mmToSceneScale;

    auto emitObjectInstance = [&](auto& self,
                                  const std::string& docKey,
                                  const std::string& objId,
                                  const ThreeMfAffine& xf,
                                  const std::string& inheritedName,
                                  int depth) -> void {
        if (depth > 16) return;
        auto dit = docs.find(docKey);
        if (dit == docs.end()) return;
        auto oit = dit->second.objects.find(objId);
        if (oit == dit->second.objects.end()) return;
        const ThreeMfObjDef& obj = oit->second;
        const std::string effName = !obj.name.empty() ? obj.name
                                  : (!inheritedName.empty() ? inheritedName : ("Part_" + std::to_string(validParts.size() + 1)));
        const f64 sc = dit->second.unitToMm * mmToSceneScale;

        if (!obj.rawVertsZUp.empty() && obj.indices.size() >= 3) {
            ThreeMfPart pt{};
            pt.name   = effName;
            pt.matIdx = obj.matIdx;
            pt.mesh.positions.reserve(obj.rawVertsZUp.size());
            for (const Vec3d& rv : obj.rawVertsZUp) {
                const Vec3d tv = xf.transformPoint(rv);
                // 3MF Z-up -> Frame Y-up: (x, z, -y)
                pt.mesh.positions.push_back({
                    static_cast<f32>(tv.x * sc),
                    static_cast<f32>(tv.z * sc),
                    static_cast<f32>(-tv.y * sc)
                });
            }
            const bool flipWinding = (xf.det3x3() < 0.0);
            pt.mesh.indices.reserve(obj.indices.size());
            for (size_t t = 0; t + 2 < obj.indices.size(); t += 3) {
                pt.mesh.indices.push_back(obj.indices[t + 0]);
                pt.mesh.indices.push_back(obj.indices[t + (flipWinding ? 2 : 1)]);
                pt.mesh.indices.push_back(obj.indices[t + (flipWinding ? 1 : 2)]);
            }
            validParts.push_back(std::move(pt));
        }
        for (const auto& cr : obj.components) {
            const std::string nextDoc = cr.partPath.empty() ? docKey : cr.partPath;
            const ThreeMfAffine combined = ThreeMfAffine::mul(cr.transform, xf);
            self(self, nextDoc, cr.objectId, combined, effName, depth + 1);
        }
    };

    const ThreeMfDoc& rootDoc = docs[rootModelPath];
    if (!rootDoc.buildItems.empty()) {
        for (const auto& itm : rootDoc.buildItems) {
            const std::string targetDoc = itm.partPath.empty() ? rootModelPath : itm.partPath;
            emitObjectInstance(emitObjectInstance, targetDoc, itm.objectId, itm.transform, "", 0);
        }
    }
    if (validParts.empty()) {
        // Fallback: emit all mesh objects directly if <build> was omitted or referenced missing IDs
        for (const auto& oid : rootDoc.objOrder) {
            emitObjectInstance(emitObjectInstance, rootModelPath, oid, ThreeMfAffine{}, "", 0);
        }
    }
    (void)rootSc;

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

    struct SvgPart {
        std::string    name;
        SplineCageData cage;
    };
    std::vector<SvgPart> parts;

    // Canonical Web SVG physical unit & viewBox mapping (index.html:42255-42276, BUG-P026):
    // CSS px = 25.4/96 mm; SVG imports as editable XZ contours in Top orientation in millimetres.
    constexpr f64 kPxToMm = 25.4 / 96.0;
    auto parseCssLength = [&](std::string_view raw, f64 pctRef, bool& ok) -> f64 {
        ok = false;
        size_t p = 0;
        while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
        if (p >= raw.size()) return 0.0;
        char* end = nullptr;
        const f64 val = std::strtod(raw.data() + p, &end);
        if (end == raw.data() + p || !std::isfinite(val)) return 0.0;
        size_t u = static_cast<size_t>(end - raw.data());
        while (u < raw.size() && std::isspace(static_cast<unsigned char>(raw[u]))) ++u;
        size_t uEnd = raw.size();
        while (uEnd > u && std::isspace(static_cast<unsigned char>(raw[uEnd - 1]))) --uEnd;
        std::string unit(raw.substr(u, uEnd - u));
        for (char& c : unit) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        ok = true;
        if (unit.empty() || unit == "px") return val * kPxToMm;
        if (unit == "mm") return val;
        if (unit == "cm") return val * 10.0;
        if (unit == "in") return val * 25.4;
        if (unit == "pt") return val * (25.4 / 72.0);
        if (unit == "pc") return val * (25.4 / 6.0);
        if (unit == "q")  return val * 0.25;
        if (unit == "%")  return val * pctRef * 0.01;
        ok = false;
        return 0.0;
    };

    // Parse root <svg> width, height, viewBox, preserveAspectRatio to build user-unit -> mm affine matrix.
    SvgMat2D rootMmMap{kPxToMm, 0.0, 0.0, kPxToMm, 0.0, 0.0};
    f64 vpUserW = 300.0, vpUserH = 150.0;
    {
        size_t sp = 0;
        while (sp < xml.size()) {
            size_t lt = xml.find('<', sp);
            if (lt == std::string_view::npos) break;
            size_t gt = xml.find('>', lt);
            if (gt == std::string_view::npos) break;
            std::string_view t = xml.substr(lt + 1, gt - lt - 1);
            sp = gt + 1;
            if (t.starts_with("svg") && (t.size() == 3 || std::isspace(static_cast<unsigned char>(t[3])) || t[3] == '/')) {
                bool hasVb = false;
                f64 vb[4] = {0.0, 0.0, 0.0, 0.0};
                std::string vbStr;
                if (extractXmlAttr(t, "viewBox", vbStr)) {
                    size_t k = 0;
                    int cnt = 0;
                    while (k < vbStr.size() && cnt < 4) {
                        while (k < vbStr.size() && (std::isspace(static_cast<unsigned char>(vbStr[k])) || vbStr[k] == ',')) ++k;
                        if (k >= vbStr.size()) break;
                        char* end = nullptr;
                        const f64 v = std::strtod(vbStr.data() + k, &end);
                        if (end == vbStr.data() + k || !std::isfinite(v)) break;
                        vb[cnt++] = v;
                        k = static_cast<size_t>(end - vbStr.data());
                    }
                    if (cnt == 4 && vb[2] > 0.0 && vb[3] > 0.0) hasVb = true;
                }
                std::string wStr, hStr;
                bool okW = false, okH = false;
                f64 widthMm  = hasVb ? (vb[2] * kPxToMm) : (300.0 * kPxToMm);
                f64 heightMm = hasVb ? (vb[3] * kPxToMm) : (150.0 * kPxToMm);
                if (extractXmlAttr(t, "width", wStr)) {
                    const f64 v = parseCssLength(wStr, 0.0, okW);
                    if (okW && v > 0.0) widthMm = v;
                }
                if (extractXmlAttr(t, "height", hStr)) {
                    const f64 v = parseCssLength(hStr, 0.0, okH);
                    if (okH && v > 0.0) heightMm = v;
                }
                vpUserW = hasVb ? vb[2] : (widthMm / kPxToMm);
                vpUserH = hasVb ? vb[3] : (heightMm / kPxToMm);
                if (hasVb) {
                    f64 sx = widthMm / vb[2];
                    f64 sy = heightMm / vb[3];
                    f64 tx = 0.0, ty = 0.0;
                    std::string par;
                    extractXmlAttr(t, "preserveAspectRatio", par);
                    if (par.find("none") == std::string::npos) {
                        const f64 s = std::min(sx, sy);
                        sx = sy = s;
                        f64 ax = 0.5, ay = 0.5;
                        if (par.find("xMin") != std::string::npos) ax = 0.0;
                        else if (par.find("xMax") != std::string::npos) ax = 1.0;
                        if (par.find("YMin") != std::string::npos) ay = 0.0;
                        else if (par.find("YMax") != std::string::npos) ay = 1.0;
                        tx = (widthMm - vb[2] * sx) * ax;
                        ty = (heightMm - vb[3] * sy) * ay;
                    }
                    rootMmMap = SvgMat2D{sx, 0.0, 0.0, sy, tx - vb[0] * sx, ty - vb[1] * sy};
                }
                break;
            }
        }
    }

    auto extractShapeLen = [&](std::string_view tag, std::string_view attr, int axis, f64 fallback = 0.0) -> f64 {
        std::string raw;
        if (!extractXmlAttr(tag, attr, raw)) return fallback;
        // Convert CSS length into user-space units (px-equivalent before rootMmMap):
        const f64 pctRef = (axis == 2) ? (std::hypot(vpUserW, vpUserH) / std::sqrt(2.0))
                                       : ((axis == 1) ? vpUserH : vpUserW);
        size_t p = 0;
        while (p < raw.size() && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
        if (p >= raw.size()) return fallback;
        char* end = nullptr;
        const f64 val = std::strtod(raw.data() + p, &end);
        if (end == raw.data() + p || !std::isfinite(val)) return fallback;
        size_t u = static_cast<size_t>(end - raw.data());
        while (u < raw.size() && std::isspace(static_cast<unsigned char>(raw[u]))) ++u;
        size_t uEnd = raw.size();
        while (uEnd > u && std::isspace(static_cast<unsigned char>(raw[uEnd - 1]))) --uEnd;
        std::string unit(raw.substr(u, uEnd - u));
        for (char& c : unit) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (unit.empty() || unit == "px") return val;
        if (unit == "%") return val * pctRef * 0.01;
        bool ok = false;
        const f64 mm = parseCssLength(raw, 0.0, ok);
        return ok ? (mm / kPxToMm) : val;
    };

    std::vector<SvgMat2D> xformStack(1, rootMmMap);
    // Map SVG 2D mm coordinates (x right, y down) into Frame's Top (XZ) plane: (x, 0, -y) (index.html:42258 & 42276).
    auto toWorld = [&](Vec2d p, const SvgMat2D& m) -> Vec3d {
        const Vec2d q = m.apply(p);
        return {q.x * mmToSceneScale, 0.0, -q.y * mmToSceneScale};
    };

    auto parsePathD = [&](SplineCageData& cage, std::string_view d, const SvgMat2D& xf) {
        auto addSeg = [&](u32 va, u32 vb, Vec3d ha, Vec3d hb, SplineSequence& seq) {
            SplineSegment s{};
            s.id = "e" + std::to_string(cage.nextId++);
            s.a = va; s.b = vb; s.ha = ha; s.hb = hb; s.sequence = seq.id;
            seq.segments.push_back(static_cast<u32>(cage.segments.size()));
            cage.segments.push_back(std::move(s));
        };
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

        auto tagIs = [&](std::string_view kw) -> bool {
            return tag.starts_with(kw) &&
                   (tag.size() == kw.size() || std::isspace(static_cast<unsigned char>(tag[kw.size()])) || tag[kw.size()] == '/');
        };
        auto emitShapeD = [&](std::string_view dStr, std::string_view fallbackPrefix) {
            SplineCageData elemCage{};
            elemCage.version = 4;
            parsePathD(elemCage, dStr, localXf);
            if (!elemCage.vertices.empty()) {
                std::string elemId;
                extractXmlAttr(tag, "id", elemId);
                if (elemId.empty()) elemId = std::string(fallbackPrefix) + "_" + std::to_string(parts.size() + 1);
                parts.push_back({std::move(elemId), std::move(elemCage)});
            }
        };

        if (tagIs("path")) {
            std::string d;
            if (extractXmlAttr(tag, "d", d)) emitShapeD(d, "Path");
        } else if (tagIs("rect")) {
            const f64 x = extractShapeLen(tag, "x", 0), y = extractShapeLen(tag, "y", 1);
            const f64 w = extractShapeLen(tag, "width", 0), h = extractShapeLen(tag, "height", 1);
            if (w > 0 && h > 0) {
                std::ostringstream ds;
                ds << "M" << x << "," << y << " L" << (x + w) << "," << y << " L" << (x + w) << "," << (y + h) << " L" << x << "," << (y + h) << " Z";
                emitShapeD(ds.str(), "Rect");
            }
        } else if (tagIs("circle") || tagIs("ellipse")) {
            const f64 cx = extractShapeLen(tag, "cx", 0), cy = extractShapeLen(tag, "cy", 1);
            const f64 rx = tagIs("circle") ? extractShapeLen(tag, "r", 2) : extractShapeLen(tag, "rx", 0);
            const f64 ry = tagIs("circle") ? rx : extractShapeLen(tag, "ry", 1);
            if (rx > 0 && ry > 0) {
                const f64 kx = rx * 0.55228475, ky = ry * 0.55228475;
                std::ostringstream ds;
                ds << "M" << (cx + rx) << "," << cy
                   << " C" << (cx + rx) << "," << (cy + ky) << " " << (cx + kx) << "," << (cy + ry) << " " << cx << "," << (cy + ry)
                   << " C" << (cx - kx) << "," << (cy + ry) << " " << (cx - rx) << "," << (cy + ky) << " " << (cx - rx) << "," << cy
                   << " C" << (cx - rx) << "," << (cy - ky) << " " << (cx - kx) << "," << (cy - ry) << " " << cx << "," << (cy - ry)
                   << " C" << (cx + kx) << "," << (cy - ry) << " " << (cx + rx) << "," << (cy - ky) << " " << (cx + rx) << "," << cy << " Z";
                emitShapeD(ds.str(), tagIs("circle") ? "Circle" : "Ellipse");
            }
        } else if (tagIs("line")) {
            const f64 x1 = extractShapeLen(tag, "x1", 0), y1 = extractShapeLen(tag, "y1", 1);
            const f64 x2 = extractShapeLen(tag, "x2", 0), y2 = extractShapeLen(tag, "y2", 1);
            std::ostringstream ds;
            ds << "M" << x1 << "," << y1 << " L" << x2 << "," << y2;
            emitShapeD(ds.str(), "Line");
        } else if (tagIs("polygon") || tagIs("polyline")) {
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
                    if (tagIs("polygon")) ds << " Z";
                    emitShapeD(ds.str(), tagIs("polygon") ? "Polygon" : "Polyline");
                }
            }
        }
    }

    if (parts.empty()) {
        if (outError) *outError = "SVG contained no supported contours";
        return false;
    }

    if (!merge) scene.clear();

    Aabb3f totalBounds{};
    if (parts.size() == 1) {
        EntityCreateDesc desc{};
        desc.name            = !name.empty() ? name : parts[0].name;
        desc.kind            = EntityKind::Spline;
        desc.splineData.cage = std::move(parts[0].cage);
        desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
        const EntityId eid   = merge ? scene.createEntityWithUndo(desc, "Import SVG") : scene.createEntity(desc);
        totalBounds          = spline_edit::computeCageAabb(scene.splineData(eid)->cage);
        outResult.importedEntities = 1;
        outResult.rootEntities     = {eid};
    } else {
        EntityCreateDesc gd{};
        gd.name = name.empty() ? "SVG" : name;
        gd.kind = EntityKind::Group;
        const EntityId parentGroup = merge ? scene.createEntityWithUndo(gd, "Import SVG") : scene.createEntity(gd);
        outResult.rootEntities     = {parentGroup};
        outResult.importedEntities = 1;
        for (auto& pt : parts) {
            EntityCreateDesc desc{};
            desc.name            = pt.name;
            desc.kind            = EntityKind::Spline;
            desc.parent          = parentGroup;
            desc.splineData.cage = std::move(pt.cage);
            desc.localSphere     = spline_edit::computeCageSphere(desc.splineData.cage);
            const EntityId eid   = scene.createEntity(desc);
            const Aabb3f b       = spline_edit::computeCageAabb(scene.splineData(eid)->cage);
            totalBounds.expand(b.min);
            totalBounds.expand(b.max);
            ++outResult.importedEntities;
        }
    }
    scene.evaluateHierarchy(jobs);
    outResult.worldBounds = totalBounds;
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
// 5. DXF (ASCII & Binary R12/R13+ LINE, LWPOLYLINE, POLYLINE/VERTEX/SEQEND,
//    SPLINE ctrl+fit, CIRCLE, ARC, ELLIPSE, HATCH, 3DFACE, SOLID, BLOCKS/INSERT!)
// =============================================================================

namespace {

struct DxfPair {
    int         code = 0;
    std::string str;
    f64         num  = 0.0;
    bool        isNum = false;
};

bool isDxfStringCode(int c) {
    if (c >= 0 && c <= 9) return true;
    if (c == 100 || c == 102 || c == 105 || c == 999) return true;
    if (c >= 300 && c <= 309) return true;
    if (c >= 320 && c <= 369) return true;
    if (c >= 390 && c <= 399) return true;
    if (c >= 410 && c <= 419) return true;
    if (c >= 430 && c <= 439) return true;
    if (c >= 470 && c <= 479) return true;
    if (c == 480 || c == 481) return true;
    if (c >= 1000 && c <= 1009) return true;
    return false;
}

bool isDxfDoubleCode(int c) {
    return (c >= 10 && c <= 59) || (c >= 110 && c <= 149) || (c >= 210 && c <= 239) ||
           (c >= 460 && c <= 469) || (c >= 1010 && c <= 1059);
}

bool isDxfInt16Code(int c) {
    return (c >= 60 && c <= 79) || (c >= 170 && c <= 179) || (c >= 270 && c <= 289) ||
           (c >= 370 && c <= 389) || (c >= 400 && c <= 409) || (c >= 1060 && c <= 1070);
}

bool isDxfInt32Code(int c) {
    return (c >= 90 && c <= 99) || (c >= 420 && c <= 429) || (c >= 440 && c <= 459) || c == 1071;
}

bool isDxfInt64Code(int c) {
    return (c >= 160 && c <= 169);
}

bool isDxfBoolCode(int c) {
    return (c >= 290 && c <= 299);
}

bool isDxfBinaryChunkCode(int c) {
    return (c >= 310 && c <= 319) || c == 1004;
}

void tokenizeDxf(std::span<const u8> bytes, std::vector<DxfPair>& outPairs) {
    outPairs.clear();
    constexpr std::string_view kBinSig = "AutoCAD Binary DXF";
    if (bytes.size() > 24 &&
        std::memcmp(bytes.data(), kBinSig.data(), kBinSig.size()) == 0) {
        // Skip 22-byte header "AutoCAD Binary DXF\r\n\x1a\0"
        size_t off = 22;
        if (bytes[21] != 0) {
            while (off < bytes.size() && bytes[off] != 0) ++off;
            if (off < bytes.size()) ++off;
        }
        // Auto-detect R12 (1-byte group codes, 0xFF escape -> u16) vs R13+ (2-byte LE group codes)
        const bool isTwoByteCode = (off + 2 <= bytes.size() && bytes[off] == 0 && bytes[off + 1] == 0);
        while (off < bytes.size()) {
            int code = 0;
            if (isTwoByteCode) {
                if (off + 2 > bytes.size()) break;
                code = static_cast<i16>(readU16LE(bytes.data() + off));
                off += 2;
            } else {
                const u8 b = bytes[off++];
                if (b == 0xFFu) {
                    if (off + 2 > bytes.size()) break;
                    code = static_cast<i16>(readU16LE(bytes.data() + off));
                    off += 2;
                } else {
                    code = static_cast<int>(b);
                }
            }
            DxfPair p{};
            p.code = code;
            if (isDxfStringCode(code)) {
                size_t end = off;
                while (end < bytes.size() && bytes[end] != 0) ++end;
                p.str.assign(reinterpret_cast<const char*>(bytes.data() + off), end - off);
                off = (end < bytes.size()) ? (end + 1) : bytes.size();
            } else if (isDxfDoubleCode(code)) {
                if (off + 8 > bytes.size()) break;
                f64 d = 0.0;
                std::memcpy(&d, bytes.data() + off, 8);
                off += 8;
                p.num = std::isfinite(d) ? d : 0.0;
                p.isNum = true;
            } else if (isDxfInt16Code(code)) {
                if (off + 2 > bytes.size()) break;
                p.num = static_cast<f64>(static_cast<i16>(readU16LE(bytes.data() + off)));
                off += 2;
                p.isNum = true;
            } else if (isDxfInt32Code(code)) {
                if (off + 4 > bytes.size()) break;
                p.num = static_cast<f64>(static_cast<i32>(readU32LE(bytes.data() + off)));
                off += 4;
                p.isNum = true;
            } else if (isDxfInt64Code(code)) {
                if (off + 8 > bytes.size()) break;
                i64 v = 0;
                std::memcpy(&v, bytes.data() + off, 8);
                off += 8;
                p.num = static_cast<f64>(v);
                p.isNum = true;
            } else if (isDxfBoolCode(code)) {
                if (off + 1 > bytes.size()) break;
                p.num = static_cast<f64>(bytes[off++]);
                p.isNum = true;
            } else if (isDxfBinaryChunkCode(code)) {
                if (off + 1 > bytes.size()) break;
                const u8 len = bytes[off++];
                off = std::min(bytes.size(), off + static_cast<size_t>(len));
            } else {
                // Unknown code fallback: treat as null-terminated string
                size_t end = off;
                while (end < bytes.size() && bytes[end] != 0) ++end;
                p.str.assign(reinterpret_cast<const char*>(bytes.data() + off), end - off);
                off = (end < bytes.size()) ? (end + 1) : bytes.size();
            }
            outPairs.push_back(std::move(p));
            if (code == 0 && outPairs.back().str == "EOF") break;
        }
        return;
    }

    // ASCII DXF
    std::string_view sv(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    size_t pos = 0;
    auto readLine = [&](std::string& out) -> bool {
        if (pos >= sv.size()) return false;
        size_t nl = sv.find('\n', pos);
        if (nl == std::string_view::npos) nl = sv.size();
        out.assign(sv.substr(pos, nl - pos));
        if (!out.empty() && out.back() == '\r') out.pop_back();
        pos = (nl < sv.size()) ? (nl + 1) : sv.size();
        return true;
    };
    auto trim = [](std::string& s) {
        size_t a = 0; while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
        size_t b = s.size(); while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
        if (a > 0 || b < s.size()) s = s.substr(a, b - a);
    };
    std::string cLine, vLine;
    while (readLine(cLine) && readLine(vLine)) {
        trim(cLine);
        if (cLine.empty()) continue;
        DxfPair p{};
        p.code = std::atoi(cLine.c_str());
        trim(vLine);
        p.str = vLine;
        if (!isDxfStringCode(p.code)) {
            char* end = nullptr;
            const f64 d = std::strtod(vLine.c_str(), &end);
            if (end != vLine.c_str() && std::isfinite(d)) {
                p.num = d;
                p.isNum = true;
            }
        }
        outPairs.push_back(std::move(p));
    }
}

} // namespace

bool importDxfBytes(std::span<const u8> bytes, const std::string& name, SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                    bool merge, f64 mmToSceneScale, std::string* outError) {
    outResult = MeshImportResult{};
    std::vector<DxfPair> pairs;
    tokenizeDxf(bytes, pairs);
    if (pairs.empty()) {
        if (outError) *outError = "DXF contained no supported geometry";
        return false;
    }

    // Parse BLOCKS section & ENTITIES section ranges
    struct DxfBlock {
        Vec3d  basePt{};
        size_t startIdx = 0;
        size_t endIdx   = 0;
    };
    std::unordered_map<std::string, DxfBlock> blocks;
    size_t entStart = 0, entEnd = 0;

    {
        std::string curSec;
        bool inBlock = false;
        std::string blkName;
        DxfBlock curBlk{};
        for (size_t i = 0; i < pairs.size(); ++i) {
            const auto& pr = pairs[i];
            if (pr.code == 0 && pr.str == "SECTION") {
                curSec.clear();
                if (i + 1 < pairs.size() && pairs[i + 1].code == 2) {
                    curSec = pairs[i + 1].str;
                    if (curSec == "ENTITIES") entStart = i + 2;
                }
                continue;
            }
            if (pr.code == 0 && pr.str == "ENDSEC") {
                if (curSec == "ENTITIES" && entEnd == 0) entEnd = i;
                inBlock = false;
                curSec.clear();
                continue;
            }
            if (curSec == "BLOCKS") {
                if (pr.code == 0 && pr.str == "BLOCK") {
                    inBlock = true;
                    blkName.clear();
                    curBlk = DxfBlock{};
                    curBlk.startIdx = i + 1;
                } else if (pr.code == 0 && pr.str == "ENDBLK") {
                    if (inBlock && !blkName.empty()) {
                        curBlk.endIdx = i;
                        blocks[blkName] = curBlk;
                    }
                    inBlock = false;
                } else if (inBlock) {
                    // Header properties of BLOCK before its first child entity
                    bool beforeFirstChild = (curBlk.startIdx <= i);
                    for (size_t k = curBlk.startIdx; k < i; ++k) {
                        if (pairs[k].code == 0) { beforeFirstChild = false; break; }
                    }
                    if (beforeFirstChild) {
                        if (pr.code == 2 && blkName.empty()) blkName = pr.str;
                        else if (pr.code == 10) curBlk.basePt.x = pr.num;
                        else if (pr.code == 20) curBlk.basePt.y = pr.num;
                        else if (pr.code == 30) curBlk.basePt.z = pr.num;
                    }
                }
            }
        }
        if (entStart > 0 && entEnd == 0) entEnd = pairs.size();
    }

    SplineCageData cage{};
    cage.version = 4;
    CanonicalMesh faceMesh{};

    auto addLineSeg = [&](Vec3d a, Vec3d b, const Mat4d& xf) {
        const Vec3d wa = xf.transformPoint(a) * mmToSceneScale;
        const Vec3d wb = xf.transformPoint(b) * mmToSceneScale;
        const u32 va = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({"v" + std::to_string(cage.nextId++), wa});
        const u32 vb = static_cast<u32>(cage.vertices.size());
        cage.vertices.push_back({"v" + std::to_string(cage.nextId++), wb});
        SplineSegment s{};
        s.id = "e" + std::to_string(cage.nextId++);
        s.a = va; s.b = vb;
        cage.segments.push_back(std::move(s));
    };

    auto addPolyline2D = [&](const std::vector<Vec3d>& pts, const std::vector<f64>& bulges, bool closed, const Mat4d& xf) {
        if (pts.size() < 2) return;
        const u32 base = static_cast<u32>(cage.vertices.size());
        SplineSequence seq{};
        seq.id = "q" + std::to_string(cage.sequences.size());
        seq.first = base;
        seq.closed = closed;
        for (const auto& pt : pts) {
            cage.vertices.push_back({"v" + std::to_string(cage.nextId++), xf.transformPoint(pt) * mmToSceneScale});
        }
        const size_t n = pts.size();
        const size_t segN = closed ? n : (n - 1);
        for (size_t i = 0; i < segN; ++i) {
            const size_t ni = (i + 1) % n;
            SplineSegment s{};
            s.id = "e" + std::to_string(cage.nextId++);
            s.a = base + static_cast<u32>(i);
            s.b = base + static_cast<u32>(ni);
            const f64 bulge = (i < bulges.size()) ? bulges[i] : 0.0;
            if (std::abs(bulge) > 1e-6) {
                const Vec3d pa = pts[i], pb = pts[ni];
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
                        s.ha = xf.transformVector({std::cos(tAngA) * hLen, std::sin(tAngA) * hLen, 0.0}) * mmToSceneScale;
                        s.hb = xf.transformVector({-std::cos(tAngB) * hLen, -std::sin(tAngB) * hLen, 0.0}) * mmToSceneScale;
                    }
                }
            }
            s.sequence = seq.id;
            seq.segments.push_back(static_cast<u32>(cage.segments.size()));
            cage.segments.push_back(std::move(s));
        }
        cage.sequences.push_back(std::move(seq));
    };

    auto addCircleOrArc = [&](Vec3d center, f64 radius, f64 deg0, f64 deg1, bool full, const Mat4d& xf) {
        if (radius <= 1e-6) return;
        if (!full && deg1 <= deg0) deg1 += 360.0;
        const u32 segs = full ? 16u : 12u;
        const u32 base = static_cast<u32>(cage.vertices.size());
        for (u32 i = 0; i <= (full ? segs - 1 : segs); ++i) {
            const f64 ang = (deg0 + (deg1 - deg0) * static_cast<f64>(i) / static_cast<f64>(segs)) * (kPiD / 180.0);
            const Vec3d pt{center.x + radius * std::cos(ang), center.y + radius * std::sin(ang), center.z};
            cage.vertices.push_back({"v" + std::to_string(cage.nextId++), xf.transformPoint(pt) * mmToSceneScale});
        }
        for (u32 i = 0; i < segs; ++i) {
            SplineSegment s{};
            s.id = "e" + std::to_string(cage.nextId++);
            s.a = base + i;
            s.b = base + (full ? ((i + 1) % segs) : (i + 1));
            cage.segments.push_back(std::move(s));
        }
    };

    auto addQuadOrTriFace = [&](Vec3d a, Vec3d b, Vec3d c, Vec3d d, bool has4th, const Mat4d& xf) {
        const u32 base = static_cast<u32>(faceMesh.positions.size());
        auto pushP = [&](Vec3d v) {
            const Vec3d w = xf.transformPoint(v) * mmToSceneScale;
            faceMesh.positions.push_back({static_cast<f32>(w.x), static_cast<f32>(w.y), static_cast<f32>(w.z)});
        };
        pushP(a); pushP(b); pushP(c);
        faceMesh.indices.push_back(base); faceMesh.indices.push_back(base + 1); faceMesh.indices.push_back(base + 2);
        if (has4th && length(d - c) > 1e-6 && length(d - a) > 1e-6) {
            pushP(d);
            faceMesh.indices.push_back(base); faceMesh.indices.push_back(base + 2); faceMesh.indices.push_back(base + 3);
        }
    };

    auto processRange = [&](auto& self, size_t rStart, size_t rEnd, const Mat4d& xf, int depth) -> void {
        if (depth > 8 || rStart >= rEnd) return;

        size_t i = rStart;
        // Skip to first entity marker (code 0)
        while (i < rEnd && pairs[i].code != 0) ++i;

        while (i < rEnd) {
            if (pairs[i].code != 0) { ++i; continue; }
            const std::string ent = pairs[i].str;
            size_t next = i + 1;
            while (next < rEnd && pairs[next].code != 0) ++next;

            if (ent == "LINE") {
                Vec3d p0{}, p1{};
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 10) p0.x = v; else if (c == 20) p0.y = v; else if (c == 30) p0.z = v;
                    else if (c == 11) p1.x = v; else if (c == 21) p1.y = v; else if (c == 31) p1.z = v;
                }
                addLineSeg(p0, p1, xf);
            } else if (ent == "LWPOLYLINE") {
                std::vector<Vec3d> pts;
                std::vector<f64> bulges;
                bool closed = false;
                f64 elev = 0.0, curX = 0.0;
                bool haveX = false;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 70) closed = (static_cast<int>(v) & 1) != 0;
                    else if (c == 38) elev = v;
                    else if (c == 10) { curX = v; haveX = true; }
                    else if (c == 20 && haveX) { pts.push_back({curX, v, elev}); bulges.push_back(0.0); haveX = false; }
                    else if (c == 42 && !bulges.empty()) bulges.back() = v;
                }
                for (auto& pt : pts) pt.z = elev;
                addPolyline2D(pts, bulges, closed, xf);
            } else if (ent == "POLYLINE") {
                int polyFlags = 0;
                f64 elev = 0.0;
                for (size_t k = i + 1; k < next; ++k) {
                    if (pairs[k].code == 70) polyFlags = static_cast<int>(pairs[k].num);
                    else if (pairs[k].code == 30) elev = pairs[k].num;
                }
                const bool closed = (polyFlags & 1) != 0;
                const bool isPolyface = (polyFlags & 64) != 0;
                std::vector<Vec3d> vPts;
                std::vector<f64>   vBulges;
                std::vector<std::array<int, 4>> pfFaces;
                size_t cur = next;
                while (cur < rEnd) {
                    if (pairs[cur].code != 0) { ++cur; continue; }
                    const std::string sub = pairs[cur].str;
                    size_t subNext = cur + 1;
                    while (subNext < rEnd && pairs[subNext].code != 0) ++subNext;
                    if (sub == "SEQEND") { next = subNext; break; }
                    if (sub == "VERTEX") {
                        Vec3d vp{0, 0, elev};
                        f64 bulge = 0.0;
                        int vflags = 0;
                        std::array<int, 4> fidx{0, 0, 0, 0};
                        for (size_t k = cur + 1; k < subNext; ++k) {
                            const int c = pairs[k].code; const f64 v = pairs[k].num;
                            if (c == 10) vp.x = v; else if (c == 20) vp.y = v; else if (c == 30) vp.z = v;
                            else if (c == 42) bulge = v;
                            else if (c == 70) vflags = static_cast<int>(v);
                            else if (c == 71) fidx[0] = static_cast<int>(v);
                            else if (c == 72) fidx[1] = static_cast<int>(v);
                            else if (c == 73) fidx[2] = static_cast<int>(v);
                            else if (c == 74) fidx[3] = static_cast<int>(v);
                        }
                        if (isPolyface && (vflags & 128) != 0 && (vflags & 64) == 0) {
                            pfFaces.push_back(fidx);
                        } else {
                            vPts.push_back(vp);
                            vBulges.push_back(bulge);
                        }
                    } else {
                        next = cur;
                        break;
                    }
                    cur = subNext;
                    next = cur;
                }
                if (isPolyface && !pfFaces.empty() && !vPts.empty()) {
                    for (const auto& f : pfFaces) {
                        std::vector<Vec3d> fp;
                        for (int idx : f) {
                            const int aIdx = std::abs(idx);
                            if (aIdx >= 1 && static_cast<size_t>(aIdx) <= vPts.size()) fp.push_back(vPts[static_cast<size_t>(aIdx - 1)]);
                        }
                        if (fp.size() >= 3) addQuadOrTriFace(fp[0], fp[1], fp[2], fp.size() >= 4 ? fp[3] : fp[2], fp.size() >= 4, xf);
                    }
                } else if (vPts.size() >= 2) {
                    addPolyline2D(vPts, vBulges, closed, xf);
                }
            } else if (ent == "CIRCLE" || ent == "ARC") {
                Vec3d center{}; f64 radius = 0.0, aStart = 0.0, aEnd = 360.0;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 10) center.x = v; else if (c == 20) center.y = v; else if (c == 30) center.z = v;
                    else if (c == 40) radius = v; else if (c == 50) aStart = v; else if (c == 51) aEnd = v;
                }
                addCircleOrArc(center, radius, ent == "CIRCLE" ? 0.0 : aStart, ent == "CIRCLE" ? 360.0 : aEnd, ent == "CIRCLE", xf);
            } else if (ent == "ELLIPSE") {
                Vec3d p0{}, p1{}; f64 ratio = 1.0, ep0 = 0.0, ep1 = 2.0 * kPiD;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 10) p0.x = v; else if (c == 20) p0.y = v; else if (c == 30) p0.z = v;
                    else if (c == 11) p1.x = v; else if (c == 21) p1.y = v; else if (c == 31) p1.z = v;
                    else if (c == 40) ratio = std::clamp(v, 1e-4, 1e4);
                    else if (c == 41) ep0 = v; else if (c == 42) ep1 = v;
                }
                if (length(p1) > 1e-6) {
                    const Vec3d maj = p1;
                    const Vec3d min{-maj.y * ratio, maj.x * ratio, 0.0};
                    if (ep1 <= ep0 + 1e-6) ep1 += 2.0 * kPiD;
                    const bool full = std::abs((ep1 - ep0) - 2.0 * kPiD) < 1e-3;
                    const u32 segs = std::max(4u, static_cast<u32>(std::ceil((ep1 - ep0) / (kPiD * 0.5))));
                    const f64 dt = (ep1 - ep0) / static_cast<f64>(segs);
                    const f64 alpha = (4.0 / 3.0) * std::tan(dt * 0.25);
                    const u32 base = static_cast<u32>(cage.vertices.size());
                    const u32 vc = full ? segs : (segs + 1u);
                    for (u32 sIdx = 0; sIdx < vc; ++sIdx) {
                        const f64 a = ep0 + dt * sIdx;
                        const Vec3d pt = p0 + maj * std::cos(a) + min * std::sin(a);
                        cage.vertices.push_back({"v" + std::to_string(cage.nextId++), xf.transformPoint(pt) * mmToSceneScale});
                    }
                    for (u32 sIdx = 0; sIdx < segs; ++sIdx) {
                        const f64 a0 = ep0 + dt * sIdx, a1 = ep0 + dt * (sIdx + 1u);
                        const Vec3d d0 = maj * (-std::sin(a0)) + min * std::cos(a0);
                        const Vec3d d1 = maj * (-std::sin(a1)) + min * std::cos(a1);
                        SplineSegment s{};
                        s.id = "e" + std::to_string(cage.nextId++);
                        s.a  = base + sIdx;
                        s.b  = base + (full ? ((sIdx + 1u) % segs) : (sIdx + 1u));
                        s.ha = xf.transformVector(d0 * alpha) * mmToSceneScale;
                        s.hb = xf.transformVector(d1 * (-alpha)) * mmToSceneScale;
                        cage.segments.push_back(std::move(s));
                    }
                }
            } else if (ent == "SPLINE") {
                std::vector<Vec3d> ctrlPts, fitPts;
                bool closed = false;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 70) closed = (static_cast<int>(v) & 1) != 0;
                    else if (c == 10) ctrlPts.push_back({v, 0.0, 0.0});
                    else if (c == 20 && !ctrlPts.empty()) ctrlPts.back().y = v;
                    else if (c == 30 && !ctrlPts.empty()) ctrlPts.back().z = v;
                    else if (c == 11) fitPts.push_back({v, 0.0, 0.0});
                    else if (c == 21 && !fitPts.empty()) fitPts.back().y = v;
                    else if (c == 31 && !fitPts.empty()) fitPts.back().z = v;
                }
                const auto& pts = ctrlPts.size() >= 2 ? ctrlPts : fitPts;
                if (pts.size() >= 2) {
                    const u32 base = static_cast<u32>(cage.vertices.size());
                    SplineSequence seq{};
                    seq.id = "q" + std::to_string(cage.sequences.size());
                    seq.first = base;
                    seq.closed = closed;
                    for (const Vec3d& cp : pts) {
                        cage.vertices.push_back({"v" + std::to_string(cage.nextId++), xf.transformPoint(cp) * mmToSceneScale});
                    }
                    const size_t n = pts.size();
                    const size_t segN = closed ? n : (n - 1);
                    for (size_t sIdx = 0; sIdx < segN; ++sIdx) {
                        const size_t ni = (sIdx + 1) % n;
                        const Vec3d pm = (sIdx > 0) ? pts[sIdx - 1] : (closed ? pts[n - 1] : pts[sIdx]);
                        const Vec3d pA = pts[sIdx];
                        const Vec3d pB = pts[ni];
                        const Vec3d pn = (sIdx + 2 < n) ? pts[sIdx + 2] : (closed ? pts[(sIdx + 2) % n] : pts[ni]);
                        SplineSegment s{};
                        s.id = "e" + std::to_string(cage.nextId++);
                        s.a  = base + static_cast<u32>(sIdx);
                        s.b  = base + static_cast<u32>(ni);
                        s.ha = xf.transformVector((pB - pm) * (1.0 / 6.0)) * mmToSceneScale;
                        s.hb = xf.transformVector((pA - pn) * (1.0 / 6.0)) * mmToSceneScale;
                        s.sequence = seq.id;
                        seq.segments.push_back(static_cast<u32>(cage.segments.size()));
                        cage.segments.push_back(std::move(s));
                    }
                    cage.sequences.push_back(std::move(seq));
                }
            } else if (ent == "HATCH") {
                // Parse DXF HATCH boundary loops (polyline boundaries & edge boundaries: line/arc/ellipse/spline)
                size_t k = i + 1;
                while (k < next) {
                    if (pairs[k].code == 92) {
                        const int pathType = static_cast<int>(pairs[k].num);
                        ++k;
                        if ((pathType & 2) != 0) {
                            // Polyline boundary path
                            bool hasBulge = false, isClosed = true;
                            int vCount = 0;
                            while (k < next && pairs[k].code != 93 && pairs[k].code != 92) {
                                if (pairs[k].code == 72) hasBulge = (pairs[k].num != 0.0);
                                else if (pairs[k].code == 73) isClosed = (pairs[k].num != 0.0);
                                ++k;
                            }
                            if (k < next && pairs[k].code == 93) { vCount = static_cast<int>(pairs[k++].num); }
                            std::vector<Vec3d> pts;
                            std::vector<f64> bulges;
                            while (k < next && static_cast<int>(pts.size()) < vCount && pairs[k].code != 92 && pairs[k].code != 97) {
                                if (pairs[k].code == 10) {
                                    Vec3d pt{pairs[k].num, 0.0, 0.0};
                                    f64 b = 0.0;
                                    ++k;
                                    if (k < next && pairs[k].code == 20) pt.y = pairs[k++].num;
                                    if (hasBulge && k < next && pairs[k].code == 42) b = pairs[k++].num;
                                    pts.push_back(pt);
                                    bulges.push_back(b);
                                } else {
                                    ++k;
                                }
                            }
                            addPolyline2D(pts, bulges, isClosed, xf);
                            continue;
                        } else {
                            // Edge boundary path (93 = number of edges, each begins with 72 = edgeType)
                            int eCount = 0;
                            while (k < next && pairs[k].code != 93 && pairs[k].code != 92) ++k;
                            if (k < next && pairs[k].code == 93) eCount = static_cast<int>(pairs[k++].num);
                            for (int ei = 0; ei < eCount && k < next; ++ei) {
                                while (k < next && pairs[k].code != 72 && pairs[k].code != 92 && pairs[k].code != 97) ++k;
                                if (k >= next || pairs[k].code != 72) break;
                                const int eType = static_cast<int>(pairs[k++].num);
                                if (eType == 1) {
                                    Vec3d a{}, b{};
                                    while (k < next && pairs[k].code != 72 && pairs[k].code != 92 && pairs[k].code != 97) {
                                        if (pairs[k].code == 10) a.x = pairs[k].num; else if (pairs[k].code == 20) a.y = pairs[k].num;
                                        else if (pairs[k].code == 11) b.x = pairs[k].num; else if (pairs[k].code == 21) b.y = pairs[k].num;
                                        ++k;
                                    }
                                    addLineSeg(a, b, xf);
                                } else if (eType == 2) {
                                    Vec3d c{}; f64 r = 0.0, a0 = 0.0, a1 = 360.0; int ccw = 1;
                                    while (k < next && pairs[k].code != 72 && pairs[k].code != 92 && pairs[k].code != 97) {
                                        if (pairs[k].code == 10) c.x = pairs[k].num; else if (pairs[k].code == 20) c.y = pairs[k].num;
                                        else if (pairs[k].code == 40) r = pairs[k].num; else if (pairs[k].code == 50) a0 = pairs[k].num;
                                        else if (pairs[k].code == 51) a1 = pairs[k].num; else if (pairs[k].code == 73) ccw = static_cast<int>(pairs[k].num);
                                        ++k;
                                    }
                                    if (!ccw) { const f64 s0 = 360.0 - a1; const f64 s1 = 360.0 - a0; a0 = s0; a1 = s1; }
                                    const bool isFull = std::abs(a1 - a0) >= 359.5 || std::abs(a1 - a0) < 1e-4;
                                    addCircleOrArc(c, r, a0, a1, isFull, xf);
                                } else if (eType == 3) {
                                    Vec3d c{}, maj{}; f64 ratio = 1.0, a0 = 0.0, a1 = 360.0;
                                    while (k < next && pairs[k].code != 72 && pairs[k].code != 92 && pairs[k].code != 97) {
                                        if (pairs[k].code == 10) c.x = pairs[k].num; else if (pairs[k].code == 20) c.y = pairs[k].num;
                                        else if (pairs[k].code == 11) maj.x = pairs[k].num; else if (pairs[k].code == 21) maj.y = pairs[k].num;
                                        else if (pairs[k].code == 40) ratio = std::clamp(pairs[k].num, 1e-4, 1e4);
                                        else if (pairs[k].code == 50) a0 = pairs[k].num; else if (pairs[k].code == 51) a1 = pairs[k].num;
                                        ++k;
                                    }
                                    const f64 r = length(maj);
                                    if (r > 1e-6) addCircleOrArc(c, r, a0, a1, std::abs(a1 - a0) >= 359.5, xf);
                                } else if (eType == 4) {
                                    std::vector<Vec3d> spts;
                                    while (k < next && pairs[k].code != 72 && pairs[k].code != 92 && pairs[k].code != 97) {
                                        if (pairs[k].code == 10) spts.push_back({pairs[k].num, 0.0, 0.0});
                                        else if (pairs[k].code == 20 && !spts.empty()) spts.back().y = pairs[k].num;
                                        ++k;
                                    }
                                    addPolyline2D(spts, {}, false, xf);
                                }
                            }
                            continue;
                        }
                    }
                    ++k;
                }
            } else if (ent == "3DFACE" || ent == "SOLID" || ent == "TRACE") {
                Vec3d p0{}, p1{}, p2{}, p3{};
                bool has3 = false;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 10) p0.x = v; else if (c == 20) p0.y = v; else if (c == 30) p0.z = v;
                    else if (c == 11) p1.x = v; else if (c == 21) p1.y = v; else if (c == 31) p1.z = v;
                    else if (c == 12) p2.x = v; else if (c == 22) p2.y = v; else if (c == 32) p2.z = v;
                    else if (c == 13) { p3.x = v; has3 = true; } else if (c == 23) p3.y = v; else if (c == 33) p3.z = v;
                }
                if (ent == "SOLID" || ent == "TRACE") {
                    // DXF SOLID/TRACE uses bowtie order (p0, p1, p3, p2)
                    addQuadOrTriFace(p0, p1, has3 ? p3 : p2, p2, has3, xf);
                } else {
                    addQuadOrTriFace(p0, p1, p2, p3, has3, xf);
                }
            } else if (ent == "INSERT") {
                std::string bName;
                Vec3d insPos{};
                Vec3d insScl{1.0, 1.0, 1.0};
                f64 rotDeg = 0.0;
                int cols = 1, rows = 1;
                f64 colSp = 0.0, rowSp = 0.0;
                for (size_t k = i + 1; k < next; ++k) {
                    const int c = pairs[k].code; const f64 v = pairs[k].num;
                    if (c == 2) bName = pairs[k].str;
                    else if (c == 10) insPos.x = v; else if (c == 20) insPos.y = v; else if (c == 30) insPos.z = v;
                    else if (c == 41) insScl.x = v; else if (c == 42) insScl.y = v; else if (c == 43) insScl.z = v;
                    else if (c == 50) rotDeg = v;
                    else if (c == 70) cols = std::clamp(static_cast<int>(v), 1, 64);
                    else if (c == 71) rows = std::clamp(static_cast<int>(v), 1, 64);
                    else if (c == 44) colSp = v; else if (c == 45) rowSp = v;
                }
                if (auto bit = blocks.find(bName); bit != blocks.end()) {
                    const DxfBlock& blk = bit->second;
                    const Mat4d rotM = Mat4d::rotationZ(rotDeg * (kPiD / 180.0));
                    const Mat4d sclM = Mat4d::scale(insScl);
                    const Mat4d baseM = Mat4d::translation({-blk.basePt.x, -blk.basePt.y, -blk.basePt.z});
                    for (int r = 0; r < rows; ++r) {
                        for (int c = 0; c < cols; ++c) {
                            const Vec3d gridOff = rotM.transformVector({c * colSp, r * rowSp, 0.0});
                            const Mat4d trM = Mat4d::translation(insPos + gridOff);
                            const Mat4d instXf = Mat4d::mulAffine(xf, Mat4d::mulAffine(trM, Mat4d::mulAffine(rotM, Mat4d::mulAffine(sclM, baseM))));
                            self(self, blk.startIdx, blk.endIdx, instXf, depth + 1);
                        }
                    }
                }
            }
            i = next;
        }
    };

    if (entEnd > entStart) {
        processRange(processRange, entStart, entEnd, Mat4d::identity(), 0);
    }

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
    return importGlbBytes(glb, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError);
}

// =============================================================================
// Unified File Dispatch Wrappers
// =============================================================================

bool loadExtraFormatFile(const std::filesystem::path& path, SceneStore& scene,
                         std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                         bool merge, f64 mmToSceneScale, std::string* outError) {
    std::string ext = pathToUtf8(path.extension());
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (ext == ".gltf") {
        return importGltfJsonFile(path, scene, meshes, jobs, outResult, merge, outError);
    }
    if (ext == ".step" || ext == ".stp") {
        return importStepFile(path, scene, meshes, jobs, outResult, merge, outError);
    }
    std::vector<u8> bytes;
    if (!readFileBytes(path, bytes, outError)) return false;
    const std::string stem = pathToUtf8(path.stem());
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
#ifndef __EMSCRIPTEN__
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
#endif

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
        if (!exportSceneToGltfJsonBytes(scene, meshes, out)) return false;
        return writeFileBytes(path, out, outError);
    }
    if (ext == ".html" || ext == ".htm") {
        if (!exportSceneToHtmlPlayerBytes(scene, meshes, out, pathToUtf8(path.stem()))) return false;
        return writeFileBytes(path, out, outError);
    }
    if (outError) *outError = "Unsupported export format: " + ext;
    return false;
}

} // namespace frame::io
